#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace tv::updater::policy {

inline constexpr const char* kRepoSlug = "hmy0901/TailRemote_Extend";
inline constexpr const char* kReleasesPageUrl = "https://github.com/hmy0901/TailRemote_Extend/releases";
inline constexpr const wchar_t* kReleasesApiUrlW =
    L"https://api.github.com/repos/hmy0901/TailRemote_Extend/releases?per_page=20";

// Pinned ECDSA P-256 (prime256v1) release manifest signing public key (uncompressed X || Y, 64 bytes).
// Private key is stored offline outside the repository and injected only in protected release builds.
// Public key SPKI SHA-256: 3090fe464fdf5e014660a2833c3b3137f13376f23f1ad083ea1ee00fc6d5ce87
inline constexpr std::array<uint8_t, 64> kReleaseSigningPubKeyXY = {
    0x88, 0x7a, 0x2f, 0xbf, 0x87, 0x66, 0x68, 0x7a, 0x0a, 0x6a, 0x6e, 0xd4, 0x6a, 0x92, 0x90, 0xe8,
    0x6a, 0xcf, 0x97, 0xbc, 0xcb, 0x6d, 0x7e, 0x3b, 0x8c, 0x7f, 0xb1, 0x25, 0x64, 0xbb, 0xb7, 0x58,
    0x78, 0xb2, 0xce, 0x8c, 0x9f, 0x6b, 0xe7, 0x7c, 0xe2, 0xc6, 0x5e, 0x98, 0xff, 0x84, 0xa3, 0x25,
    0x8a, 0x3c, 0x3b, 0x42, 0xe5, 0xfe, 0xcf, 0xfb, 0xff, 0x97, 0xb4, 0x62, 0xe5, 0x3e, 0x47, 0x2f,
};

enum class UpdateChannel {
    Stable,
    Beta,
};

inline std::string channelToString(UpdateChannel ch) {
    return ch == UpdateChannel::Beta ? "beta" : "stable";
}

inline UpdateChannel parseChannel(std::string_view raw, UpdateChannel fallback = UpdateChannel::Stable) {
    std::string lower;
    lower.reserve(raw.size());
    for (unsigned char c : raw) {
        if (!std::isspace(c)) lower.push_back(static_cast<char>(std::tolower(c)));
    }
    if (lower == "beta" || lower == "prerelease") return UpdateChannel::Beta;
    if (lower == "stable" || lower == "release") return UpdateChannel::Stable;
    return fallback;
}

struct SemVer {
    int major = 0;
    int minor = 0;
    int patch = 0;
    std::vector<std::string> prerelease;
    bool valid = false;

    bool isPrerelease() const { return !prerelease.empty(); }
};

inline SemVer parseSemVer(std::string_view raw) {
    SemVer v;
    while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.front()))) raw.remove_prefix(1);
    while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.back()))) raw.remove_suffix(1);
    if (!raw.empty() && (raw.front() == 'v' || raw.front() == 'V')) raw.remove_prefix(1);
    if (raw.empty()) return v;

    if (const size_t plus = raw.find('+'); plus != std::string_view::npos) {
        raw = raw.substr(0, plus);
    }
    std::string_view core = raw;
    std::string_view pre;
    if (const size_t dash = raw.find('-'); dash != std::string_view::npos) {
        core = raw.substr(0, dash);
        pre = raw.substr(dash + 1);
        if (pre.empty()) return v;
    }

    auto parseUint = [](std::string_view s, int& out) -> bool {
        if (s.empty() || s.size() > 9) return false;
        int acc = 0;
        for (unsigned char c : s) {
            if (c < '0' || c > '9') return false;
            acc = acc * 10 + (c - '0');
        }
        out = acc;
        return true;
    };

    const size_t d1 = core.find('.');
    if (d1 == std::string_view::npos) return v;
    const size_t d2 = core.find('.', d1 + 1);
    int maj = 0, min = 0, pat = 0;
    if (!parseUint(core.substr(0, d1), maj)) return v;
    if (d2 == std::string_view::npos) {
        if (!parseUint(core.substr(d1 + 1), min)) return v;
    } else {
        if (core.find('.', d2 + 1) != std::string_view::npos) return v;
        if (!parseUint(core.substr(d1 + 1, d2 - d1 - 1), min)) return v;
        if (!parseUint(core.substr(d2 + 1), pat)) return v;
    }

    if (!pre.empty()) {
        size_t start = 0;
        while (start <= pre.size()) {
            const size_t dot = pre.find('.', start);
            std::string_view id = (dot == std::string_view::npos)
                ? pre.substr(start)
                : pre.substr(start, dot - start);
            if (id.empty()) return SemVer{};
            for (unsigned char c : id) {
                if (!(std::isalnum(c) || c == '-')) return SemVer{};
            }
            v.prerelease.emplace_back(id);
            if (dot == std::string_view::npos) break;
            start = dot + 1;
        }
    }

    v.major = maj;
    v.minor = min;
    v.patch = pat;
    v.valid = true;
    return v;
}

