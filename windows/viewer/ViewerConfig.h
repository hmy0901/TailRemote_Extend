#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace tv::viewer {

inline std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return out;
}

inline std::string trimAscii(std::string_view s) {
    const auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) return {};
    const auto last = s.find_last_not_of(" \t\r\n");
    return std::string(s.substr(first, last - first + 1));
}

inline bool parseIpv4(std::string_view host, std::array<uint8_t, 4>& out) noexcept {
    size_t pos = 0;
    for (int part = 0; part < 4; ++part) {
        if (pos >= host.size()) return false;
        uint32_t val = 0;
        size_t digits = 0;
        while (pos < host.size() && host[pos] >= '0' && host[pos] <= '9') {
            val = val * 10u + static_cast<uint32_t>(host[pos] - '0');
            if (val > 255u) return false;
            ++digits;
            ++pos;
        }
        if (digits == 0) return false;
        out[static_cast<size_t>(part)] = static_cast<uint8_t>(val);
        if (part < 3) {
            if (pos >= host.size() || host[pos] != '.') return false;
            ++pos;
        }
    }
    return pos == host.size();
}

inline bool isTailscaleIpv4(std::string_view host) noexcept {
    std::array<uint8_t, 4> ip{};
    if (!parseIpv4(host, ip)) return false;
    // Tailscale CGNAT: 100.64.0.0/10
    return ip[0] == 100u && (ip[1] >= 64u && ip[1] <= 127u);
}

inline bool isPrivateLanIpv4(std::string_view host) noexcept {
    std::array<uint8_t, 4> ip{};
    if (!parseIpv4(host, ip)) return false;
    if (ip[0] == 10u) return true;
    if (ip[0] == 172u && ip[1] >= 16u && ip[1] <= 31u) return true;
    if (ip[0] == 192u && ip[1] == 168u) return true;
    if (ip[0] == 127u) return true; // loopback for local diagnostics
    return false;
}

inline bool isTailscaleIpv6(std::string_view host) noexcept {
    std::string low = toLowerAscii(host);
    if (!low.empty() && low.front() == '[' && low.back() == ']') {
        low = low.substr(1, low.size() - 2);
    }
    return low.starts_with("fd7a:115c:a1e0:");
}

inline bool isTailscaleMagicDns(std::string_view host) noexcept {
    const std::string low = toLowerAscii(host);
    if (low.size() <= 7 || !low.ends_with(".ts.net")) return false;
    for (char c : low) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.';
        if (!ok) return false;
    }
    return low.front() != '.' && low.front() != '-';
}

struct ParsedUrl {
    std::string scheme;
    std::string host;
    int port = 443;
    std::string path = "/";
    std::string originKey;
    bool valid = false;
};

inline ParsedUrl parseViewerUrl(std::string_view rawInput, bool allowPrivateLanHttps = true) {
    ParsedUrl out{};
    std::string s = trimAscii(rawInput);
    if (s.empty()) return out;
    // Block dangerous schemes explicitly.
    const std::string low = toLowerAscii(s);
    if (low.starts_with("file:") || low.starts_with("javascript:") ||
        low.starts_with("data:") || low.starts_with("content:") || low.starts_with("about:")) {
        return out;
    }
    if (low.starts_with("http://")) {
        return out; // Require HTTPS everywhere (no plaintext credentials or stream signaling).
    }
    if (!low.starts_with("https://")) {
        s = "https://" + s;
    }
    const size_t afterScheme = s.find("://");
    if (afterScheme == std::string::npos) return out;
    out.scheme = "https";
    const size_t authStart = afterScheme + 3;
    size_t pathStart = s.find('/', authStart);
    std::string authority = (pathStart == std::string::npos) ? s.substr(authStart) : s.substr(authStart, pathStart - authStart);
    out.path = (pathStart == std::string::npos) ? "/" : s.substr(pathStart);
    if (authority.empty() || authority.find('@') != std::string::npos) return out; // reject userinfo phishing

    if (authority.front() == '[') {
        const size_t close = authority.find(']');
        if (close == std::string::npos) return out;
        out.host = authority.substr(0, close + 1);
        if (close + 1 < authority.size()) {
            if (authority[close + 1] != ':') return out;
            const std::string portStr = authority.substr(close + 2);
            if (portStr.empty()) return out;
            int p = 0;
            for (char c : portStr) {
                if (c < '0' || c > '9') return out;
                p = p * 10 + (c - '0');
                if (p > 65535) return out;
            }
            if (p <= 0) return out;
            out.port = p;
        }
    } else {
        const size_t colon = authority.rfind(':');
        if (colon != std::string::npos) {
            out.host = toLowerAscii(authority.substr(0, colon));
            const std::string portStr = authority.substr(colon + 1);
            if (portStr.empty()) return out;
            int p = 0;
            for (char c : portStr) {
                if (c < '0' || c > '9') return out;
                p = p * 10 + (c - '0');
                if (p > 65535) return out;
            }
            if (p <= 0) return out;
            out.port = p;
        } else {
            out.host = toLowerAscii(authority);
        }
    }

    const bool trusted = isTailscaleMagicDns(out.host) ||
                         isTailscaleIpv4(out.host) ||
                         isTailscaleIpv6(out.host) ||
                         (allowPrivateLanHttps && isPrivateLanIpv4(out.host));
    if (!trusted) return out;

    out.originKey = "https://" + out.host + ":" + std::to_string(out.port);
    out.valid = true;
    return out;
}

