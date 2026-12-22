#pragma once

#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <wrl/client.h>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace tv::viewer {

struct DecodedFrame {
    Microsoft::WRL::ComPtr<ID3D11Texture2D> nv12Texture;
    UINT subresourceIndex = 0;
    int width = 0;
    int height = 0;
    uint32_t rtpTs90k = 0;
    uint64_t decodedAtUs = 0;
    bool isHardware = false;
    uint64_t seq = 0;
};

struct DecoderStats {
    std::string implName;
    bool isHardware = false;
    int width = 0;
    int height = 0;
    double avgDecodeMs = 0.0;
    double decodedFps = 0.0;
    uint64_t framesDecoded = 0;
    uint64_t decodeErrors = 0;
};

class VideoDecoder {
public:
    VideoDecoder() = default;
    ~VideoDecoder();

    bool init(ID3D11Device* d3dDevice, bool isHevc);
    void shutdown();

    // Decodes a single Annex-B access unit. Safe to call from tailrtc_client I/O thread.
    bool decodeAccessUnit(const uint8_t* data, size_t len, uint32_t rtpTs90k,
                          bool isKeyframe, uint64_t arrivalUs);

    bool latestFrame(DecodedFrame& out);
    DecoderStats stats() const;
    bool isHevc() const noexcept { return isHevc_; }

private:
    bool createMft(bool tryHardware);
    bool configureOutputType();
    bool drainOutputs(uint32_t rtpTs90k, uint64_t decodeMsStartUs);
    bool uploadNv12ToGpu(IMFMediaBuffer* buf, int width, int height, uint32_t rtpTs90k);

    Microsoft::WRL::ComPtr<ID3D11Device> d3dDevice_;
    Microsoft::WRL::ComPtr<IMFDXGIDeviceManager> dxgiMgr_;
    UINT resetToken_ = 0;
    Microsoft::WRL::ComPtr<IMFTransform> mft_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> swUploadTex_;
    int swUploadW_ = 0;
    int swUploadH_ = 0;

    bool mfStarted_ = false;
    bool isHevc_ = false;
    bool isHardware_ = false;
    bool waitedForKeyframe_ = true;
    std::string implName_;
    int outWidth_ = 0;
    int outHeight_ = 0;
    uint64_t frameSeq_ = 0;
    uint64_t fpsWindowStartUs_ = 0;
    int fpsWindowCount_ = 0;
    double decodedFps_ = 0.0;
    double avgDecodeMs_ = 0.0;
    uint64_t decodeErrors_ = 0;

    mutable std::mutex mutex_;
    DecodedFrame latest_{};
};

} // namespace tv::viewer
