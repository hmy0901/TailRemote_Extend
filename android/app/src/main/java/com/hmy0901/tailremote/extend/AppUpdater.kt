package com.hmy0901.tailremote.extend

import android.content.Context
import android.content.Intent
import androidx.core.content.FileProvider
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.FileOutputStream
import java.net.HttpURLConnection
import java.net.URL
import java.util.Locale

/**
 * GitHub Release Stable/Beta updater for Android with ECDSA P-256 signature verification,
 * SHA-256 verification, and Android system package installer handoff via FileProvider.
 */
class AppUpdater(private val context: Context) {

    data class UpdateCheckResult(
        val ok: Boolean,
        val updateAvailable: Boolean = false,
        val version: String = "",
        val notes: String = "",
        val releaseUrl: String = UpdatePolicy.RELEASES_PAGE_URL,
        val apkUrl: String = "",
        val apkSha256: String = "",
        val prerelease: Boolean = false,
        val signatureVerified: Boolean = false,
        val error: String = ""
    )

    data class DownloadResult(
        val ok: Boolean,
        val apkFile: File? = null,
        val error: String = ""
    )

    fun checkForUpdate(currentVersion: String, channel: UpdatePolicy.Channel): UpdateCheckResult {
        val releasesJson = httpGetBytes(UpdatePolicy.RELEASES_API_URL)
            ?: return UpdateCheckResult(false, error = "Could not reach GitHub Releases (offline or network error).")

        val arr = try {
            JSONArray(String(releasesJson, Charsets.UTF_8))
        } catch (_: Exception) {
            return UpdateCheckResult(false, error = "Invalid GitHub Releases JSON.")
        }

        val candidates = mutableListOf<UpdatePolicy.ReleaseCandidate>()
        for (i in 0 until arr.length()) {
            val item = arr.optJSONObject(i) ?: continue
            val tag = item.optString("tag_name", "").trim()
            val draft = item.optBoolean("draft", false)
            val pre = item.optBoolean("prerelease", false)
            val htmlUrl = item.optString("html_url", UpdatePolicy.RELEASES_PAGE_URL)
            val bodyNotes = item.optString("body", "")
            var manifestUrl = ""
            var manifestSigUrl = ""
            val assets = item.optJSONArray("assets")
            if (assets != null) {
                for (j in 0 until assets.length()) {
                    val a = assets.optJSONObject(j) ?: continue
                    val name = a.optString("name", "")
                    val dl = a.optString("browser_download_url", "")
                    if (!UpdatePolicy.isApprovedReleaseUrl(dl)) continue
                    if (name == "update-manifest.json") manifestUrl = dl
                    else if (name == "update-manifest.json.sig") manifestSigUrl = dl
                }
            }
            candidates.add(
                UpdatePolicy.ReleaseCandidate(
                    tag = tag,
                    version = tag,
                    notes = bodyNotes,
                    htmlUrl = htmlUrl,
                    manifestUrl = manifestUrl,
                    manifestSigUrl = manifestSigUrl,
                    draft = draft,
                    prerelease = pre
                )
            )
        }

        val selected = UpdatePolicy.selectBestRelease(candidates, currentVersion, channel)
            ?: return UpdateCheckResult(ok = true, updateAvailable = false)

        if (selected.manifestUrl.isEmpty() || selected.manifestSigUrl.isEmpty()) {
            return UpdateCheckResult(false, error = "Release is missing signed update manifest.")
        }

        val manifestBytes = httpGetBytes(selected.manifestUrl)
            ?: return UpdateCheckResult(false, error = "Could not download update manifest.")
        val sigBytes = httpGetBytes(selected.manifestSigUrl)
            ?: return UpdateCheckResult(false, error = "Could not download update manifest signature.")

        val sigText = String(sigBytes, Charsets.UTF_8).trim()
        if (!UpdatePolicy.verifyManifestSignature(manifestBytes, sigText)) {
            return UpdateCheckResult(false, error = "Update signature verification failed. Refusing installation.")
        }

        val manifest = try {
            JSONObject(String(manifestBytes, Charsets.UTF_8))
        } catch (_: Exception) {
            return UpdateCheckResult(false, error = "Corrupted update manifest.")
        }

        val platforms = manifest.optJSONObject("platforms")
            ?: return UpdateCheckResult(false, error = "Manifest missing platforms entry.")
        val androidPlat = platforms.optJSONObject("android-apk")
            ?: return UpdateCheckResult(ok = true, updateAvailable = false)

        val remoteVer = androidPlat.optString("version", manifest.optString("version", selected.version)).trim()
        val isPre = selected.prerelease || manifest.optBoolean("prerelease", false) ||
            (UpdatePolicy.parseSemVer(remoteVer)?.isPrerelease == true)
        if (channel == UpdatePolicy.Channel.STABLE && isPre) {
            return UpdateCheckResult(ok = true, updateAvailable = false)
        }
        if (!UpdatePolicy.isNewerSemVer(remoteVer, currentVersion)) {
            return UpdateCheckResult(ok = true, updateAvailable = false)
        }

        val urls = androidPlat.optJSONArray("urls")
        var apkUrl = ""
        if (urls != null) {
            for (k in 0 until urls.length()) {
                val u = urls.optString(k, "")
                if (UpdatePolicy.isApprovedReleaseUrl(u)) {
                    apkUrl = u
                    break
                }
            }
        }
        val sha = androidPlat.optString("sha256", "").lowercase(Locale.US)
        if (apkUrl.isEmpty() || !UpdatePolicy.isValidSha256Hex(sha)) {
            return UpdateCheckResult(false, error = "Manifest android-apk entry is incomplete or uses an untrusted URL.")
        }

        return UpdateCheckResult(
            ok = true,
            updateAvailable = true,
            version = remoteVer,
            notes = manifest.optString("notes", selected.notes),
            releaseUrl = manifest.optString("releaseUrl", selected.htmlUrl),
            apkUrl = apkUrl,
            apkSha256 = sha,
            prerelease = isPre,
            signatureVerified = true
        )
    }

