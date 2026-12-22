package com.hmy0901.tailremote.extend

import java.io.File
import java.io.FileInputStream
import java.net.URI
import java.security.KeyFactory
import java.security.MessageDigest
import java.security.PublicKey
import java.security.Signature
import java.security.spec.X509EncodedKeySpec
import java.util.Base64
import java.util.Locale

/**
 * Pure Kotlin Stable / Beta SemVer 2.0.0 update policy and ECDSA P-256 signature verifier.
 * Free of Android framework dependencies so every rule is verified in fast JVM unit tests.
 */
object UpdatePolicy {

    const val UPDATE_REPO = "hmy0901/TailRemote_Extend"
    const val RELEASES_API_URL = "https://api.github.com/repos/$UPDATE_REPO/releases?per_page=20"
    const val RELEASES_PAGE_URL = "https://github.com/$UPDATE_REPO/releases"

    // Pinned ECDSA P-256 release manifest signing public key (SPKI DER base64).
    const val RELEASE_SIGNING_PUBKEY_SPKI_B64 =
        "MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEiHovv4dmaHoKam7UapKQ6GrPl7zLbX47jH+xJWS7t1h4ss6Mn2vnfOLGXpj/hKMlijw7QuX+z/v/l7Ri5T5HLw=="

    enum class Channel(val wire: String) {
        STABLE("stable"),
        BETA("beta");

        companion object {
            fun fromString(raw: String?, fallback: Channel = STABLE): Channel {
                return when (raw?.trim()?.lowercase(Locale.US)) {
                    "beta", "prerelease" -> BETA
                    "stable", "release" -> STABLE
                    else -> fallback
                }
            }
        }
    }

    data class SemVer(
        val major: Int,
        val minor: Int,
        val patch: Int,
        val prerelease: List<String> = emptyList()
    ) : Comparable<SemVer> {
        val isPrerelease: Boolean get() = prerelease.isNotEmpty()

        override fun compareTo(other: SemVer): Int {
            if (major != other.major) return major.compareTo(other.major)
            if (minor != other.minor) return minor.compareTo(other.minor)
            if (patch != other.patch) return patch.compareTo(other.patch)

            if (!isPrerelease && !other.isPrerelease) return 0
            if (!isPrerelease && other.isPrerelease) return 1
            if (isPrerelease && !other.isPrerelease) return -1

            val n = minOf(prerelease.size, other.prerelease.size)
            for (i in 0 until n) {
                val sa = prerelease[i]
                val sb = other.prerelease[i]
                if (sa == sb) continue
                val na = sa.all { it.isDigit() }
                val nb = sb.all { it.isDigit() }
                if (na && nb) {
                    val za = sa.trimStart('0').ifEmpty { "0" }
                    val zb = sb.trimStart('0').ifEmpty { "0" }
                    if (za.length != zb.length) return za.length.compareTo(zb.length)
                    return za.compareTo(zb)
                }
                if (na != nb) return if (na) -1 else 1
                return sa.compareTo(sb)
            }
            return prerelease.size.compareTo(other.prerelease.size)
        }
    }

    data class ReleaseCandidate(
        val tag: String,
        val version: String,
        val notes: String,
        val htmlUrl: String,
        val manifestUrl: String,
        val manifestSigUrl: String,
        val draft: Boolean = false,
        val prerelease: Boolean = false
    )

