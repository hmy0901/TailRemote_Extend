#pragma once
#include "media/CaptureFit.h"
#include "media/Encoder.h"
#include "PerformancePolicy.h"
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace tv {
struct StreamStats {
    std::mutex mutex;
    std::string backend;
    std::string capture;
    std::string colorConvert;
    std::string error;
    std::string errorCode;
    int frames = 0, targetBitrate = 0;
    int captureFrames = 0;
    int framesDroppedStale = 0;
    double captureSeconds = 0;
    double captureFpsActual = 0;
    double encodeFpsActual = 0;
    uint64_t processRamBytes = 0;
    uint64_t gpuVramBytes = 0;
    bool staticThrottled = false;
    std::atomic_int captureFps{60};
    std::atomic<uint8_t> perfProfile{static_cast<uint8_t>(perf::PerfProfile::Balanced)};
    std::atomic_bool showCursor{false};
    std::atomic_bool forceKeyFrame{false};
    std::atomic_bool paused{false};
    int maxBitrate = 0;
    int width = 0, height = 0;
    bool hdr = false;
    double seconds = 0;
};

class VideoPipeline {
public:
    using PacketCallback = std::function<void(const EncodedPacket& packet, uint32_t rtpTs90k)>;

    VideoPipeline(Display display,
                  std::shared_ptr<StreamStats> stats,
                  VideoCodec codec,
                  H264Profile h264Profile,
                  CaptureFitPolicy fitPolicy,
                  int initialBitrate,
                  PacketCallback onPacket,
                  std::function<void(RECT)> onBoundsChanged = {},
                  std::function<void()> onFatalStop = {},
                  std::function<void(bool)> onCursorEmbedded = {},
                  std::function<void(const char*)> onCursorShape = {},
                  bool hdr = false);
    ~VideoPipeline();

    void setTargetBitrate(int bps);
    void setPerfProfile(perf::PerfProfile profile);
    int targetBitrate() const { return targetBitrate_.load(std::memory_order_relaxed); }
    bool switchDisplay(Display nextDisplay);

private:
    std::atomic_int targetBitrate_{4000000};
    std::atomic<uint8_t> perfProfile_{static_cast<uint8_t>(perf::PerfProfile::Balanced)};
    std::mutex switchMutex_;
    std::condition_variable switchCv_;
    std::optional<Display> pendingDisplay_;
    uint64_t switchSeq_ = 0;
    uint64_t completedSeq_ = 0;
    uint64_t cancelledSeq_ = 0;
    bool switchOk_ = false;
    bool workerExited_ = false;
    std::jthread worker_;
};
} // namespace tv
