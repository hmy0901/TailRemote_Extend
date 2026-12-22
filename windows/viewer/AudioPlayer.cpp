#include "AudioPlayer.h"
#include <windows.h>
#include <audioclient.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <cstring>

namespace tv::viewer {

struct AudioPlayer::Impl {
    Microsoft::WRL::ComPtr<IMFTransform> opusMft;
    Microsoft::WRL::ComPtr<IMMDevice> device;
    Microsoft::WRL::ComPtr<IAudioClient> client;
    Microsoft::WRL::ComPtr<IAudioRenderClient> render;
    UINT32 bufferFrames = 0;
    bool mfStarted = false;
    bool started = false;
    std::mutex mutex;
};

AudioPlayer::~AudioPlayer() {
    shutdown();
}

bool AudioPlayer::init() {
    shutdown();
    impl_ = new Impl();
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
        shutdown();
        return false;
    }
    impl_->mfStarted = true;

    MFT_REGISTER_TYPE_INFO inType{MFMediaType_Audio, MFAudioFormat_Opus};
    MFT_REGISTER_TYPE_INFO outType{MFMediaType_Audio, MFAudioFormat_Float};
    IMFActivate** acts = nullptr;
    UINT32 count = 0;
    if (FAILED(MFTEnumEx(MFT_CATEGORY_AUDIO_DECODER, MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER,
                         &inType, &outType, &acts, &count)) || count == 0) {
        if (acts) CoTaskMemFree(acts);
        shutdown();
        return false;
    }
    HRESULT actHr = E_FAIL;
    for (UINT32 i = 0; i < count; ++i) {
        if (!impl_->opusMft) actHr = acts[i]->ActivateObject(IID_PPV_ARGS(&impl_->opusMft));
        acts[i]->Release();
    }
    CoTaskMemFree(acts);
    if (FAILED(actHr) || !impl_->opusMft) {
        shutdown();
        return false;
    }

    Microsoft::WRL::ComPtr<IMFMediaType> inMt;
    MFCreateMediaType(&inMt);
    inMt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    inMt->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Opus);
    inMt->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
    inMt->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
    if (FAILED(impl_->opusMft->SetInputType(0, inMt.Get(), 0))) {
        shutdown();
        return false;
    }

    Microsoft::WRL::ComPtr<IMFMediaType> outMt;
    MFCreateMediaType(&outMt);
    outMt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    outMt->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
    outMt->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
    outMt->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
    outMt->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 32);
    outMt->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 8);
    outMt->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 48000 * 8);
    if (FAILED(impl_->opusMft->SetOutputType(0, outMt.Get(), 0))) {
        shutdown();
        return false;
    }

    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> en;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))) ||
        FAILED(en->GetDefaultAudioEndpoint(eRender, eConsole, &impl_->device)) ||
        FAILED(impl_->device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                       reinterpret_cast<void**>(impl_->client.GetAddressOf())))) {
        shutdown();
        return false;
    }

    WAVEFORMATEX wfx{};
    wfx.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    wfx.nChannels = 2;
    wfx.nSamplesPerSec = 48000;
    wfx.wBitsPerSample = 32;
    wfx.nBlockAlign = 8;
    wfx.nAvgBytesPerSec = 48000 * 8;
    if (FAILED(impl_->client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                         AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                         400000, 0, &wfx, nullptr)) ||
        FAILED(impl_->client->GetBufferSize(&impl_->bufferFrames)) ||
        FAILED(impl_->client->GetService(IID_PPV_ARGS(&impl_->render))) ||
        FAILED(impl_->client->Start())) {
        shutdown();
        return false;
    }
    impl_->started = true;
    available_ = true;
    return true;
}

void AudioPlayer::shutdown() {
    available_ = false;
    if (!impl_) return;
    if (impl_->started && impl_->client) impl_->client->Stop();
    impl_->render.Reset();
    impl_->client.Reset();
    impl_->device.Reset();
    impl_->opusMft.Reset();
    if (impl_->mfStarted) MFShutdown();
    delete impl_;
    impl_ = nullptr;
}

void AudioPlayer::pushOpusPacket(const uint8_t* data, size_t len, uint32_t /*rtpTs48k*/) {
    if (!available_ || !impl_ || muted_.load(std::memory_order_relaxed) || !data || len == 0) return;
    std::lock_guard lock(impl_->mutex);
    if (!impl_->opusMft || !impl_->render) return;

    Microsoft::WRL::ComPtr<IMFMediaBuffer> inBuf;
    if (FAILED(MFCreateMemoryBuffer(static_cast<DWORD>(len), &inBuf))) return;
    BYTE* dst = nullptr;
    if (FAILED(inBuf->Lock(&dst, nullptr, nullptr))) return;
    std::memcpy(dst, data, len);
    inBuf->Unlock();
    inBuf->SetCurrentLength(static_cast<DWORD>(len));

    Microsoft::WRL::ComPtr<IMFSample> inSample;
    if (FAILED(MFCreateSample(&inSample))) return;
    inSample->AddBuffer(inBuf.Get());
    if (FAILED(impl_->opusMft->ProcessInput(0, inSample.Get(), 0))) return;

    MFT_OUTPUT_DATA_BUFFER odb{};
    Microsoft::WRL::ComPtr<IMFSample> outSample;
    Microsoft::WRL::ComPtr<IMFMediaBuffer> outBuf;
    if (FAILED(MFCreateSample(&outSample)) || FAILED(MFCreateMemoryBuffer(960 * 8 * 4, &outBuf))) return;
    outSample->AddBuffer(outBuf.Get());
    odb.pSample = outSample.Get();
    DWORD status = 0;
    if (FAILED(impl_->opusMft->ProcessOutput(0, 1, &odb, &status))) return;
    if (odb.pEvents) odb.pEvents->Release();

    BYTE* pcm = nullptr;
    DWORD pcmLen = 0;
    if (SUCCEEDED(outBuf->Lock(&pcm, nullptr, &pcmLen)) && pcmLen >= 8) {
        UINT32 padding = 0;
        if (SUCCEEDED(impl_->client->GetCurrentPadding(&padding))) {
            const UINT32 avail = (padding < impl_->bufferFrames) ? (impl_->bufferFrames - padding) : 0;
            const UINT32 frames = pcmLen / 8;
            if (frames <= avail && frames > 0) {
                BYTE* renderBuf = nullptr;
                if (SUCCEEDED(impl_->render->GetBuffer(frames, &renderBuf))) {
                    std::memcpy(renderBuf, pcm, frames * 8);
                    impl_->render->ReleaseBuffer(frames, 0);
                }
            }
        }
        outBuf->Unlock();
    }
}

} // namespace tv::viewer
