#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

namespace tv::viewer {

class AudioPlayer {
public:
    AudioPlayer() = default;
    ~AudioPlayer();

    bool init();
    void shutdown();
    void setMuted(bool muted) noexcept { muted_.store(muted, std::memory_order_relaxed); }
    bool isMuted() const noexcept { return muted_.load(std::memory_order_relaxed); }
    bool isAvailable() const noexcept { return available_; }

    // Accepts 48kHz stereo Opus packet from tailrtc_client audio callback.
    void pushOpusPacket(const uint8_t* data, size_t len, uint32_t rtpTs48k);

private:
    bool available_ = false;
    std::atomic_bool muted_{false};
    struct Impl;
    Impl* impl_ = nullptr;
};

} // namespace tv::viewer
