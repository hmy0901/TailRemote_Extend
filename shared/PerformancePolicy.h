#pragma once

#include <algorithm>
#include <cstdint>
#include <string_view>

namespace tv::perf {

enum class PerfProfile : uint8_t {
    LowLatency = 0,
    Balanced = 1,
    Quality = 2,
};

inline const char* profileToString(PerfProfile p) noexcept {
    switch (p) {
    case PerfProfile::LowLatency: return "low-latency";
    case PerfProfile::Quality: return "quality";
    case PerfProfile::Balanced:
    default: return "balanced";
    }
}

inline bool parsePerfProfile(std::string_view raw, PerfProfile& out) noexcept {
    if (raw == "low-latency" || raw == "low_latency" || raw == "lowlatency") {
        out = PerfProfile::LowLatency;
        return true;
    }
    if (raw == "balanced" || raw == "default" || raw.empty()) {
        out = PerfProfile::Balanced;
        return true;
    }
    if (raw == "quality") {
        out = PerfProfile::Quality;
        return true;
    }
    return false;
}

struct ProfileTuning {
    uint32_t vbvBufferDivisor = 4;      // bitrate / divisor (~250ms balanced, ~125ms low-latency)
    uint32_t qualityVsSpeed = 50;       // MFT CODECAPI_AVEncCommonQualityVsSpeed (0..100)
    int maxPendingEncoderFrames = 2;    // Drop stale input frames beyond this in-flight limit
    int minBitrateBps = 300000;
    double startBitrateFactor = 0.06;   // width * height * fps * factor (never slashes resolution)
    int startBitrateMinBps = 1500000;
    int startBitrateMaxBps = 18000000;
    int staticIdleIntervalMs = 250;     // Idle resend interval when desktop is static (4 fps)
    int gopSecondsH264 = 4;
    int maxGopSecondsHevc = 240;
    int gdiMinIntervalMs = 8;           // Allows software GDI fallback up to targetFps (no hard 33ms cap)
};

inline ProfileTuning tuningForProfile(PerfProfile p) noexcept {
    ProfileTuning t{};
    switch (p) {
    case PerfProfile::LowLatency:
        t.vbvBufferDivisor = 8u;
        t.qualityVsSpeed = 25u;
        t.maxPendingEncoderFrames = 1;
        t.minBitrateBps = 350000;
        t.startBitrateFactor = 0.065;
        t.startBitrateMinBps = 2000000;
        t.startBitrateMaxBps = 24000000;
        t.staticIdleIntervalMs = 200;
        t.gopSecondsH264 = 3;
        t.maxGopSecondsHevc = 120;
        t.gdiMinIntervalMs = 8;
        break;
    case PerfProfile::Quality:
        t.vbvBufferDivisor = 2u;
        t.qualityVsSpeed = 75u;
        t.maxPendingEncoderFrames = 3;
        t.minBitrateBps = 500000;
        t.startBitrateFactor = 0.095;
        t.startBitrateMinBps = 3000000;
        t.startBitrateMaxBps = 32000000;
        t.staticIdleIntervalMs = 250;
        t.gopSecondsH264 = 5;
        t.maxGopSecondsHevc = 240;
        t.gdiMinIntervalMs = 12;
        break;
    case PerfProfile::Balanced:
    default:
        t.vbvBufferDivisor = 4u;
        t.qualityVsSpeed = 50u;
        t.maxPendingEncoderFrames = 2;
        t.minBitrateBps = 300000;
        t.startBitrateFactor = 0.075;
        t.startBitrateMinBps = 2000000;
        t.startBitrateMaxBps = 22000000;
        t.staticIdleIntervalMs = 250;
        t.gopSecondsH264 = 4;
        t.maxGopSecondsHevc = 240;
        t.gdiMinIntervalMs = 8;
        break;
    }
    return t;
}

inline int resolveStartBitrateBps(int width, int height, int fps, PerfProfile profile) noexcept {
    const ProfileTuning t = tuningForProfile(profile);
    const double w = static_cast<double>(std::max(2, width));
    const double h = static_cast<double>(std::max(2, height));
    const double f = static_cast<double>(std::max(1, fps));
    const double raw = w * h * f * t.startBitrateFactor;
    return std::clamp(static_cast<int>(raw), t.startBitrateMinBps, t.startBitrateMaxBps);
}

inline int normalizeTargetFps(int requestedFps, int displayHz = 60) noexcept {
    if (requestedFps <= 0) {
        // Auto: target 60 FPS on normal screens; honor 90/120 Hz if advertised.
        if (displayHz >= 110) return 120;
        if (displayHz >= 82) return 90;
        return 60;
    }
    if (requestedFps >= 110) return 120;
    if (requestedFps >= 82) return 90;
    if (requestedFps >= 45) return 60;
    return 30;
}

inline bool shouldDropStaleFrame(int pendingOutputs, bool isKeyFrame, PerfProfile profile) noexcept {
    if (isKeyFrame) return false;
    const int limit = std::max(1, tuningForProfile(profile).maxPendingEncoderFrames);
    return pendingOutputs >= limit;
}

inline int staticBackoffIntervalMs(int settleRemaining, PerfProfile profile) noexcept {
    static constexpr int kLowLatencySettleMs[6] = {20, 32, 48, 72, 100, 140};
    static constexpr int kStandardSettleMs[6] = {30, 45, 65, 90, 120, 150};
    if (settleRemaining > 0) {
        const int idx = std::clamp(6 - settleRemaining, 0, 5);
        return (profile == PerfProfile::LowLatency) ? kLowLatencySettleMs[idx] : kStandardSettleMs[idx];
    }
    return tuningForProfile(profile).staticIdleIntervalMs;
}

inline int softwareGdiIntervalMs(int targetFps, PerfProfile profile) noexcept {
    const int clampedFps = std::clamp(targetFps, 1, 120);
    const int minMs = tuningForProfile(profile).gdiMinIntervalMs;
    return std::max(minMs, 1000 / clampedFps);
}

inline uint32_t vbvBufferBytes(int bitrateBps, PerfProfile profile) noexcept {
    const int safeBitrate = std::max(300000, bitrateBps);
    const uint32_t div = std::max<uint32_t>(1u, tuningForProfile(profile).vbvBufferDivisor);
    return std::max<uint32_t>(16384u, static_cast<uint32_t>(safeBitrate) / div);
}

// Computes weighted bandwidth allocation across unpaused streams sharing a client budget.
inline int weightedStreamBitrateBps(int sharedCeilingBps, int thisFps, int totalActiveFps, int minPerStreamBps = 1500000) noexcept {
    const int ceiling = std::max(minPerStreamBps, sharedCeilingBps);
    if (totalActiveFps <= 0 || thisFps <= 0 || thisFps >= totalActiveFps) {
        return ceiling;
    }
    const double share = static_cast<double>(ceiling) * (static_cast<double>(thisFps) / static_cast<double>(totalActiveFps));
    return std::max(minPerStreamBps, static_cast<int>(share));
}

} // namespace tv::perf