    fun parseSemVer(raw: String?): SemVer? {
        var s = raw?.trim() ?: return null
        if (s.startsWith("v") || s.startsWith("V")) s = s.substring(1)
        if (s.isEmpty()) return null
        val plus = s.indexOf('+')
        if (plus >= 0) s = s.substring(0, plus)

        val dash = s.indexOf('-')
        val core: String
        val preList: List<String>
        if (dash >= 0) {
            core = s.substring(0, dash)
            val preStr = s.substring(dash + 1)
            if (preStr.isEmpty()) return null
            preList = preStr.split('.')
            if (preList.any { id -> id.isEmpty() || !id.all { it.isLetterOrDigit() || it == '-' } }) {
                return null
            }
        } else {
            core = s
            preList = emptyList()
        }

        val parts = core.split('.')
        if (parts.size !in 2..3) return null
        if (parts.any { it.isEmpty() || !it.all { c -> c.isDigit() } }) return null
        val maj = parts[0].toIntOrNull() ?: return null
        val min = parts[1].toIntOrNull() ?: return null
        val pat = if (parts.size == 3) (parts[2].toIntOrNull() ?: return null) else 0
        return SemVer(maj, min, pat, preList)
    }

    fun isNewerSemVer(candidate: String?, current: String?): Boolean {
        val a = parseSemVer(candidate) ?: return false
        val b = parseSemVer(current) ?: return false
        return a > b
    }

    fun selectBestRelease(
        releases: List<ReleaseCandidate>,
        currentVersion: String,
        channel: Channel
    ): ReleaseCandidate? {
        val current = parseSemVer(currentVersion) ?: return null
        var best: ReleaseCandidate? = null
        var bestVer: SemVer? = null

        for (rel in releases) {
            if (rel.draft) continue
            val ver = parseSemVer(rel.version.ifBlank { rel.tag }) ?: continue
            val isPre = rel.prerelease || ver.isPrerelease
            if (channel == Channel.STABLE && isPre) continue
            if (ver <= current) continue
            if (bestVer == null || ver > bestVer) {
                best = rel
                bestVer = ver
            }
        }
        return best
    }

    fun isApprovedReleaseUrl(url: String?): Boolean {
        if (url.isNullOrBlank()) return false
        val uri = try {
            URI(url.trim())
        } catch (_: Exception) {
            return false
        }
        if (!uri.scheme.equals("https", ignoreCase = true)) return false
        if (!uri.rawUserInfo.isNullOrEmpty()) return false
        if (uri.port != -1 && uri.port != 443) return false
        val host = uri.host?.lowercase(Locale.US) ?: return false
        if (host == "github.com") {
            val path = uri.rawPath?.lowercase(Locale.US) ?: return false
            return path.startsWith("/${UPDATE_REPO.lowercase(Locale.US)}/")
        }
        return host in setOf(
            "api.github.com",
            "objects.githubusercontent.com",
            "release-assets.githubusercontent.com",
            "github-releases.githubusercontent.com"
        )
    }

    fun loadPinnedPublicKey(spkiB64: String = RELEASE_SIGNING_PUBKEY_SPKI_B64): PublicKey {
        val der = Base64.getDecoder().decode(spkiB64.trim())
        val spec = X509EncodedKeySpec(der)
        return KeyFactory.getInstance("EC").generatePublic(spec)
    }

    fun verifyManifestSignature(
        payloadBytes: ByteArray,
        signatureB64: String,
        publicKey: PublicKey = loadPinnedPublicKey()
    ): Boolean {
        return try {
            val sigBytes = Base64.getDecoder().decode(signatureB64.trim().replace("\n", "").replace("\r", ""))
            val verifier = Signature.getInstance("SHA256withECDSA")
            verifier.initVerify(publicKey)
            verifier.update(payloadBytes)
            verifier.verify(sigBytes)
        } catch (_: Exception) {
            false
        }
    }

    fun computeSha256Hex(file: File): String {
        val digest = MessageDigest.getInstance("SHA-256")
        FileInputStream(file).use { fis ->
            val buf = ByteArray(65536)
            while (true) {
                val read = fis.read(buf)
                if (read <= 0) break
                digest.update(buf, 0, read)
            }
        }
        return digest.digest().joinToString("") { "%02x".format(it) }
    }

    fun isValidSha256Hex(s: String?): Boolean {
        return s != null && s.length == 64 && s.all { it in '0'..'9' || it in 'a'..'f' || it in 'A'..'F' }
    }
}
