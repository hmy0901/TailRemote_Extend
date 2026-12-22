#include "../../shared/UpdatePolicy.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace tv::updater::policy;

static int g_checks = 0;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        ++g_checks;                                                                      \
        if (!(cond)) {                                                                   \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);         \
            std::exit(1);                                                                \
        }                                                                                \
    } while (0)

namespace {

void testSemVerOrdering() {
    CHECK(isNewerSemVer("0.1.0-beta.2", "0.1.0-beta.1"));
    CHECK(isNewerSemVer("0.1.0-beta.10", "0.1.0-beta.2")); // Numeric comparison: 10 > 2!
    CHECK(!isNewerSemVer("0.1.0-beta.2", "0.1.0-beta.10"));
    CHECK(isNewerSemVer("0.1.0-rc.1", "0.1.0-beta.10"));
    CHECK(isNewerSemVer("0.1.0", "0.1.0-rc.1"));           // Stable > prerelease
    CHECK(!isNewerSemVer("0.1.0-rc.1", "0.1.0"));          // No downgrade to prerelease
    CHECK(!isNewerSemVer("0.1.0", "0.1.0"));               // Equal is not newer
    CHECK(!isNewerSemVer("0.0.9", "0.1.0"));               // No downgrade
    CHECK(isNewerSemVer("v1.0.0", "0.9.9"));
    CHECK(!parseSemVer("not-a-version").valid);
}

void testChannelSelectionAndNoDowngrade() {
    std::vector<ReleaseCandidate> releases = {
        {"v0.1.0-beta.1", "0.1.0-beta.1", "beta1", "", "", "", false, true},
        {"v0.1.0-beta.2", "0.1.0-beta.2", "beta2", "", "", "", false, true},
        {"v0.1.0-beta.10", "0.1.0-beta.10", "beta10", "", "", "", false, true},
        {"v0.1.0", "0.1.0", "stable", "", "", "", false, false},
        {"v0.2.0-beta.1", "0.2.0-beta.1", "next-beta", "", "", "", false, true},
        {"v0.3.0", "0.3.0", "draft-rel", "", "", "", true, false}, // draft must be ignored!
    };

    // Stable channel from 0.1.0-beta.1: ignores 0.2.0-beta.1 and draft 0.3.0, picks 0.1.0
    auto stablePick = selectBestRelease(releases, "0.1.0-beta.1", UpdateChannel::Stable);
    CHECK(stablePick.has_value());
    CHECK(stablePick->version == "0.1.0");

    // Stable channel already on 0.1.0: no newer stable release (ignores 0.2.0-beta.1 & draft 0.3.0)
    auto stableNone = selectBestRelease(releases, "0.1.0", UpdateChannel::Stable);
    CHECK(!stableNone.has_value());

    // Beta channel from 0.1.0-beta.2: picks highest overall (0.2.0-beta.1)
    auto betaPick = selectBestRelease(releases, "0.1.0-beta.2", UpdateChannel::Beta);
    CHECK(betaPick.has_value());
    CHECK(betaPick->version == "0.2.0-beta.1");

    // Beta channel from 0.2.0-beta.1: must NOT downgrade to 0.1.0 or 0.1.0-beta.10!
    auto betaNoDowngrade = selectBestRelease(releases, "0.2.0-beta.1", UpdateChannel::Beta);
    CHECK(!betaNoDowngrade.has_value());

    // Switching from beta 0.2.0-beta.1 back to stable channel must NOT downgrade to 0.1.0!
    auto switchStableNoDowngrade = selectBestRelease(releases, "0.2.0-beta.1", UpdateChannel::Stable);
    CHECK(!switchStableNoDowngrade.has_value());
}

void testUrlAllowlistRejectsUpstreamAndHttp() {
    CHECK(isApprovedReleaseAssetUrl("https://github.com/hmy0901/TailRemote_Extend/releases/download/v0.1.0-beta.1/update-manifest.json"));
    CHECK(isApprovedReleaseAssetUrl("https://objects.githubusercontent.com/github-production-release-asset-2e65be/abc"));
    CHECK(isApprovedReleaseAssetUrl("https://release-assets.githubusercontent.com/asset.zip"));

    // Must reject HTTP, upstream repo, upstream updates.tailremote.com, evil hosts, userinfo, custom ports
    CHECK(!isApprovedReleaseAssetUrl("http://github.com/hmy0901/TailRemote_Extend/releases/download/v0.1.0/a.zip"));
    CHECK(!isApprovedReleaseAssetUrl("https://github.com/LewisOrton/tailremote/releases/download/v2.4.0/a.zip"));
    CHECK(!isApprovedReleaseAssetUrl("https://updates.tailremote.com/latest.json"));
    CHECK(!isApprovedReleaseAssetUrl("https://evil.example.com/a.zip"));
    CHECK(!isApprovedReleaseAssetUrl("https://user@github.com/hmy0901/TailRemote_Extend/a.zip"));
    CHECK(!isApprovedReleaseAssetUrl("https://github.com:8443/hmy0901/TailRemote_Extend/a.zip"));
}

void testDerSignatureDecodeToRaw64() {
    // Valid ASN.1 DER ECDSA P-256 signature with 33-byte leading-zero r and 32-byte s
    std::vector<uint8_t> der;
    der.push_back(0x30);
    der.push_back(69); // total inner len: (2+33) + (2+32) = 69
    der.push_back(0x02);
    der.push_back(33);
    der.push_back(0x00);
    for (int i = 0; i < 32; ++i) der.push_back(static_cast<uint8_t>(0x80 + i));
    der.push_back(0x02);
    der.push_back(32);
    for (int i = 0; i < 32; ++i) der.push_back(static_cast<uint8_t>(0x10 + i));

    // Encode DER to base64
    static constexpr char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string encoded;
    for (size_t i = 0; i < der.size(); i += 3) {
        uint32_t v = static_cast<uint32_t>(der[i]) << 16;
        if (i + 1 < der.size()) v |= static_cast<uint32_t>(der[i + 1]) << 8;
        if (i + 2 < der.size()) v |= static_cast<uint32_t>(der[i + 2]);
        encoded.push_back(b64[(v >> 18) & 63]);
        encoded.push_back(b64[(v >> 12) & 63]);
        encoded.push_back(i + 1 < der.size() ? b64[(v >> 6) & 63] : '=');
        encoded.push_back(i + 2 < der.size() ? b64[v & 63] : '=');
    }

    auto raw64 = decodeEcdsaP256SigToRaw64(encoded);
    CHECK(raw64.has_value());
    CHECK((*raw64)[0] == 0x80);
    CHECK((*raw64)[31] == 0x9F);
    CHECK((*raw64)[32] == 0x10);
    CHECK((*raw64)[63] == 0x2F);

    // Invalid / corrupt signature must fail decode
    CHECK(!decodeEcdsaP256SigToRaw64("not-valid-base64!!!").has_value());
    CHECK(!decodeEcdsaP256SigToRaw64("AAAA").has_value());
}

} // namespace