// Strict SemVer 2.0.0 comparison: returns -1 if a < b, 0 if a == b, +1 if a > b.
inline int compareSemVer(const SemVer& a, const SemVer& b) {
    if (a.major != b.major) return a.major < b.major ? -1 : 1;
    if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
    if (a.patch != b.patch) return a.patch < b.patch ? -1 : 1;

    const bool aPre = a.isPrerelease();
    const bool bPre = b.isPrerelease();
    if (!aPre && !bPre) return 0;
    if (!aPre && bPre) return 1;  // 1.0.0 > 1.0.0-beta.1
    if (aPre && !bPre) return -1; // 1.0.0-beta.1 < 1.0.0

    auto isAllDigits = [](std::string_view s) {
        return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return c >= '0' && c <= '9'; });
    };

    const size_t n = std::min(a.prerelease.size(), b.prerelease.size());
    for (size_t i = 0; i < n; ++i) {
        const auto& sa = a.prerelease[i];
        const auto& sb = b.prerelease[i];
        if (sa == sb) continue;
        const bool na = isAllDigits(sa);
        const bool nb = isAllDigits(sb);
        if (na && nb) {
            // Compare numeric identifiers by integer value (ignoring leading zeros)
            auto stripZeros = [](std::string_view s) {
                size_t pos = 0;
                while (pos + 1 < s.size() && s[pos] == '0') ++pos;
                return s.substr(pos);
            };
            const auto za = stripZeros(sa);
            const auto zb = stripZeros(sb);
            if (za.size() != zb.size()) return za.size() < zb.size() ? -1 : 1;
            return za < zb ? -1 : 1;
        }
        if (na != nb) return na ? -1 : 1; // Numeric identifiers have lower precedence than non-numeric
        return sa < sb ? -1 : 1;
    }
    if (a.prerelease.size() != b.prerelease.size()) {
        return a.prerelease.size() < b.prerelease.size() ? -1 : 1;
    }
    return 0;
}

inline bool isNewerSemVer(std::string_view candidate, std::string_view current) {
    const auto a = parseSemVer(candidate);
    const auto b = parseSemVer(current);
    if (!a.valid || !b.valid) return false;
    return compareSemVer(a, b) > 0;
}

struct ReleaseCandidate {
    std::string tag;
    std::string version;
    std::string notes;
    std::string htmlUrl;
    std::string manifestUrl;
    std::string manifestSigUrl;
    bool draft = false;
    bool prerelease = false;
};

// Selects the highest eligible release strictly newer than currentVersion for the requested channel.
// - Stable channel: accepts ONLY non-draft, non-prerelease releases with non-prerelease SemVer.
// - Beta channel: accepts non-draft prerelease AND stable releases.
// - Never selects a version <= currentVersion (prevents accidental downgrade).
inline std::optional<ReleaseCandidate> selectBestRelease(const std::vector<ReleaseCandidate>& releases,
                                                         std::string_view currentVersion,
                                                         UpdateChannel channel) {
    const SemVer current = parseSemVer(currentVersion);
    if (!current.valid) return std::nullopt;

    std::optional<ReleaseCandidate> best;
    SemVer bestVer;

    for (const auto& rel : releases) {
        if (rel.draft) continue;
        const std::string_view verStr = !rel.version.empty() ? std::string_view(rel.version) : std::string_view(rel.tag);
        const SemVer ver = parseSemVer(verStr);
        if (!ver.valid) continue;
        const bool isPre = rel.prerelease || ver.isPrerelease();
        if (channel == UpdateChannel::Stable && isPre) continue;
        if (compareSemVer(ver, current) <= 0) continue;
        if (!best || compareSemVer(ver, bestVer) > 0) {
            best = rel;
            bestVer = ver;
        }
    }
    return best;
}

