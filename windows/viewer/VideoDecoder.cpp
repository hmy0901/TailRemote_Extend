#include "VideoDecoder.h"
#include <codecapi.h>
#include <mferror.h>
#include <wmcodecdsp.h>
#include <algorithm>
#include <cstring>

namespace tv::viewer {
namespace {

uint64_t nowUs() noexcept {
    LARGE_INTEGER f{}, c{};
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    if (f.QuadPart <= 0) return 0;
    return static_cast<uint64_t>(
        (static_cast<long double>(c.QuadPart) * 1000000.0L) / static_cast<long double>(f.QuadPart));
}

void setLowLatencyCodecApi(IMFTransform* mft) {
    if (!mft) return;
    Microsoft::WRL::ComPtr<ICodecAPI> api;
    if (SUCCEEDED(mft->QueryInterface(IID_PPV_ARGS(&api))) && api) {
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_BOOL;
        v.boolVal = VARIANT_TRUE;
        api->SetValue(&CODECAPI_AVLowLatencyMode, &v);
    }
}

} // namespace

VideoDecoder::~VideoDecoder() {
    shutdown();
}

bool VideoDecoder::init(ID3D11Device* d3dDevice, bool isHevc) {
    shutdown();
    d3dDevice_ = d3dDevice;
    isHevc_ = isHevc;
    waitedForKeyframe_ = true;

    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) return false;
    mfStarted_ = true;

    if (d3dDevice_) {
        if (SUCCEEDED(MFCreateDXGIDeviceManager(&resetToken_, &dxgiMgr_)) && dxgiMgr_) {
            dxgiMgr_->ResetDevice(d3dDevice_.Get(), resetToken_);
        }
    }

    if (!createMft(true)) {
        if (!createMft(false)) {
            shutdown();
            return false;
        }
    }
    return true;
}

void VideoDecoder::shutdown() {
    {
        std::lock_guard lock(mutex_);
        latest_ = {};
    }
    mft_.Reset();
    swUploadTex_.Reset();
    dxgiMgr_.Reset();
    d3dDevice_.Reset();
    if (mfStarted_) {
        MFShutdown();
        mfStarted_ = false;
    }
    swUploadW_ = swUploadH_ = outWidth_ = outHeight_ = 0;
}

bool VideoDecoder::createMft(bool tryHardware) {
    mft_.Reset();
    const GUID subtype = isHevc_ ? MFVideoFormat_HEVC : MFVideoFormat_H264;
    MFT_REGISTER_TYPE_INFO inType{MFMediaType_Video, subtype};
    UINT32 flags = MFT_ENUM_FLAG_SORTANDFILTER;
    if (tryHardware && dxgiMgr_) {
        flags |= MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_ASYNCMFT;
    } else {
        flags |= MFT_ENUM_FLAG_SYNCMFT;
    }

    IMFActivate** activates = nullptr;
    UINT32 count = 0;
    HRESULT hr = MFTEnumEx(MFT_CATEGORY_VIDEO_DECODER, flags, &inType, nullptr, &activates, &count);
    if (FAILED(hr) || count == 0) {
        if (activates) CoTaskMemFree(activates);
        if (!tryHardware && !isHevc_) {
            // Direct CLSID fallback for H.264 decoder
            if (FAILED(CoCreateInstance(CLSID_MSH264DecoderMFT, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&mft_)))) {
                return false;
            }
            isHardware_ = false;
            implName_ = "h264_mf_sw";
        } else {
            return false;
        }
    } else {
        HRESULT actHr = E_FAIL;
        for (UINT32 i = 0; i < count; ++i) {
            if (!mft_) {
                actHr = activates[i]->ActivateObject(IID_PPV_ARGS(&mft_));
                if (SUCCEEDED(actHr) && mft_) {
                    wchar_t nameBuf[128]{};
                    UINT32 nameLen = 0;
                    if (SUCCEEDED(activates[i]->GetString(MFT_FRIENDLY_NAME_Attribute, nameBuf, 128, &nameLen))) {
                        char utf8[256]{};
                        WideCharToMultiByte(CP_UTF8, 0, nameBuf, -1, utf8, 256, nullptr, nullptr);
                        implName_ = utf8;
                    } else {
                        implName_ = isHevc_ ? (tryHardware ? "hevc_mf_hw" : "hevc_mf_sw")
                                            : (tryHardware ? "h264_mf_hw" : "h264_mf_sw");
                    }
                    isHardware_ = tryHardware;
                }
            }
            activates[i]->Release();
        }
        CoTaskMemFree(activates);
        if (!mft_) return false;
    }

    if (tryHardware && dxgiMgr_) {
        Microsoft::WRL::ComPtr<IMFAttributes> attrs;
        if (SUCCEEDED(mft_->GetAttributes(&attrs)) && attrs) {
            attrs->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE);
            attrs->SetUINT32(MF_LOW_LATENCY, TRUE);
        }
        if (FAILED(mft_->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER,
                                        reinterpret_cast<ULONG_PTR>(dxgiMgr_.Get())))) {
            mft_.Reset();
            return false;
        }
    } else {
        Microsoft::WRL::ComPtr<IMFAttributes> attrs;
        if (SUCCEEDED(mft_->GetAttributes(&attrs)) && attrs) {
            attrs->SetUINT32(MF_LOW_LATENCY, TRUE);
        }
    }

    setLowLatencyCodecApi(mft_.Get());

    Microsoft::WRL::ComPtr<IMFMediaType> inMt;
    if (FAILED(MFCreateMediaType(&inMt))) { mft_.Reset(); return false; }
    inMt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    inMt->SetGUID(MF_MT_SUBTYPE, subtype);
    inMt->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    if (FAILED(mft_->SetInputType(0, inMt.Get(), 0))) {
        mft_.Reset();
        return false;
    }
    if (!configureOutputType()) {
        mft_.Reset();
        return false;
    }
    mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    return true;
}