int main() {
    testSemVerOrdering();
    testChannelSelectionAndNoDowngrade();
    testUrlAllowlistRejectsUpstreamAndHttp();
    testDerSignatureDecodeToRaw64();

    // Explicit beta.1 -> beta.2 upgrade compatibility checks
    {
        CHECK(isNewerSemVer("0.1.0-beta.2", "0.1.0-beta.1"));
        CHECK(!isNewerSemVer("0.1.0-beta.1", "0.1.0-beta.2"));
        std::vector<ReleaseCandidate> rels;
        rels.push_back({"v0.1.0-beta.1", "0.1.0-beta.1", "beta1", "", "", "", false, true});
        rels.push_back({"v0.1.0-beta.2", "0.1.0-beta.2", "beta2", "", "", "", false, true});
        auto betaPick = selectBestRelease(rels, "0.1.0-beta.1", UpdateChannel::Beta);
        CHECK(betaPick.has_value() && betaPick->version == "0.1.0-beta.2");
        auto stablePick = selectBestRelease(rels, "0.1.0-beta.1", UpdateChannel::Stable);
        CHECK(!stablePick.has_value());
        auto noDowngrade = selectBestRelease(rels, "0.1.0-beta.2", UpdateChannel::Beta);
        CHECK(!noDowngrade.has_value());
    }

    std::printf("test_updater_extend: %d checks passed\n", g_checks);
    return 0;
}