// Validates that an update download/manifest URL uses HTTPS on an approved GitHub release host.
// Strictly rejects HTTP, upstream tailremote.com URLs, userinfo, and non-443 ports.
inline bool isApprovedReleaseAssetUrl(std::string_view url) {
    if (url.size() <= 8) return false;
    for (unsigned char c : url) {
        if (c <= 0x20 || c >= 0x7f) return false;
    }
    std::string scheme(url.substr(0, 8));
    for (auto& c : scheme) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (scheme != "https://") return false;

    const std::string_view rest = url.substr(8);
    const size_t slash = rest.find('/');
    if (slash == std::string_view::npos || slash == 0 || slash + 1 >= rest.size()) return false;
    const std::string_view authority = rest.substr(0, slash);
    if (authority.find('@') != std::string_view::npos ||
        authority.find('\\') != std::string_view::npos ||
        authority.find('?') != std::string_view::npos ||
        authority.find('#') != std::string_view::npos) {
        return false;
    }
    std::string_view hostView = authority;
    if (const size_t colon = authority.find(':'); colon != std::string_view::npos) {
        if (authority.substr(colon) != ":443") return false;
        hostView = authority.substr(0, colon);
    }
    if (hostView.empty()) return false;

    std::string host(hostView);
    for (auto& c : host) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

    if (host == "github.com") {
        // Restrict github.com downloads strictly to our repository path!
        const std::string_view path = rest.substr(slash);
        std::string lowerPath(path.substr(0, std::min<size_t>(path.size(), 64)));
        for (auto& c : lowerPath) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return lowerPath.rfind("/hmy0901/tailremote_extend/", 0) == 0;
    }

    static constexpr std::string_view kAllowedCdnHosts[] = {
        "api.github.com",
        "objects.githubusercontent.com",
        "release-assets.githubusercontent.com",
        "github-releases.githubusercontent.com",
    };
    for (const auto allowed : kAllowedCdnHosts) {
        if (host == allowed) return true;
    }
    return false;
}

inline std::vector<uint8_t> base64Decode(std::string_view input) {
    static constexpr int8_t kTable[256] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
        52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-2,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
        15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
        41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1
    };
    std::vector<uint8_t> out;
    out.reserve((input.size() * 3) / 4);
    uint32_t buf = 0;
    int bits = 0;
    for (unsigned char c : input) {
        if (std::isspace(c)) continue;
        const int8_t val = kTable[c];
        if (val == -2) break; // '=' padding
        if (val < 0) return {};
        buf = (buf << 6) | static_cast<uint32_t>(val);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<uint8_t>((buf >> bits) & 0xFFu));
        }
    }
    return out;
}

// Converts an ASN.1 DER ECDSA P-256 signature (as produced by OpenSSL / Java SHA256withECDSA)
// OR a raw 64-byte IEEE P1363 signature into a fixed 64-byte (r || s) buffer for Windows CNG.
inline std::optional<std::array<uint8_t, 64>> decodeEcdsaP256SigToRaw64(std::string_view sigBase64) {
    const auto bytes = base64Decode(sigBase64);
    if (bytes.size() == 64) {
        std::array<uint8_t, 64> raw{};
        std::copy(bytes.begin(), bytes.end(), raw.begin());
        return raw;
    }
    // Parse ASN.1 DER: 0x30 <seqLen> 0x02 <rLen> <rBytes> 0x02 <sLen> <sBytes>
    if (bytes.size() < 8 || bytes[0] != 0x30) return std::nullopt;
    size_t pos = 1;
    size_t seqLen = bytes[pos++];
    if (seqLen & 0x80u) return std::nullopt; // P-256 DER signatures are <= 72 bytes
    if (pos + seqLen != bytes.size()) return std::nullopt;

    auto readInt32 = [&](uint8_t* dst32) -> bool {
        if (pos + 2 > bytes.size() || bytes[pos++] != 0x02) return false;
        size_t len = bytes[pos++];
        if (len == 0 || pos + len > bytes.size()) return false;
        // Strip single leading zero padding byte if present
        if (bytes[pos] == 0x00 && len > 1) {
            ++pos;
            --len;
        }
        if (len > 32) return false;
        std::fill(dst32, dst32 + 32, uint8_t{0});
        std::copy(bytes.begin() + static_cast<std::ptrdiff_t>(pos),
                  bytes.begin() + static_cast<std::ptrdiff_t>(pos + len),
                  dst32 + (32 - len));
        pos += len;
        return true;
    };

    std::array<uint8_t, 64> raw{};
    if (!readInt32(raw.data()) || !readInt32(raw.data() + 32) || pos != bytes.size()) {
        return std::nullopt;
    }
    return raw;
}

} // namespace tv::updater::policy
