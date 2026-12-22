package com.hmy0901.tailremote.extend

import org.json.JSONArray
import org.json.JSONObject
import java.io.OutputStreamWriter
import java.net.HttpURLConnection
import java.net.URL

/**
 * Native HTTP/HTTPS signaling client for TailRemote_Extend Windows Host.
 * Always sends Origin header on POST/DELETE to satisfy Host CSRF protection
 * and preserves strict TLS certificate verification on HTTPS.
 */
class HostApiClient(val originKey: String) {

    @Volatile
    var directCookie: String = ""

    data class HostStatus(
        val ok: Boolean,
        val authRequired: Boolean = false,
        val httpStatus: Int = 0,
        val hostName: String = "",
        val version: String = "",
        val vddInstalled: Boolean = false,
        val hevcSupported: Boolean = false,
        val displays: List<WorkspaceLayoutEngine.DisplayInfo> = emptyList(),
        val error: String = ""
    )

    data class OfferResult(
        val ok: Boolean,
        val sessionId: String = "",
        val answerSdp: String = "",
        val httpStatus: Int = 0,
        val error: String = ""
    )

    data class VirtualDisplayResult(
        val ok: Boolean,
        val displayId: String = "",
        val created: Boolean = false,
        val reused: Boolean = false,
        val error: String = ""
    )

    data class RemoteStats(
        val ok: Boolean = false,
        val captureFps: Double = 0.0,
        val encodeFps: Double = 0.0,
        val avgCaptureMs: Double = 0.0,
        val avgEncodeMs: Double = 0.0,
        val rttMs: Double = 0.0,
        val targetBitrate: Int = 0,
        val staleDrops: Int = 0,
        val hostRamMb: Double = 0.0,
        val hostVramMb: Double = 0.0,
        val encoderImpl: String = "",
        val networkPath: String = ""
    )

    private data class Reply(
        val ok: Boolean,
        val status: Int,
        val body: String,
        val setCookie: String,
        val error: String = ""
    )

    private fun request(method: String, path: String, jsonBody: String? = null, includeOrigin: Boolean = false): Reply {
        return try {
            val conn = (URL("$originKey$path").openConnection() as HttpURLConnection).apply {
                requestMethod = method
                connectTimeout = 6_000
                readTimeout = 10_000
                instanceFollowRedirects = false
                setRequestProperty("Accept", "application/json")
                if (includeOrigin) setRequestProperty("Origin", originKey)
                if (directCookie.isNotEmpty()) setRequestProperty("Cookie", "tr_direct=$directCookie")
                if (jsonBody != null) {
                    doOutput = true
                    setRequestProperty("Content-Type", "application/json; charset=utf-8")
                }
            }
            if (jsonBody != null) {
                OutputStreamWriter(conn.outputStream, Charsets.UTF_8).use { it.write(jsonBody) }
            }
            val code = conn.responseCode
            val stream = if (code in 200..299) conn.inputStream else conn.errorStream
            val body = stream?.bufferedReader(Charsets.UTF_8)?.use { it.readText() } ?: ""
            val setCookie = conn.getHeaderField("Set-Cookie") ?: ""
            conn.disconnect()
            Reply(code in 200..299, code, body, setCookie)
        } catch (e: Exception) {
            Reply(false, 0, "", "", e.message ?: "Network error")
        }
    }

    fun fetchStatus(): HostStatus {
        val rep = request("GET", "/api/status")
        if (rep.status == 401) return HostStatus(false, authRequired = true, httpStatus = 401, error = "Authentication required")
        if (!rep.ok) return HostStatus(false, httpStatus = rep.status, error = rep.error.ifEmpty { "HTTP ${rep.status}" })
        return try {
            val r = JSONObject(rep.body)
            val codecs = r.optJSONArray("codecs") ?: JSONArray()
            var hevc = false
            for (i in 0 until codecs.length()) {
                val c = codecs.optString(i)
                if (c == "H265" || c == "HEVC") hevc = true
            }
            val dArr = r.optJSONArray("displays") ?: JSONArray()
            val list = mutableListOf<WorkspaceLayoutEngine.DisplayInfo>()
            for (i in 0 until dArr.length()) {
                val d = dArr.optJSONObject(i) ?: continue
                val id = d.optString("id")
                val pw = d.optInt("pixelWidth", d.optInt("width", 1920))
                val ph = d.optInt("pixelHeight", d.optInt("height", 1080))
                list.add(
                    WorkspaceLayoutEngine.DisplayInfo(
                        id = id,
                        name = d.optString("name", id),
                        x = d.optInt("x", 0),
                        y = d.optInt("y", 0),
                        pixelWidth = pw,
                        pixelHeight = ph,
                        logicalWidth = d.optInt("width", pw),
                        logicalHeight = d.optInt("height", ph),
                        dpi = d.optInt("dpi", 96),
                        rotation = d.optInt("rotation", 0),
                        refreshRate = d.optInt("refreshRate", 60),
                        primary = d.optBoolean("primary", false),
                        isVirtual = d.optBoolean("isVirtual", false),
                        ownedByExtend = d.optBoolean("ownedByTailRemoteExtend", false)
                    )
                )
            }
            HostStatus(
                ok = true,
                httpStatus = rep.status,
                hostName = r.optString("name", ""),
                version = r.optString("version", ""),
                vddInstalled = r.optBoolean("virtualDisplayDriverInstalled", false),
                hevcSupported = hevc,
                displays = list
            )
        } catch (e: Exception) {
            HostStatus(false, httpStatus = rep.status, error = "Invalid status JSON")
        }
    }