bool VideoDecoder::configureOutputType() {
    for (DWORD i = 0; ; ++i) {
        Microsoft::WRL::ComPtr<IMFMediaType> outMt;
        const HRESULT hr = mft_->GetOutputAvailableType(0, i, &outMt);
        if (FAILED(hr)) break;
        GUID sub{};
        if (SUCCEEDED(outMt->GetGUID(MF_MT_SUBTYPE, &sub)) && sub == MFVideoFormat_NV12) {
            if (SUCCEEDED(mft_->SetOutputType(0, outMt.Get(), 0))) {
                UINT32 w = 0, h = 0;
                if (SUCCEEDED(MFGetAttributeSize(outMt.Get(), MF_MT_FRAME_SIZE, &w, &h)) && w > 0 && h > 0) {
                    outWidth_ = static_cast<int>(w);
                    outHeight_ = static_cast<int>(h);
                }
                return true;
            }
        }
    }
    return false;
}

bool VideoDecoder::decodeAccessUnit(const uint8_t* data, size_t len, uint32_t rtpTs90k,
                                    bool isKeyframe, uint64_t /*arrivalUs*/) {
    if (!mft_ || !data || len == 0) return false;
    if (waitedForKeyframe_) {
        if (!isKeyframe) return false;
        waitedForKeyframe_ = false;
    }

    const uint64_t tStart = nowUs();
    Microsoft::WRL::ComPtr<IMFMediaBuffer> buf;
    if (FAILED(MFCreateMemoryBuffer(static_cast<DWORD>(len), &buf))) return false;
    BYTE* dst = nullptr;
    if (FAILED(buf->Lock(&dst, nullptr, nullptr))) return false;
    std::memcpy(dst, data, len);
    buf->Unlock();
    buf->SetCurrentLength(static_cast<DWORD>(len));

    Microsoft::WRL::ComPtr<IMFSample> sample;
    if (FAILED(MFCreateSample(&sample))) return false;
    sample->AddBuffer(buf.Get());
    sample->SetSampleTime(static_cast<LONGLONG>((static_cast<uint64_t>(rtpTs90k) * 10000ULL) / 90ULL));
    if (isKeyframe) {
        sample->SetUINT32(MFSampleExtension_CleanPoint, TRUE);
    }

    HRESULT hr = mft_->ProcessInput(0, sample.Get(), 0);
    if (hr == MF_E_NOTACCEPTING) {
        drainOutputs(rtpTs90k, tStart);
        hr = mft_->ProcessInput(0, sample.Get(), 0);
    }
    if (FAILED(hr)) {
        std::lock_guard lock(mutex_);
        ++decodeErrors_;
        return false;
    }
    return drainOutputs(rtpTs90k, tStart);
}

