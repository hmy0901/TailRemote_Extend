package com.hmy0901.tailremote.extend

import java.net.URI
import java.util.Locale

/**
 * Strict WebView host allowlist for TailRemote_Extend.
 *
 * Allows ONLY HTTPS origins matching:
 *  - Tailscale MagicDNS (*.ts.net)
 *  - Tailscale CGNAT IPv4 (100.64.0.0/10)
 *  - Tailscale ULA IPv6 (fd7a:115c:a1e0::/48)
 *  - Explicitly user-approved RFC 1918 private LAN HTTPS hosts
 *
 * Rejects file://, content://, javascript:, intent://, credentials in URL,
 * cleartext HTTP, and arbitrary external origins.
 */
object HostAllowlist {

    data class ValidationResult(
        val allowed: Boolean,
        val normalizedUrl: String = "",
        val originKey: String = "",
        val reason: String = ""
    )

    fun normalizeAndValidate(
        rawUrl: String,
        approvedLanHosts: Set<String> = emptySet()
    ): ValidationResult {
        val trimmed = rawUrl.trim()
        if (trimmed.isEmpty()) {
            return ValidationResult(false, reason = "Host URL is empty.")
        }
        val withScheme = if (trimmed.contains("://")) trimmed else "https://$trimmed"
        val uri = try {
            URI(withScheme)
        } catch (e: Exception) {
            return ValidationResult(false, reason = "Malformed URL.")
        }

        val scheme = uri.scheme?.lowercase(Locale.US) ?: ""
        if (scheme != "https") {
            return ValidationResult(false, reason = "Only HTTPS connections are permitted.")
        }
        if (!uri.rawUserInfo.isNullOrEmpty()) {
            return ValidationResult(false, reason = "Embedded URL credentials are not permitted.")
        }
        val rawHost = uri.host?.lowercase(Locale.US)?.trimEnd('.') ?: ""
        if (rawHost.isEmpty()) {
            return ValidationResult(false, reason = "Missing hostname.")
        }
        val port = uri.port
        if (port != -1 && (port < 1 || port > 65535)) {
            return ValidationResult(false, reason = "Invalid port number.")
        }

        val trusted = isTailscaleMagicDns(rawHost) ||
            isTailscaleIpv4(rawHost) ||
            isTailscaleIpv6(rawHost) ||
            (isPrivateLanIpv4(rawHost) && approvedLanHosts.any { it.equals(rawHost, ignoreCase = true) })

        if (!trusted) {
            return ValidationResult(
                false,
                reason = "Host '$rawHost' is not a trusted Tailscale (*.ts.net / 100.64.0.0/10 / fd7a:115c:a1e0::/48) or approved private LAN HTTPS host."
            )
        }

        val effectivePort = if (port == -1 && isTailscaleHost(rawHost) && !trimmed.contains("://")) 7443 else port
        val hostPart = if (rawHost.contains(':') && !rawHost.startsWith("[")) "[$rawHost]" else rawHost
        val portPart = if (effectivePort > 0 && effectivePort != 443) ":$effectivePort" else ""
        val pathPart = uri.rawPath?.takeIf { it.isNotEmpty() } ?: "/"
        val queryPart = uri.rawQuery?.let { "?$it" } ?: ""
        val originKey = "https://$hostPart$portPart"
        val normalized = "$originKey$pathPart$queryPart"
        return ValidationResult(true, normalizedUrl = normalized, originKey = originKey)
    }

    fun isSameTrustedOrigin(url: String?, expectedOriginKey: String?): Boolean {
        if (url.isNullOrBlank() || expectedOriginKey.isNullOrBlank()) return false
        val uri = try {
            URI(url)
        } catch (_: Exception) {
            return false
        }
        if (!uri.scheme.equals("https", ignoreCase = true)) return false
        if (!uri.rawUserInfo.isNullOrEmpty()) return false
        val rawHost = uri.host?.lowercase(Locale.US)?.trimEnd('.') ?: return false
        val hostPart = if (rawHost.contains(':') && !rawHost.startsWith("[")) "[$rawHost]" else rawHost
        val portPart = if (uri.port > 0 && uri.port != 443) ":${uri.port}" else ""
        val origin = "https://$hostPart$portPart"
        return origin.equals(expectedOriginKey, ignoreCase = true)
    }

    fun isTailscaleHost(host: String): Boolean {
        val h = host.lowercase(Locale.US).trimEnd('.')
        return isTailscaleMagicDns(h) || isTailscaleIpv4(h) || isTailscaleIpv6(h)
    }

    fun isTailscaleMagicDns(host: String): Boolean {
        val h = host.lowercase(Locale.US).trimEnd('.')
        return h.endsWith(".ts.net") && h.length > ".ts.net".length && !h.startsWith(".")
    }

    fun isTailscaleIpv4(host: String): Boolean {
        val parts = parseIpv4(host) ?: return false
        // 100.64.0.0/10 => 100.64.0.0 .. 100.127.255.255
        return parts[0] == 100 && parts[1] in 64..127
    }

    fun isTailscaleIpv6(host: String): Boolean {
        val clean = host.trim('[', ']').lowercase(Locale.US)
        return clean.startsWith("fd7a:115c:a1e0:")
    }

    fun isPrivateLanIpv4(host: String): Boolean {
        val parts = parseIpv4(host) ?: return false
        return when (parts[0]) {
            10 -> true
            172 -> parts[1] in 16..31
            192 -> parts[1] == 168
            else -> false
        }
    }

    private fun parseIpv4(host: String): IntArray? {
        val segs = host.split('.')
        if (segs.size != 4) return null
        val out = IntArray(4)
        for (i in 0 until 4) {
            val s = segs[i]
            if (s.isEmpty() || s.length > 3 || !s.all { it.isDigit() }) return null
            val v = s.toIntOrNull() ?: return null
            if (v !in 0..255) return null
            out[i] = v
        }
        return out
    }
}
