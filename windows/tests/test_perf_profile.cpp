#include "../../shared/PerformancePolicy.h"
#include <cstdio>

using namespace tv::perf;

static int g_checks = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond); return 1; } } while (0)

int main() {
    // 1. Profile parsing and string round-trip
    {
        PerfProfile p = PerfProfile::Balanced;
        CHECK(parsePerfProfile("low-latency", p) && p == PerfProfile::LowLatency);
        CHECK(std::string_view(profileToString(p)) == "low-latency");
        CHECK(parsePerfProfile("balanced", p) && p == PerfProfile::Balanced);
        CHECK(parsePerfProfile("quality", p) && p == PerfProfile::Quality);
        CHECK(parsePerfProfile("", p) && p == PerfProfile::Balanced);
        CHECK(!parsePerfProfile("ultra-magic", p));
    }

    // 2. VBV buffer & pending frame caps tighten for low-latency without slashing resolution
    {
        const uint32_t llBuf = vbvBufferBytes(8000000, PerfProfile::LowLatency);
        const uint32_t balBuf = vbvBufferBytes(8000000, PerfProfile::Balanced);
        const uint32_t qualBuf = vbvBufferBytes(8000000, PerfProfile::Quality);
        CHECK(llBuf == 1000000u);  // 125ms
        CHECK(balBuf == 2000000u); // 250ms
        CHECK(qualBuf == 4000000u);// 500ms

        CHECK(shouldDropStaleFrame(1, false, PerfProfile::LowLatency));
        CHECK(!shouldDropStaleFrame(1, true, PerfProfile::LowLatency)); // never drop keyframe
        CHECK(!shouldDropStaleFrame(1, false, PerfProfile::Balanced));
        CHECK(shouldDropStaleFrame(2, false, PerfProfile::Balanced));
        CHECK(!shouldDropStaleFrame(2, false, PerfProfile::Quality));
        CHECK(shouldDropStaleFrame(3, false, PerfProfile::Quality));
    }

    // 3. Target FPS normalization (Auto, 30, 60, 90, 120)
    {
        CHECK(normalizeTargetFps(0, 60) == 60);
        CHECK(normalizeTargetFps(0, 120) == 120);
        CHECK(normalizeTargetFps(0, 90) == 90);
        CHECK(normalizeTargetFps(30, 120) == 30);
        CHECK(normalizeTargetFps(60, 120) == 60);
        CHECK(normalizeTargetFps(90, 120) == 90);
        CHECK(normalizeTargetFps(120, 120) == 120);
    }

    // 4. Software GDI fallback interval supports >30 FPS instead of hard-coded 33ms
    {
        CHECK(softwareGdiIntervalMs(60, PerfProfile::LowLatency) <= 16);
        CHECK(softwareGdiIntervalMs(120, PerfProfile::LowLatency) == 8);
        CHECK(softwareGdiIntervalMs(30, PerfProfile::Balanced) == 33);
    }

    // 5. Static backoff schedule converges cleanly and respects profile
    {
        CHECK(staticBackoffIntervalMs(6, PerfProfile::LowLatency) == 20);
        CHECK(staticBackoffIntervalMs(0, PerfProfile::LowLatency) == 200);
        CHECK(staticBackoffIntervalMs(0, PerfProfile::Balanced) == 250);
    }

    // 6. Start bitrate scaling stays healthy for 1080p60 & 2560x1600@120
    {
        const int b1080 = resolveStartBitrateBps(1920, 1080, 60, PerfProfile::Balanced);
        CHECK(b1080 >= 6000000 && b1080 <= 12000000);
        const int bQual = resolveStartBitrateBps(1920, 1080, 60, PerfProfile::Quality);
        CHECK(bQual > b1080);
    }

    // 7. Weighted multi-stream bandwidth sharing
    {
        const int hi = weightedStreamBitrateBps(30000000, 60, 90);
        const int lo = weightedStreamBitrateBps(30000000, 30, 90);
        CHECK(hi == 20000000);
        CHECK(lo == 10000000);
        CHECK(weightedStreamBitrateBps(30000000, 60, 60) == 30000000);
        CHECK(weightedStreamBitrateBps(2000000, 30, 120, 1500000) == 1500000);
    }

    std::printf("test_perf_profile: %d checks PASSED\n", g_checks);
    return 0;
}