bool VideoDecoder::drainOutputs(uint32_t rtpTs90k, uint64_t decodeMsStartUs) {
    bool gotAny = false;
    for (int iter = 0; iter < 8; ++iter) {
        MFT_OUTPUT_STREAM_INFO info{};
        if (FAILED(mft_->GetOutputStreamInfo(0, &info))) break;

        MFT_OUTPUT_DATA_BUFFER odb{};
        Microsoft::WRL::ComPtr<IMFSample> outSample;
        if (!(info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES))) {
            if (FAILED(MFCreateSample(&outSample))) break;
            Microsoft::WRL::ComPtr<IMFMediaBuffer> outBuf;
            if (FAILED(MFCreateMemoryBuffer(std::max<DWORD>(info.cbSize, 1920u * 1080u * 2u), &outBuf))) break;
            outSample->AddBuffer(outBuf.Get());
            odb.pSample = outSample.Get();
        }

        DWORD status = 0;
        const HRESULT hr = mft_->ProcessOutput(0, 1, &odb, &status);
        if (odb.pEvents) odb.pEvents->Release();

        if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
            configureOutputType();
            continue;
        }
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT || FAILED(hr)) {
            break;
        }

        IMFSample* s = odb.pSample ? odb.pSample : outSample.Get();
        if (s) {
            Microsoft::WRL::ComPtr<IMFMediaBuffer> buf;
            if (SUCCEEDED(s->GetBufferByIndex(0, &buf)) && buf) {
                Microsoft::WRL::ComPtr<IMFDXGIBuffer> dxgiBuf;
                if (SUCCEEDED(buf.As(&dxgiBuf)) && dxgiBuf) {
                    Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
                    UINT subIdx = 0;
                    if (SUCCEEDED(dxgiBuf->GetResource(IID_PPV_ARGS(&tex))) &&
                        SUCCEEDED(dxgiBuf->GetSubresourceIndex(&subIdx)) && tex) {
                        D3D11_TEXTURE2D_DESC desc{};
                        tex->GetDesc(&desc);
                        outWidth_ = static_cast<int>(desc.Width);
                        outHeight_ = static_cast<int>(desc.Height);
                        const uint64_t tEnd = nowUs();
                        const double dms = (tEnd >= decodeMsStartUs)
                            ? (static_cast<double>(tEnd - decodeMsStartUs) / 1000.0) : 0.0;
                        std::lock_guard lock(mutex_);
                        latest_.nv12Texture = tex;
                        latest_.subresourceIndex = subIdx;
                        latest_.width = outWidth_;
                        latest_.height = outHeight_;
                        latest_.rtpTs90k = rtpTs90k;
                        latest_.decodedAtUs = tEnd;
                        latest_.isHardware = true;
                        latest_.seq = ++frameSeq_;
                        avgDecodeMs_ = (avgDecodeMs_ <= 0.0) ? dms : (avgDecodeMs_ * 0.8 + dms * 0.2);
                        ++fpsWindowCount_;
                        if (fpsWindowStartUs_ == 0) fpsWindowStartUs_ = tEnd;
                        else if (tEnd - fpsWindowStartUs_ >= 500000ULL) {
                            decodedFps_ = static_cast<double>(fpsWindowCount_) * 1000000.0 /
                                          static_cast<double>(tEnd - fpsWindowStartUs_);
                            fpsWindowStartUs_ = tEnd;
                            fpsWindowCount_ = 0;
                        }
                        gotAny = true;
                    }
                } else if (outWidth_ > 0 && outHeight_ > 0) {
                    if (uploadNv12ToGpu(buf.Get(), outWidth_, outHeight_, rtpTs90k)) {
                        const uint64_t tEnd = nowUs();
                        const double dms = (tEnd >= decodeMsStartUs)
                            ? (static_cast<double>(tEnd - decodeMsStartUs) / 1000.0) : 0.0;
                        std::lock_guard lock(mutex_);
                        avgDecodeMs_ = (avgDecodeMs_ <= 0.0) ? dms : (avgDecodeMs_ * 0.8 + dms * 0.2);
                        ++fpsWindowCount_;
                        if (fpsWindowStartUs_ == 0) fpsWindowStartUs_ = tEnd;
                        else if (tEnd - fpsWindowStartUs_ >= 500000ULL) {
                            decodedFps_ = static_cast<double>(fpsWindowCount_) * 1000000.0 /
                                          static_cast<double>(tEnd - fpsWindowStartUs_);
                            fpsWindowStartUs_ = tEnd;
                            fpsWindowCount_ = 0;
                        }
                        gotAny = true;
                    }
                }
            }
            if (odb.pSample && odb.pSample != outSample.Get()) {
                odb.pSample->Release();
            }
        }
    }
    return gotAny;
}

