package com.hmy0901.tailremote.extend

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class HostAllowlistTest {

    @Test
    fun allowsTailscaleMagicDnsAndIps() {
        val magic = HostAllowlist.normalizeAndValidate("https://desktop.tailnet.ts.net:7443")
        assertTrue(magic.allowed)
        assertEquals("https://desktop.tailnet.ts.net:7443", magic.originKey)

        val shorthand = HostAllowlist.normalizeAndValidate("desktop.tailnet.ts.net")
        assertTrue(shorthand.allowed)
        assertEquals("https://desktop.tailnet.ts.net:7443/", shorthand.normalizedUrl)

        val cgnat = HostAllowlist.normalizeAndValidate("https://100.101.202.10:7443")
        assertTrue(cgnat.allowed)

        val ula = HostAllowlist.normalizeAndValidate("https://[fd7a:115c:a1e0::1234]:7443")
        assertTrue(ula.allowed)
    }

    @Test
    fun blocksUntrustedExternalAndDangerousSchemes() {
        assertFalse(HostAllowlist.normalizeAndValidate("http://desktop.tailnet.ts.net:7443").allowed)
        assertFalse(HostAllowlist.normalizeAndValidate("https://evil.example.com").allowed)
        assertFalse(HostAllowlist.normalizeAndValidate("file:///etc/passwd").allowed)
        assertFalse(HostAllowlist.normalizeAndValidate("javascript:alert(1)").allowed)
        assertFalse(HostAllowlist.normalizeAndValidate("content://com.example/data").allowed)
        assertFalse(HostAllowlist.normalizeAndValidate("https://user:pass@desktop.tailnet.ts.net:7443").allowed)
        assertFalse(HostAllowlist.normalizeAndValidate("https://100.63.0.1:7443").allowed)
        assertFalse(HostAllowlist.normalizeAndValidate("https://100.128.0.1:7443").allowed)
    }

    @Test
    fun requiresExplicitOptInForPrivateLanHttps() {
        assertFalse(HostAllowlist.normalizeAndValidate("https://192.168.1.50:7444").allowed)
        val approved = HostAllowlist.normalizeAndValidate(
            "https://192.168.1.50:7444",
            approvedLanHosts = setOf("192.168.1.50")
        )
        assertTrue(approved.allowed)
        assertEquals("https://192.168.1.50:7444", approved.originKey)

        // Private LAN Direct HTTP requires explicit opt-in and always requires passcode auth.
        assertFalse(HostAllowlist.normalizeAndValidate("http://192.168.1.50:17582").allowed)
        val lanHttp = HostAllowlist.normalizeAndValidate(
            "http://192.168.1.50:17582",
            approvedLanHosts = setOf("192.168.1.50")
        )
        assertTrue(lanHttp.allowed && !lanHttp.isHttps && lanHttp.requiresPasscode)
        assertEquals("http://192.168.1.50:17582", lanHttp.originKey)
    }

    @Test
    fun enforcesSameTrustedOriginForJsBridge() {
        val origin = "https://desktop.tailnet.ts.net:7443"
        assertTrue(HostAllowlist.isSameTrustedOrigin("https://desktop.tailnet.ts.net:7443/display/1", origin))
        assertFalse(HostAllowlist.isSameTrustedOrigin("https://other.tailnet.ts.net:7443/", origin))
        assertFalse(HostAllowlist.isSameTrustedOrigin("http://desktop.tailnet.ts.net:7443/", origin))
        assertFalse(HostAllowlist.isSameTrustedOrigin("about:blank", origin))
    }
}
