#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace tv::cursor {

constexpr uint8_t kBinCursorState = 0x17u;
constexpr size_t kCursorStatePacketSize = 12u;

constexpr uint8_t kBinLatencyPing = 0x18u;
constexpr size_t kLatencyPingRequestSize = 9u;
constexpr size_t kLatencyPingResponseSize = 17u;

constexpr uint8_t kCursorFlagVisible = 0x01u;
constexpr uint8_t kCursorFlagInsideDisplay = 0x02u;
constexpr uint8_t kCursorFlagEmbeddedInVideo = 0x04u;
constexpr uint8_t kCursorFlagHasHotspot = 0x08u;

struct CursorState {
    bool visible = false;
    bool insideDisplay = false;
    bool embeddedInVideo = false;
    bool hasHotspot = false;
    uint16_t xU16 = 0;
    uint16_t yU16 = 0;
    uint16_t hotX = 0;
    uint16_t hotY = 0;
    uint16_t seq = 0;

    bool samePayload(const CursorState& other) const noexcept {
        return visible == other.visible &&
               insideDisplay == other.insideDisplay &&
               embeddedInVideo == other.embeddedInVideo &&
               hasHotspot == other.hasHotspot &&
               xU16 == other.xU16 &&
               yU16 == other.yU16 &&
               hotX == other.hotX &&
               hotY == other.hotY;
    }
};

inline uint16_t normalizeToU16(double norm) noexcept {
    if (!std::isfinite(norm)) return 0;
    const double clamped = std::clamp(norm, 0.0, 1.0);
    return static_cast<uint16_t>(std::lround(clamped * 65535.0));
}

// Computes display-local normalized cursor state for Windows virtual desktop coordinates.
// Correctly handles negative coordinates (e.g., left/above primary monitor) and mixed DPI bounds.
inline CursorState computeCursorStateForBounds(int ptX, int ptY,
                                               bool showing, bool embeddedInVideo,
                                               int left, int top, int right, int bottom,
                                               int hotX = 0, int hotY = 0,
                                               bool hasHotspot = false,
                                               uint16_t seq = 0) noexcept {
    CursorState st{};
    st.visible = showing;
    st.embeddedInVideo = embeddedInVideo;
    st.hasHotspot = hasHotspot;
    st.hotX = static_cast<uint16_t>(std::clamp(hotX, 0, 65535));
    st.hotY = static_cast<uint16_t>(std::clamp(hotY, 0, 65535));
    st.seq = seq;

    const int width = right - left;
    const int height = bottom - top;
    if (width <= 0 || height <= 0) {
        st.insideDisplay = false;
        return st;
    }

    const bool inside = (ptX >= left && ptX < right && ptY >= top && ptY < bottom);
    st.insideDisplay = inside;

    const double spanX = static_cast<double>(std::max(1, width - 1));
    const double spanY = static_cast<double>(std::max(1, height - 1));
    const double normX = static_cast<double>(ptX - left) / spanX;
    const double normY = static_cast<double>(ptY - top) / spanY;
    st.xU16 = normalizeToU16(normX);
    st.yU16 = normalizeToU16(normY);
    return st;
}

inline void writeLe16(uint8_t* dst, uint16_t val) noexcept {
    dst[0] = static_cast<uint8_t>(val & 0xFFu);
    dst[1] = static_cast<uint8_t>((val >> 8) & 0xFFu);
}

inline uint16_t readLe16(const uint8_t* src) noexcept {
    return static_cast<uint16_t>(static_cast<uint16_t>(src[0]) |
                                 (static_cast<uint16_t>(src[1]) << 8));
}