bool VideoDecoder::uploadNv12ToGpu(IMFMediaBuffer* buf, int width, int height, uint32_t rtpTs90k) {
    if (!d3dDevice_ || !buf || width <= 0 || height <= 0) return false;
    if (!swUploadTex_ || swUploadW_ != width || swUploadH_ != height) {
        swUploadTex_.Reset();
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = static_cast<UINT>(width);
        desc.Height = static_cast<UINT>(height);
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_NV12;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(d3dDevice_->CreateTexture2D(&desc, nullptr, &swUploadTex_))) return false;
        swUploadW_ = width;
        swUploadH_ = height;
    }

    BYTE* src = nullptr;
    DWORD curLen = 0;
    if (FAILED(buf->Lock(&src, nullptr, &curLen))) return false;

    Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx;
    d3dDevice_->GetImmediateContext(&ctx);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    bool ok = false;
    if (ctx && SUCCEEDED(ctx->Map(swUploadTex_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        const size_t yStride = static_cast<size_t>(width);
        const size_t need = yStride * static_cast<size_t>(height) * 3 / 2;
        if (curLen >= need) {
            uint8_t* dst = static_cast<uint8_t*>(mapped.pData);
            for (int y = 0; y < height; ++y) {
                std::memcpy(dst + static_cast<size_t>(y) * mapped.RowPitch,
                            src + static_cast<size_t>(y) * yStride, yStride);
            }
            uint8_t* uvDst = dst + static_cast<size_t>(height) * mapped.RowPitch;
            const uint8_t* uvSrc = src + static_cast<size_t>(height) * yStride;
            for (int y = 0; y < height / 2; ++y) {
                std::memcpy(uvDst + static_cast<size_t>(y) * mapped.RowPitch,
                            uvSrc + static_cast<size_t>(y) * yStride, yStride);
            }
            ok = true;
        }
        ctx->Unmap(swUploadTex_.Get(), 0);
    }
    buf->Unlock();
    if (!ok) return false;

    std::lock_guard lock(mutex_);
    latest_.nv12Texture = swUploadTex_;
    latest_.subresourceIndex = 0;
    latest_.width = width;
    latest_.height = height;
    latest_.rtpTs90k = rtpTs90k;
    latest_.decodedAtUs = nowUs();
    latest_.isHardware = false;
    latest_.seq = ++frameSeq_;
    return true;
}

bool VideoDecoder::latestFrame(DecodedFrame& out) {
    std::lock_guard lock(mutex_);
    if (!latest_.nv12Texture) return false;
    out = latest_;
    return true;
}

DecoderStats VideoDecoder::stats() const {
    std::lock_guard lock(mutex_);
    DecoderStats s{};
    s.implName = implName_;
    s.isHardware = isHardware_;
    s.width = outWidth_;
    s.height = outHeight_;
    s.avgDecodeMs = avgDecodeMs_;
    s.decodedFps = decodedFps_;
    s.framesDecoded = frameSeq_;
    s.decodeErrors = decodeErrors_;
    return s;
}

} // namespace tv::viewer
