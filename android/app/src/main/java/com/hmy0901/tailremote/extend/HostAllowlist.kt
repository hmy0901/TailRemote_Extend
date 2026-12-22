package com.hmy0901.tailremote.extend

import java.net.URI
import java.util.Locale

/**
 * Strict host allowlist for TailRemote_Extend Native Android client.
 *
 * Allows:
 *  - HTTPS origins on Tailscale MagicDNS (*.ts.net), CGNAT IPv4 (100.64.0.0/10),
 *    or ULA IPv6 (fd7a:115c:a1e0::/48)
 *  - HTTPS origins on explicitly user-approved RFC 1918 private LAN hosts
 *  - HTTP signaling ONLY on explicitly user-approved RFC 1918 private LAN Direct hosts
 *    (which require passcode authentication and always encrypt media via WebRTC DTLS-SRTP)
 *
 * Rejects file://, content://, javascript:, intent://, credentials in URL,
 * cleartext HTTP on Tailscale or public hosts, and arbitrary external origins.
 */
object HostAllowlist {

    data class ValidationResult(
        val allowed: Boolean,
        val normalizedUrl: String = "",
        val originKey: String = "",
        val isHttps: Boolean = true,
        val requiresPasscode: Boolean = false,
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
        val lowerTrim = trimmed.lowercase(Locale.US)
        if (lowerTrim.startsWith("file:") || lowerTrim.startsWith("content:") ||
            lowerTrim.startsWith("javascript:") || lowerTrim.startsWith("intent:") ||
            lowerTrim.startsWith("data:")
        ) {
            return ValidationResult(false, reason = "Unsupported URL scheme.")
        }

        val hasExplicitScheme = trimmed.contains("://")
        val withScheme = if (hasExplicitScheme) trimmed else "https://$trimmed"
        val uri = try {
            URI(withScheme)
        } catch (_: Exception) {
            return ValidationResult(false, reason = "Malformed URL.")
        }

        val scheme = uri.scheme?.lowercase(Locale.US) ?: ""
        if (scheme != "https" && scheme != "http") {
            return ValidationResult(false, reason = "Only HTTPS (or approved private LAN Direct HTTP) is permitted.")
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

        val isTs = isTailscaleHost(rawHost)
        val isLan = isPrivateLanIpv4(rawHost)
        val lanApproved = isLan && approvedLanHosts.any { it.equals(rawHost, ignoreCase = true) }

        if (scheme == "http") {
            if (!isLan || isTs) {
                return ValidationResult(
                    false,
                    reason = "Plaintext HTTP is only permitted for explicitly approved private LAN Direct hosts."
                )
            }
            if (!lanApproved) {
                return ValidationResult(
                    false,
                    reason = "Private LAN host '$rawHost' requires explicit user confirmation."
                )
            }
        } else {
            if (!isTs && !lanApproved) {
                return ValidationResult(
                    false,
                    reason = "Host '$rawHost' is not a trusted Tailscale (*.ts.net / 100.64.0.0/10 / fd7a:115c:a1e0::/48) or approved private LAN host."
                )
            }
        }

        val isHttps = scheme == "https"
        val effectivePort = when {
            port != -1 -> port
            !hasExplicitScheme && isTs -> 7443
            isHttps -> 443
            else -> 17582
        }
        val hostPart = if (rawHost.contains(':') && !rawHost.startsWith("[")) "[$rawHost]" else rawHost
        val defaultPort = if (isHttps) 443 else 80
        val portPart = if (effectivePort != defaultPort) ":$effectivePort" else ""
        val pathPart = uri.rawPath?.takeIf { it.isNotEmpty() } ?: "/"
        val queryPart = uri.rawQuery?.let { "?$it" } ?: ""
        val originKey = "$scheme://$hostPart$portPart"
        val normalized = "$originKey$pathPart$queryPart"
        return ValidationResult(
            allowed = true,
            normalizedUrl = normalized,
            originKey = originKey,
            isHttps = isHttps,
            requiresPasscode = isLan && !isTs
        )
    }

    fun isSameTrustedOrigin(url: String?, expectedOriginKey: String?): Boolean {
        if (url.isNullOrBlank() || expectedOriginKey.isNullOrBlank()) return false
        val uri = try {
            URI(url)
        } catch (_: Exception) {
            return false
        }
        val scheme = uri.scheme?.lowercase(Locale.US) ?: return false
        if (scheme != "https" && scheme != "http") return false
        if (!uri.rawUserInfo.isNullOrEmpty()) return false
        val rawHost = uri.host?.lowercase(Locale.US)?.trimEnd('.') ?: return false
        val hostPart = if (rawHost.contains(':') && !rawHost.startsWith("[")) "[$rawHost]" else rawHost
        val defaultPort = if (scheme == "https") 443 else 80
        val portPart = if (uri.port > 0 && uri.port != defaultPort) ":${uri.port}" else ""
        val origin = "$scheme://$hostPart$portPart"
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
            127 -> true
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
