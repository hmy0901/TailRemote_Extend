#pragma once

#include "AudioPlayer.h"
#include "HostClient.h"
#include "VideoDecoder.h"
#include "ViewerConfig.h"
#include "../../shared/CursorProtocol.h"
#include "../../shared/WorkspaceLayout.h"
#include <tailrtc_client.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace tv::viewer {

struct StreamDiagnostics {
    bool connected = false;
    std::string hostName;
    std::string networkPath = "Tailscale";
    std::string videoCodec = "H.264";
    std::string decoderImpl = "pending";
    bool decoderHw = false;
    int streamCount = 0;
    int activeStreams = 0;
    double captureFps = 0.0;
    double encodeFps = 0.0;
    double decodeFps = 0.0;
    double renderFps = 0.0;
    double rttMs = 0.0;
    double estE2eMs = 0.0;
    double hostCaptureMs = 0.0;
    double hostEncodeMs = 0.0;
    double clientDecodeMs = 0.0;
    double bitrateMbps = 0.0;
    double hostRamMb = 0.0;
    double hostVramMb = 0.0;
    uint64_t packetsLost = 0;
    uint64_t nacksSent = 0;
    uint64_t plisSent = 0;
    int staleDrops = 0;
};

struct RemoteCursorSnapshot {
    bool valid = false;
    std::string displayId;
    bool visible = false;
    bool insideDisplay = false;
    bool embeddedInVideo = false;
    double u = 0.0;
    double v = 0.0;
    uint16_t hotX = 0;
    uint16_t hotY = 0;
    std::string shape = "default";
    uint64_t updatedAtMs = 0;
};

class MultiStreamManager {
public:
    MultiStreamManager() = default;
    ~MultiStreamManager();

    void setD3DDevice(ID3D11Device* dev) { d3dDevice_ = dev; }
    void setAudioPlayer(AudioPlayer* audio) { audio_ = audio; }

    HostStatus connectHost(const ParsedUrl& parsed, ViewerConfig& cfg, bool& outNeedPasscode, std::string& errOut);
    bool submitPasscode(const std::string& passcode, HostStatus& outStatus, std::string& errOut);
    bool startStreamsForDisplays(const std::vector<tv::layout::DisplayInfo>& displays,
                                 const std::vector<size_t>& activeIndices,
                                 const ViewerConfig& cfg,
                                 std::string& errOut);
    bool syncVisibleDisplays(const std::vector<tv::layout::DisplayInfo>& displays,
                             const std::vector<size_t>& visibleIndices,
                             const ViewerConfig& cfg);
    bool addVirtualDisplay(const ViewerConfig& cfg, tv::layout::DisplayInfo& outInfo, std::string& errOut);
    void applyStreamSettings(int fps, const std::string& profile);
    void sendBinary(const std::string& displayId, const char* channel, const std::vector<uint8_t>& data);
    void sendText(const std::string& displayId, const std::string& text);
    void sendBinaryAll(const char* channel, const std::vector<uint8_t>& data);
    void sendTextAll(const std::string& text);
    void releaseAllInputs();
    void disconnect();

    bool isConnected() const noexcept { return connected_.load(std::memory_order_acquire); }
    const std::vector<tv::layout::DisplayInfo>& displays() const noexcept { return displays_; }
    bool getLatestFrame(const std::string& displayId, DecodedFrame& outFrame);
    RemoteCursorSnapshot cursorSnapshot() const;
    StreamDiagnostics diagnostics(double renderFps) const;

    HostClient& hostClient() noexcept { return host_; }

private:
    struct StreamEntry {
        std::string displayId;
        std::string sessionId;
        tailrtc_client_t* rtc = nullptr;
        std::unique_ptr<VideoDecoder> decoder;
        bool paused = false;
        bool isAudioOwner = false;
        RemoteSessionStats remoteStats{};
        double pingRttMs = 0.0;
        MultiStreamManager* owner = nullptr;
    };

    static void onVideoCb(void* ud, tailrtc_video_codec_t codec, const uint8_t* data, size_t len,
                          uint32_t ts, int isKf, uint64_t arrivalUs);
    static void onAudioCb(void* ud, const uint8_t* opus, size_t len, uint32_t ts48k);
    static void onDcMsgCb(void* ud, const char* label, const uint8_t* data, size_t len, int isBin);

    void startTelemetryThread();
    void stopTelemetryThread();

    HostClient host_;
    ID3D11Device* d3dDevice_ = nullptr;
    AudioPlayer* audio_ = nullptr;
    std::string clientId_;
    std::string hostName_;
    std::vector<tv::layout::DisplayInfo> displays_;
    std::atomic_bool connected_{false};
    std::atomic_bool stopTelemetry_{false};
    std::thread telemetryThread_;

    mutable std::mutex mutex_;
    std::unordered_map<std::string, std::unique_ptr<StreamEntry>> streams_;
    RemoteCursorSnapshot cursor_{};
    int currentFps_ = 60;
    std::string currentProfile_ = "low-latency";
};

} // namespace tv::viewer