inline bool isSameOriginUrl(std::string_view url, std::string_view activeOriginKey, bool allowPrivateLanHttps = true) {
    if (activeOriginKey.empty()) return false;
    const ParsedUrl p = parseViewerUrl(url, allowPrivateLanHttps);
    return p.valid && p.originKey == activeOriginKey;
}

struct HotkeySpec {
    bool ctrl = true;
    bool alt = true;
    bool shift = false;
    bool win = false;
    uint32_t vk = 0x13u; // VK_PAUSE default
};

inline HotkeySpec parseReleaseHotkey(std::string_view spec) {
    HotkeySpec out{};
    out.ctrl = out.alt = out.shift = out.win = false;
    out.vk = 0;
    size_t pos = 0;
    while (pos <= spec.size()) {
        size_t plus = spec.find('+', pos);
        const std::string token = toLowerAscii(trimAscii(
            plus == std::string_view::npos ? spec.substr(pos) : spec.substr(pos, plus - pos)));
        if (token == "ctrl" || token == "control") out.ctrl = true;
        else if (token == "alt" || token == "option") out.alt = true;
        else if (token == "shift") out.shift = true;
        else if (token == "win" || token == "meta" || token == "super") out.win = true;
        else if (token == "pause") out.vk = 0x13u;
        else if (token == "esc" || token == "escape") out.vk = 0x1Bu;
        else if (token == "f11") out.vk = 0x7Au;
        else if (token == "f12") out.vk = 0x7Bu;
        else if (token.size() == 1 && token[0] >= 'a' && token[0] <= 'z') {
            out.vk = static_cast<uint32_t>(token[0] - 'a' + 'A');
        } else if (token.size() == 1 && token[0] >= '0' && token[0] <= '9') {
            out.vk = static_cast<uint32_t>(token[0]);
        }
        if (plus == std::string_view::npos) break;
        pos = plus + 1;
    }
    if (out.vk == 0) {
        out.ctrl = true;
        out.alt = true;
        out.vk = 0x13u; // safe default Ctrl+Alt+Pause
    }
    return out;
}

inline bool matchesReleaseHotkey(const HotkeySpec& spec, uint32_t vk,
                                 bool ctrlDown, bool altDown, bool shiftDown, bool winDown) noexcept {
    return vk == spec.vk &&
           ctrlDown == spec.ctrl &&
           altDown == spec.alt &&
           shiftDown == spec.shift &&
           winDown == spec.win;
}

struct SavedHost {
    std::string label;
    std::string url;
    bool favorite = false;
};

struct ViewerConfig {
    std::vector<SavedHost> hosts;
    std::string updateChannel = "beta"; // "stable" | "beta"
    bool autoDownloadUpdates = false;
    bool allowPrivateLanHttps = true;
    std::string releaseCaptureHotkey = "Ctrl+Alt+Pause";

    void addOrTouchHost(const std::string& url, const std::string& label = "", bool favorite = false) {
        for (auto it = hosts.begin(); it != hosts.end(); ++it) {
            if (it->url == url) {
                SavedHost entry = *it;
                if (!label.empty()) entry.label = label;
                if (favorite) entry.favorite = true;
                hosts.erase(it);
                hosts.insert(hosts.begin(), std::move(entry));
                return;
            }
        }
        SavedHost entry{label.empty() ? url : label, url, favorite};
        hosts.insert(hosts.begin(), std::move(entry));
        if (hosts.size() > 24) hosts.resize(24);
    }

    bool toggleFavorite(const std::string& url) {
        for (auto& h : hosts) {
            if (h.url == url) {
                h.favorite = !h.favorite;
                return h.favorite;
            }
        }
        return false;
    }
};

} // namespace tv::viewer
