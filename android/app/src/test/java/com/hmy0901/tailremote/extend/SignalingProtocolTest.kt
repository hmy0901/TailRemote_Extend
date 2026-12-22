package com.hmy0901.tailremote.extend

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.BufferedInputStream
import java.io.ByteArrayOutputStream
import java.net.InetAddress
import java.net.ServerSocket
import java.net.Socket
import java.nio.charset.StandardCharsets
import java.util.concurrent.atomic.AtomicBoolean
import kotlin.concurrent.thread

class SignalingProtocolTest {

    @Test
    fun loopbackSignalingEnforcesOriginCookieAndMultiDisplayContracts() {
        System.setProperty("sun.net.http.allowRestrictedHeaders", "true")
        val server = ServerSocket(0, 16, InetAddress.getByName("127.0.0.1"))
        val port = server.localPort
        val origin = "http://127.0.0.1:$port"
        val authed = AtomicBoolean(false)
        val running = AtomicBoolean(true)
        val workerError = java.util.concurrent.atomic.AtomicReference<Throwable?>(null)

        val acceptThread = thread(isDaemon = true, name = "signaling-test-server") {
            while (running.get()) {
                val sock: Socket = try {
                    server.accept()
                } catch (_: Throwable) {
                    break
                }
                try {
                    handleConnection(sock, origin, authed)
                } catch (t: Throwable) {
                    workerError.compareAndSet(null, t)
                } finally {
                    try { sock.close() } catch (_: Throwable) {}
                }
            }
        }

        try {
            val api = HostApiClient(origin)
            val st0 = api.fetchStatus()
            assertTrue("Expected authRequired=true, got: $st0", st0.authRequired)
            val authRes = api.authenticateDirect("secret")
            workerError.get()?.let { throw AssertionError("Server assertion failed during auth", it) }
            assertTrue("authenticateDirect failed: $authRes", authRes.first)
            val st = api.fetchStatus()
            assertTrue("fetchStatus failed: $st", st.ok && st.hostName == "TestPC" && st.hevcSupported && st.displays.size == 1)
            val off = api.sendOffer("v=0\r\n", "d1", "c1", 60, "low-latency", true, true)
            assertTrue("sendOffer failed: $off", off.ok && off.sessionId == "s1")
            assertTrue("updateStream failed", api.updateStream("s1", 60, "low-latency", true))
            assertTrue("closeSession failed", api.closeSession("s1"))
            workerError.get()?.let { throw AssertionError("Server assertion failed", it) }
        } finally {
            running.set(false)
            try { server.close() } catch (_: Throwable) {}
            acceptThread.join(2000)
        }
    }

    private fun handleConnection(sock: Socket, expectedOrigin: String, authed: AtomicBoolean) {
        sock.soTimeout = 3000
        val input = BufferedInputStream(sock.getInputStream())
        val reqLine = readAsciiLine(input) ?: return
        val parts = reqLine.split(' ')
        if (parts.size < 2) return
        val method = parts[0]
        val path = parts[1].substringBefore('?')

        val headers = LinkedHashMap<String, String>()
        while (true) {
            val line = readAsciiLine(input) ?: break
            if (line.isEmpty()) break
            val idx = line.indexOf(':')
            if (idx > 0) {
                headers[line.substring(0, idx).trim().lowercase()] = line.substring(idx + 1).trim()
            }
        }

        val contentLen = headers["content-length"]?.toIntOrNull() ?: 0
        if (contentLen > 0) {
            var remaining = contentLen
            val buf = ByteArray(1024)
            while (remaining > 0) {
                val n = input.read(buf, 0, minOf(buf.size, remaining))
                if (n <= 0) break
                remaining -= n
            }
        }

        val out = sock.getOutputStream()
        fun respond(code: Int, reason: String, body: String, extraHeaders: List<String> = emptyList()) {
            val bytes = body.toByteArray(StandardCharsets.UTF_8)
            val sb = StringBuilder()
            sb.append("HTTP/1.1 ").append(code).append(' ').append(reason).append("\r\n")
            sb.append("Content-Type: application/json\r\n")
            sb.append("Content-Length: ").append(bytes.size).append("\r\n")
            sb.append("Connection: close\r\n")
            for (h in extraHeaders) sb.append(h).append("\r\n")
            sb.append("\r\n")
            out.write(sb.toString().toByteArray(StandardCharsets.ISO_8859_1))
            out.write(bytes)
            out.flush()
        }

        when (path) {
            "/api/auth" -> {
                assertEquals("POST", method)
                assertEquals(expectedOrigin, headers["origin"])
                authed.set(true)
                respond(
                    200,
                    "OK",
                    """{"ok":true}""",
                    listOf("Set-Cookie: tr_direct=tok123; HttpOnly; SameSite=Lax; Path=/")
                )
            }
            "/api/status" -> {
                val cookie = headers["cookie"] ?: ""
                if (!authed.get() || !cookie.contains("tr_direct=tok123")) {
                    respond(401, "Unauthorized", """{"error":"auth"}""")
                } else {
                    respond(
                        200,
                        "OK",
                        """{"name":"TestPC","version":"0.2.0-alpha.1","virtualDisplayDriverInstalled":true,"codecs":["H265","H264"],"displays":[{"id":"d1","name":"Primary","pixelWidth":1920,"pixelHeight":1080,"primary":true}]}"""
                    )
                }
            }
            "/api/offer" -> {
                assertEquals(expectedOrigin, headers["origin"])
                respond(200, "OK", """{"sessionID":"s1","sdp":"v=0\r\n"}""")
            }
            "/api/sessions/s1/stream" -> {
                assertEquals(expectedOrigin, headers["origin"])
                respond(200, "OK", "{}")
            }
            "/api/sessions/s1" -> {
                assertEquals("DELETE", method)
                assertEquals(expectedOrigin, headers["origin"])
                respond(200, "OK", "{}")
            }
            else -> respond(404, "Not Found", """{"error":"not_found"}""")
        }
    }

    private fun readAsciiLine(input: BufferedInputStream): String? {
        val baos = ByteArrayOutputStream()
        var b = input.read()
        if (b == -1) return null
        while (b != -1 && b != '\n'.code) {
            if (b != '\r'.code) baos.write(b)
            b = input.read()
        }
        return baos.toString(StandardCharsets.ISO_8859_1.name())
    }
}