inline size_t encodeCursorState(const CursorState& st, uint8_t out[kCursorStatePacketSize]) noexcept {
    uint8_t flags = 0;
    if (st.visible) flags |= kCursorFlagVisible;
    if (st.insideDisplay) flags |= kCursorFlagInsideDisplay;
    if (st.embeddedInVideo) flags |= kCursorFlagEmbeddedInVideo;
    if (st.hasHotspot) flags |= kCursorFlagHasHotspot;

    out[0] = kBinCursorState;
    out[1] = flags;
    writeLe16(out + 2, st.xU16);
    writeLe16(out + 4, st.yU16);
    writeLe16(out + 6, st.hotX);
    writeLe16(out + 8, st.hotY);
    writeLe16(out + 10, st.seq);
    return kCursorStatePacketSize;
}

inline bool decodeCursorState(const uint8_t* data, size_t len, CursorState& out) noexcept {
    if (!data || len < kCursorStatePacketSize || data[0] != kBinCursorState) return false;
    const uint8_t flags = data[1];
    out.visible = (flags & kCursorFlagVisible) != 0;
    out.insideDisplay = (flags & kCursorFlagInsideDisplay) != 0;
    out.embeddedInVideo = (flags & kCursorFlagEmbeddedInVideo) != 0;
    out.hasHotspot = (flags & kCursorFlagHasHotspot) != 0;
    out.xU16 = readLe16(data + 2);
    out.yU16 = readLe16(data + 4);
    out.hotX = readLe16(data + 6);
    out.hotY = readLe16(data + 8);
    out.seq = readLe16(data + 10);
    return true;
}

struct CursorPublishTracker {
    bool initialized = false;
    CursorState last{};
    uint64_t lastSentAtMs = 0;
    uint16_t nextSeq = 1;

    // Returns true if the packet should be transmitted now (state changed, forced, or idle heartbeat).
    bool shouldPublish(const CursorState& candidate, uint64_t nowMs, bool force = false,
                       uint64_t heartbeatMs = 2000ULL) noexcept {
        if (force || !initialized || !last.samePayload(candidate)) {
            return true;
        }
        if (candidate.insideDisplay && candidate.visible && heartbeatMs > 0 &&
            nowMs >= lastSentAtMs && (nowMs - lastSentAtMs) >= heartbeatMs) {
            return true;
        }
        return false;
    }

    CursorState commit(const CursorState& candidate, uint64_t nowMs) noexcept {
        CursorState stamped = candidate;
        stamped.seq = nextSeq++;
        if (nextSeq == 0) nextSeq = 1;
        last = stamped;
        lastSentAtMs = nowMs;
        initialized = true;
        return stamped;
    }

    void reset() noexcept {
        initialized = false;
        last = CursorState{};
        lastSentAtMs = 0;
    }
};

inline void writeLe64(uint8_t* dst, uint64_t val) noexcept {
    for (int i = 0; i < 8; ++i) {
        dst[i] = static_cast<uint8_t>((val >> (i * 8)) & 0xFFu);
    }
}

inline uint64_t readLe64(const uint8_t* src) noexcept {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v |= static_cast<uint64_t>(src[i]) << (i * 8);
    }
    return v;
}

inline size_t encodeLatencyPing(uint64_t clientTsUs, uint8_t out[kLatencyPingRequestSize]) noexcept {
    out[0] = kBinLatencyPing;
    writeLe64(out + 1, clientTsUs);
    return kLatencyPingRequestSize;
}

inline size_t encodeLatencyPong(uint64_t clientTsUs, uint64_t hostTsUs, uint8_t out[kLatencyPingResponseSize]) noexcept {
    out[0] = kBinLatencyPing;
    writeLe64(out + 1, clientTsUs);
    writeLe64(out + 9, hostTsUs);
    return kLatencyPingResponseSize;
}

inline bool decodeLatencyPong(const uint8_t* data, size_t len, uint64_t& clientTsUs, uint64_t& hostTsUs) noexcept {
    if (!data || len < kLatencyPingResponseSize || data[0] != kBinLatencyPing) return false;
    clientTsUs = readLe64(data + 1);
    hostTsUs = readLe64(data + 9);
    return true;
}

} // namespace tv::cursor