    fun authenticateDirect(passcode: String): Pair<Boolean, String> {
        val body = JSONObject().put("token", passcode).toString()
        val rep = request("POST", "/api/auth", body, includeOrigin = true)
        if (!rep.ok) {
            val msg = try {
                JSONObject(rep.body).optString("error", "Authentication failed")
            } catch (_: Exception) {
                rep.error.ifEmpty { "HTTP ${rep.status}" }
            }
            return false to msg
        }
        val idx = rep.setCookie.indexOf("tr_direct=")
        if (idx >= 0) {
            val sub = rep.setCookie.substring(idx + 10)
            val end = sub.indexOf(';')
            directCookie = if (end >= 0) sub.substring(0, end) else sub
        }
        return true to ""
    }

    fun createOrReuseVirtualDisplay(clientId: String, width: Int = 1920, height: Int = 1080): VirtualDisplayResult {
        val body = JSONObject()
            .put("clientId", clientId)
            .put("width", width)
            .put("height", height)
            .put("hiDPI", false)
            .put("keepOnDisconnect", true)
            .toString()
        val rep = request("POST", "/api/displays", body, includeOrigin = true)
        if (!rep.ok) {
            val msg = try { JSONObject(rep.body).optString("error", rep.error) } catch (_: Exception) { rep.error }
            return VirtualDisplayResult(false, error = msg.ifEmpty { "HTTP ${rep.status}" })
        }
        return try {
            val r = JSONObject(rep.body)
            VirtualDisplayResult(true, r.optString("id"), r.optBoolean("created", false), r.optBoolean("reused", false))
        } catch (_: Exception) {
            VirtualDisplayResult(false, error = "Invalid display response")
        }
    }

    fun sendOffer(
        offerSdp: String,
        displayId: String,
        clientId: String,
        fps: Int,
        profile: String,
        audio: Boolean,
        preferH265: Boolean,
        maxBitrateMbps: Int = 30
    ): OfferResult {
        val body = JSONObject()
            .put("sdp", offerSdp)
            .put("displayID", displayId)
            .put("clientId", clientId)
            .put("fps", if (fps <= 0) 60 else fps)
            .put("maxBitrateMbps", maxBitrateMbps.coerceIn(1, 50))
            .put("profile", profile)
            .put("audio", audio)
            .put("showCursor", false)
            .put("multiDevice", true)
            .put("preferredCodec", if (preferH265) "H265" else "H264")
            .toString()
        val rep = request("POST", "/api/offer", body, includeOrigin = true)
        if (!rep.ok) {
            val msg = try { JSONObject(rep.body).optString("error", rep.error) } catch (_: Exception) { rep.error }
            return OfferResult(false, httpStatus = rep.status, error = msg.ifEmpty { "HTTP ${rep.status}" })
        }
        return try {
            val r = JSONObject(rep.body)
            OfferResult(true, r.optString("sessionID"), r.optString("sdp"), rep.status)
        } catch (_: Exception) {
            OfferResult(false, httpStatus = rep.status, error = "Invalid offer response")
        }
    }

    fun updateStream(sessionId: String, fps: Int, profile: String, paused: Boolean): Boolean {
        val body = JSONObject()
            .put("fps", if (fps <= 0) 60 else fps)
            .put("profile", profile)
            .put("paused", paused)
            .put("showCursor", false)
            .toString()
        return request("POST", "/api/sessions/$sessionId/stream", body, includeOrigin = true).ok
    }

    fun switchDisplay(sessionId: String, displayId: String): Boolean {
        val body = JSONObject().put("displayId", displayId).toString()
        return request("POST", "/api/sessions/$sessionId/display", body, includeOrigin = true).ok
    }

    fun fetchSessionStats(sessionId: String): RemoteStats {
        val rep = request("GET", "/api/sessions/$sessionId/stats")
        if (!rep.ok) return RemoteStats()
        return try {
            val r = JSONObject(rep.body)
            val capF = r.optDouble("captureFrames", 0.0)
            val encF = r.optDouble("framesEncoded", 0.0)
            RemoteStats(
                ok = true,
                captureFps = r.optDouble("captureFpsActual", 0.0),
                encodeFps = r.optDouble("encodeFpsActual", 0.0),
                avgCaptureMs = if (capF > 0.0) (r.optDouble("totalCaptureTime", 0.0) / capF) * 1000.0 else 0.0,
                avgEncodeMs = if (encF > 0.0) (r.optDouble("totalEncodeTime", 0.0) / encF) * 1000.0 else 0.0,
                rttMs = r.optDouble("tailrtcRttMs", 0.0),
                targetBitrate = r.optInt("targetBitrate", 0),
                staleDrops = r.optInt("framesDroppedStale", 0),
                hostRamMb = r.optDouble("hostProcessRamMB", 0.0),
                hostVramMb = r.optDouble("hostGpuVramMB", 0.0),
                encoderImpl = r.optString("encoderImplementation", ""),
                networkPath = r.optString("networkPath", "")
            )
        } catch (_: Exception) {
            RemoteStats()
        }
    }

    fun closeSession(sessionId: String): Boolean {
        if (sessionId.isEmpty()) return true
        return request("DELETE", "/api/sessions/$sessionId", includeOrigin = true).ok
    }

    fun getClipboard(): String? {
        val rep = request("GET", "/api/clipboard")
        if (!rep.ok) return null
        return try { JSONObject(rep.body).optString("text", "") } catch (_: Exception) { null }
    }

    fun setClipboard(text: String): Boolean {
        val body = JSONObject().put("text", text).toString()
        return request("POST", "/api/clipboard", body, includeOrigin = true).ok
    }
}