    fun downloadAndVerifyApk(
        info: UpdateCheckResult,
        onProgress: (Int) -> Unit = {}
    ): DownloadResult {
        if (!info.signatureVerified || !UpdatePolicy.isApprovedReleaseUrl(info.apkUrl) || !UpdatePolicy.isValidSha256Hex(info.apkSha256)) {
            return DownloadResult(false, error = "Update metadata failed security checks.")
        }

        val updatesDir = File(context.cacheDir, "updates").apply { mkdirs() }
        val safeVer = info.version.replace(Regex("[^0-9A-Za-z._-]"), "_")
        val tempFile = File(updatesDir, "TailRemote_Extend-$safeVer.apk.part")
        val finalFile = File(updatesDir, "TailRemote_Extend-$safeVer.apk")
        tempFile.delete()

        try {
            val conn = openSecureConnection(info.apkUrl)
            try {
                if (conn.responseCode !in 200..299) {
                    return DownloadResult(false, error = "Download failed (HTTP ${conn.responseCode}).")
                }
                val total = conn.contentLengthLong
                var downloaded = 0L
                conn.inputStream.use { input ->
                    FileOutputStream(tempFile).use { out ->
                        val buf = ByteArray(32768)
                        while (true) {
                            val n = input.read(buf)
                            if (n <= 0) break
                            out.write(buf, 0, n)
                            downloaded += n
                            if (total > 0) {
                                onProgress(((downloaded * 100) / total).toInt().coerceIn(0, 100))
                            }
                        }
                    }
                }
            } finally {
                conn.disconnect()
            }

            val actualSha = UpdatePolicy.computeSha256Hex(tempFile)
            if (!actualSha.equals(info.apkSha256, ignoreCase = true)) {
                tempFile.delete()
                return DownloadResult(false, error = "APK SHA-256 verification failed. File discarded.")
            }
            if (finalFile.exists()) finalFile.delete()
            if (!tempFile.renameTo(finalFile)) {
                tempFile.copyTo(finalFile, overwrite = true)
                tempFile.delete()
            }
            return DownloadResult(true, apkFile = finalFile)
        } catch (e: Exception) {
            tempFile.delete()
            return DownloadResult(false, error = "Download error: ${e.message ?: "unknown"}")
        }
    }

    fun buildInstallIntent(apkFile: File): Intent {
        val uri = FileProvider.getUriForFile(
            context,
            "${context.packageName}.fileprovider",
            apkFile
        )
        return Intent(Intent.ACTION_VIEW).apply {
            setDataAndType(uri, "application/vnd.android.package-archive")
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        }
    }

    private fun httpGetBytes(urlStr: String): ByteArray? {
        if (!UpdatePolicy.isApprovedReleaseUrl(urlStr)) return null
        return try {
            val conn = openSecureConnection(urlStr)
            try {
                if (conn.responseCode !in 200..299) return null
                conn.inputStream.use { it.readBytes() }
            } finally {
                conn.disconnect()
            }
        } catch (_: Exception) {
            null
        }
    }

    private fun openSecureConnection(urlStr: String): HttpURLConnection {
        var currentUrl = urlStr
        for (hop in 0 until 5) {
            if (!UpdatePolicy.isApprovedReleaseUrl(currentUrl)) {
                throw SecurityException("Redirected to unapproved host: $currentUrl")
            }
            val conn = (URL(currentUrl).openConnection() as HttpURLConnection).apply {
                instanceFollowRedirects = false
                connectTimeout = 10_000
                readTimeout = 20_000
                setRequestProperty("User-Agent", "TailRemote_Extend-Android/${BuildConfig.VERSION_NAME}")
                setRequestProperty("Accept", "application/vnd.github+json, application/octet-stream")
            }
            val code = conn.responseCode
            if (code in setOf(301, 302, 303, 307, 308)) {
                val loc = conn.getHeaderField("Location")
                conn.disconnect()
                if (loc.isNullOrBlank()) throw IllegalStateException("Empty redirect location")
                currentUrl = loc
                continue
            }
            return conn
        }
        throw IllegalStateException("Too many redirects")
    }
}
