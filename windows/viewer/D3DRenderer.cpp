#include "D3DRenderer.h"
#include <d3dcompiler.h>
#include <wincodec.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace tv::viewer {
namespace {

constexpr char kHlslSource[] = R"(
struct VSIn {
    float2 pos : POSITION;
    float2 uv  : TEXCOORD0;
};
struct PSIn {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
};
PSIn VSMain(VSIn i) {
    PSIn o;
    o.pos = float4(i.pos, 0.0, 1.0);
    o.uv = i.uv;
    return o;
}
Texture2D<float>  texY  : register(t0);
Texture2D<float2> texUV : register(t1);
SamplerState      samp  : register(s0);

float4 PSMain(PSIn i) : SV_TARGET {
    float y = texY.Sample(samp, i.uv);
    float2 uv = texUV.Sample(samp, i.uv) - float2(0.5, 0.5);
    // BT.709 video-range NV12 -> sRGB
    float yScaled = 1.16438356 * max(0.0, y - (16.0 / 255.0));
    float r = yScaled + 1.79274107 * uv.y;
    float g = yScaled - 0.21324861 * uv.x - 0.53290933 * uv.y;
    float b = yScaled + 2.11240179 * uv.x;
    return float4(saturate(float3(r, g, b)), 1.0);
}
)";

struct Vertex {
    float x, y;
    float u, v;
};

uint64_t qpcUs() noexcept {
    LARGE_INTEGER f{}, c{};
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    if (f.QuadPart <= 0) return 0;
    return static_cast<uint64_t>(
        (static_cast<long double>(c.QuadPart) * 1000000.0L) / static_cast<long double>(f.QuadPart));
}

void rotatedQuadUvs(int rotation, float uvs[4][2]) noexcept {
    // Vertices order: TL, TR, BL, BR
    switch (tv::layout::normalizeRotation(rotation)) {
    case 90:
        uvs[0][0] = 0; uvs[0][1] = 1;
        uvs[1][0] = 0; uvs[1][1] = 0;
        uvs[2][0] = 1; uvs[2][1] = 1;
        uvs[3][0] = 1; uvs[3][1] = 0;
        break;
    case 180:
        uvs[0][0] = 1; uvs[0][1] = 1;
        uvs[1][0] = 0; uvs[1][1] = 1;
        uvs[2][0] = 1; uvs[2][1] = 0;
        uvs[3][0] = 0; uvs[3][1] = 0;
        break;
    case 270:
        uvs[0][0] = 1; uvs[0][1] = 0;
        uvs[1][0] = 1; uvs[1][1] = 1;
        uvs[2][0] = 0; uvs[2][1] = 0;
        uvs[3][0] = 0; uvs[3][1] = 1;
        break;
    default:
        uvs[0][0] = 0; uvs[0][1] = 0;
        uvs[1][0] = 1; uvs[1][1] = 0;
        uvs[2][0] = 0; uvs[2][1] = 1;
        uvs[3][0] = 1; uvs[3][1] = 1;
        break;
    }
}

} // namespace

D3DRenderer::~D3DRenderer() {
    shutdown();
}

bool D3DRenderer::init(HWND hwnd, int width, int height) {
    shutdown();
    offscreen_ = false;
    width_ = std::max(1, width);
    height_ = std::max(1, height);

    const UINT createFlags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    D3D_FEATURE_LEVEL chosen{};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, createFlags,
                                   levels, 2, D3D11_SDK_VERSION, &device_, &chosen, &ctx_);
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                               levels, 2, D3D11_SDK_VERSION, &device_, &chosen, &ctx_);
    }
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                               levels, 2, D3D11_SDK_VERSION, &device_, &chosen, &ctx_);
    }
    if (FAILED(hr) || !device_ || !ctx_) return false;

    Microsoft::WRL::ComPtr<ID3D10Multithread> mt;
    if (SUCCEEDED(device_.As(&mt)) && mt) mt->SetMultithreadProtected(TRUE);

    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDev;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    Microsoft::WRL::ComPtr<IDXGIFactory2> factory;
    if (FAILED(device_.As(&dxgiDev)) || FAILED(dxgiDev->GetAdapter(&adapter)) ||
        FAILED(adapter->GetParent(IID_PPV_ARGS(&factory)))) {
        return false;
    }

    Microsoft::WRL::ComPtr<IDXGIFactory5> factory5;
    if (SUCCEEDED(factory.As(&factory5)) && factory5) {
        BOOL allow = FALSE;
        if (SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allow, sizeof(allow)))) {
            tearingSupported_ = (allow == TRUE);
        }
    }

    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = static_cast<UINT>(width_);
    sd.Height = static_cast<UINT>(height_);
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT |
               (tearingSupported_ ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0u);

    Microsoft::WRL::ComPtr<IDXGISwapChain1> sc1;
    if (FAILED(factory->CreateSwapChainForHwnd(device_.Get(), hwnd, &sd, nullptr, nullptr, &sc1))) {
        sd.Flags = 0;
        tearingSupported_ = false;
        if (FAILED(factory->CreateSwapChainForHwnd(device_.Get(), hwnd, &sd, nullptr, nullptr, &sc1))) {
            return false;
        }
    }
    if (FAILED(sc1.As(&swapChain_))) return false;
    swapChain_->SetMaximumFrameLatency(1);

    D2D1_FACTORY_OPTIONS opts{};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &opts,
                                 reinterpret_cast<void**>(d2dFactory_.GetAddressOf())))) {
        return false;
    }
    if (FAILED(d2dFactory_->CreateDevice(dxgiDev.Get(), &d2dDevice_)) ||
        FAILED(d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &d2dCtx_))) {
        return false;
    }
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf())))) {
        return false;
    }

    return createShadersAndPipeline() && createTargetResources();
}

bool D3DRenderer::initOffscreenWarp(int width, int height) {
    shutdown();
    offscreen_ = true;
    width_ = std::max(1, width);
    height_ = std::max(1, height);

    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0};
    D3D_FEATURE_LEVEL chosen{};
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                 levels, 1, D3D11_SDK_VERSION, &device_, &chosen, &ctx_))) {
        return false;
    }
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDev;
    if (FAILED(device_.As(&dxgiDev))) return false;

    D2D1_FACTORY_OPTIONS opts{};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &opts,
                                 reinterpret_cast<void**>(d2dFactory_.GetAddressOf())))) {
        return false;
    }
    if (FAILED(d2dFactory_->CreateDevice(dxgiDev.Get(), &d2dDevice_)) ||
        FAILED(d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &d2dCtx_))) {
        return false;
    }
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf())))) {
        return false;
    }
    return createShadersAndPipeline() && createTargetResources();
}

void D3DRenderer::releaseTargetResources() {
    if (d2dCtx_) d2dCtx_->SetTarget(nullptr);
    d2dTarget_.Reset();
    rtv_.Reset();
    backBuffer_.Reset();
}

bool D3DRenderer::createTargetResources() {
    releaseTargetResources();
    if (offscreen_) {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = static_cast<UINT>(width_);
        td.Height = static_cast<UINT>(height_);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device_->CreateTexture2D(&td, nullptr, &backBuffer_))) return false;
    } else {
        if (!swapChain_ || FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&backBuffer_)))) return false;
    }
    if (FAILED(device_->CreateRenderTargetView(backBuffer_.Get(), nullptr, &rtv_))) return false;

    Microsoft::WRL::ComPtr<IDXGISurface> surf;
    if (FAILED(backBuffer_.As(&surf))) return false;
    const D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    return SUCCEEDED(d2dCtx_->CreateBitmapFromDxgiSurface(surf.Get(), &bp, &d2dTarget_));
}

bool D3DRenderer::createShadersAndPipeline() {
    Microsoft::WRL::ComPtr<ID3DBlob> vsBlob, psBlob, errBlob;
    if (FAILED(D3DCompile(kHlslSource, sizeof(kHlslSource) - 1, nullptr, nullptr, nullptr,
                          "VSMain", "vs_5_0", 0, 0, &vsBlob, &errBlob))) {
        return false;
    }
    if (FAILED(D3DCompile(kHlslSource, sizeof(kHlslSource) - 1, nullptr, nullptr, nullptr,
                          "PSMain", "ps_5_0", 0, 0, &psBlob, &errBlob))) {
        return false;
    }
    if (FAILED(device_->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &vs_)) ||
        FAILED(device_->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, &ps_))) {
        return false;
    }
    D3D11_INPUT_ELEMENT_DESC layout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    if (FAILED(device_->CreateInputLayout(layout, 2, vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), &inputLayout_))) {
        return false;
    }
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = sizeof(Vertex) * 4;
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(device_->CreateBuffer(&bd, nullptr, &vb_))) return false;

    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    if (FAILED(device_->CreateSamplerState(&sd, &sampler_))) return false;

    return true;
}

void D3DRenderer::resize(int width, int height) {
    if (width <= 0 || height <= 0) return;
    if (width == width_ && height == height_) return;
    width_ = width;
    height_ = height;
    releaseTargetResources();
    if (swapChain_ && !offscreen_) {
        const UINT flags = tearingSupported_ ? (DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT | DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) : 0u;
        swapChain_->ResizeBuffers(0, static_cast<UINT>(width_), static_cast<UINT>(height_), DXGI_FORMAT_UNKNOWN, flags);
    }
    createTargetResources();
}

void D3DRenderer::shutdown() {
    copySlots_.clear();
    releaseTargetResources();
    dwrite_.Reset();
    d2dCtx_.Reset();
    d2dDevice_.Reset();
    d2dFactory_.Reset();
    blend_.Reset();
    sampler_.Reset();
    vb_.Reset();
    inputLayout_.Reset();
    ps_.Reset();
    vs_.Reset();
    swapChain_.Reset();
    ctx_.Reset();
    device_.Reset();
}

void D3DRenderer::ensureCopyTexture(const std::string& id, int w, int h) {
    auto& slot = copySlots_[id];
    if (slot.tex && slot.w == w && slot.h == h) return;
    slot = {};
    D3D11_TEXTURE2D_DESC td{};
    td.Width = static_cast<UINT>(w);
    td.Height = static_cast<UINT>(h);
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_NV12;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(device_->CreateTexture2D(&td, nullptr, &slot.tex))) return;

    D3D11_SHADER_RESOURCE_VIEW_DESC yDesc{};
    yDesc.Format = DXGI_FORMAT_R8_UNORM;
    yDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    yDesc.Texture2D.MipLevels = 1;
    device_->CreateShaderResourceView(slot.tex.Get(), &yDesc, &slot.srvY);

    D3D11_SHADER_RESOURCE_VIEW_DESC uvDesc{};
    uvDesc.Format = DXGI_FORMAT_R8G8_UNORM;
    uvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    uvDesc.Texture2D.MipLevels = 1;
    device_->CreateShaderResourceView(slot.tex.Get(), &uvDesc, &slot.srvUv);
    slot.w = w;
    slot.h = h;
}

bool D3DRenderer::beginFrame() {
    if (!ctx_ || !rtv_ || !d2dCtx_ || !d2dTarget_) return false;
    const float clear[4] = {0.039f, 0.043f, 0.055f, 1.0f}; // #0a0b0e
    ctx_->ClearRenderTargetView(rtv_.Get(), clear);
    ctx_->OMSetRenderTargets(1, rtv_.GetAddressOf(), nullptr);
    D3D11_VIEWPORT vp{0, 0, static_cast<float>(width_), static_cast<float>(height_), 0, 1};
    ctx_->RSSetViewports(1, &vp);
    return true;
}

void D3DRenderer::drawVideoTiles(const std::vector<TileDrawItem>& tiles) {
    if (!ctx_ || !vs_ || !ps_ || tiles.empty()) return;

    ctx_->IASetInputLayout(inputLayout_.Get());
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ctx_->VSSetShader(vs_.Get(), nullptr, 0);
    ctx_->PSSetShader(ps_.Get(), nullptr, 0);
    ctx_->PSSetSamplers(0, 1, sampler_.GetAddressOf());

    const float fw = static_cast<float>(std::max(1, width_));
    const float fh = static_cast<float>(std::max(1, height_));

    for (const auto& t : tiles) {
        if (!t.frame.nv12Texture || t.frame.width <= 0 || t.frame.height <= 0) continue;
        ensureCopyTexture(t.displayId, t.frame.width, t.frame.height);
        auto it = copySlots_.find(t.displayId);
        if (it == copySlots_.end() || !it->second.tex || !it->second.srvY || !it->second.srvUv) continue;

        ctx_->CopySubresourceRegion(it->second.tex.Get(), 0, 0, 0, 0,
                                    t.frame.nv12Texture.Get(), t.frame.subresourceIndex, nullptr);

        const float x0 = (t.destRect.x / fw) * 2.0f - 1.0f;
        const float x1 = (t.destRect.right() / fw) * 2.0f - 1.0f;
        const float y0 = 1.0f - (t.destRect.y / fh) * 2.0f;
        const float y1 = 1.0f - (t.destRect.bottom() / fh) * 2.0f;
        float uvs[4][2]{};
        rotatedQuadUvs(t.rotation, uvs);
        Vertex verts[4] = {
            {x0, y0, uvs[0][0], uvs[0][1]},
            {x1, y0, uvs[1][0], uvs[1][1]},
            {x0, y1, uvs[2][0], uvs[2][1]},
            {x1, y1, uvs[3][0], uvs[3][1]},
        };
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(ctx_->Map(vb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            std::memcpy(mapped.pData, verts, sizeof(verts));
            ctx_->Unmap(vb_.Get(), 0);
        }
        UINT stride = sizeof(Vertex), offset = 0;
        ctx_->IASetVertexBuffers(0, 1, vb_.GetAddressOf(), &stride, &offset);
        ID3D11ShaderResourceView* srvs[2] = {it->second.srvY.Get(), it->second.srvUv.Get()};
        ctx_->PSSetShaderResources(0, 2, srvs);
        ctx_->Draw(4, 0);
        ID3D11ShaderResourceView* nullSrvs[2] = {nullptr, nullptr};
        ctx_->PSSetShaderResources(0, 2, nullSrvs);
    }

    // Begin Direct2D overlay pass after 3D video quads
    beginOverlay();
}

bool D3DRenderer::beginOverlay() {
    if (!d2dCtx_ || !d2dTarget_) return false;
    if (!d2dDrawing_) {
        d2dCtx_->SetTarget(d2dTarget_.Get());
        d2dCtx_->BeginDraw();
        d2dDrawing_ = true;
    }
    return true;
}

void D3DRenderer::drawCursor(const CursorOverlay& cursor) {
    if (!cursor.visible || !d2dCtx_) return;
    if (!beginOverlay()) return;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> fill, stroke;
    d2dCtx_->CreateSolidColorBrush(D2D1::ColorF(0.08f, 0.09f, 0.11f, 0.96f), &fill);
    d2dCtx_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.98f), &stroke);
    const float cx = cursor.x - cursor.hotX;
    const float cy = cursor.y - cursor.hotY;

    if (cursor.shape == "text") {
        d2dCtx_->DrawLine(D2D1::Point2F(cx, cy - 8), D2D1::Point2F(cx, cy + 8), stroke.Get(), 2.2f);
        d2dCtx_->DrawLine(D2D1::Point2F(cx - 4, cy - 8), D2D1::Point2F(cx + 4, cy - 8), stroke.Get(), 1.6f);
        d2dCtx_->DrawLine(D2D1::Point2F(cx - 4, cy + 8), D2D1::Point2F(cx + 4, cy + 8), stroke.Get(), 1.6f);
    } else if (cursor.shape == "crosshair") {
        d2dCtx_->DrawLine(D2D1::Point2F(cx - 9, cy), D2D1::Point2F(cx + 9, cy), stroke.Get(), 1.6f);
        d2dCtx_->DrawLine(D2D1::Point2F(cx, cy - 9), D2D1::Point2F(cx, cy + 9), stroke.Get(), 1.6f);
    } else if (cursor.shape == "wait" || cursor.shape == "progress") {
        d2dCtx_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 8.0f, 8.0f), stroke.Get(), 2.0f);
    } else {
        // Crisp high-DPI vector arrow cursor
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
        if (SUCCEEDED(d2dFactory_->CreatePathGeometry(&geo))) {
            Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(geo->Open(&sink))) {
                sink->BeginFigure(D2D1::Point2F(cx, cy), D2D1_FIGURE_BEGIN_FILLED);
                const D2D1_POINT_2F pts[] = {
                    {cx, cy + 19.0f},
                    {cx + 5.0f, cy + 14.5f},
                    {cx + 8.5f, cy + 21.0f},
                    {cx + 11.2f, cy + 19.7f},
                    {cx + 7.8f, cy + 13.0f},
                    {cx + 14.2f, cy + 13.0f},
                };
                sink->AddLines(pts, 6);
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
                d2dCtx_->FillGeometry(geo.Get(), fill.Get());
                d2dCtx_->DrawGeometry(geo.Get(), stroke.Get(), 1.6f);
            }
        }
    }
}

void D3DRenderer::endFrame(bool presentNow) {
    if (d2dDrawing_ && d2dCtx_) {
        d2dCtx_->EndDraw();
        d2dDrawing_ = false;
    }
    if (presentNow && swapChain_ && !offscreen_) {
        const UINT flags = tearingSupported_ ? DXGI_PRESENT_ALLOW_TEARING : 0u;
        swapChain_->Present(0, flags);
    }
    const uint64_t now = qpcUs();
    ++fpsFrames_;
    if (fpsStartUs_ == 0) fpsStartUs_ = now;
    else if (now - fpsStartUs_ >= 500000ULL) {
        renderedFps_ = static_cast<double>(fpsFrames_) * 1000000.0 / static_cast<double>(now - fpsStartUs_);
        fpsStartUs_ = now;
        fpsFrames_ = 0;
    }
}

bool D3DRenderer::saveBackBufferPng(const std::wstring& path) {
    if (!device_ || !ctx_ || !backBuffer_) return false;
    D3D11_TEXTURE2D_DESC td{};
    backBuffer_->GetDesc(&td);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    td.MiscFlags = 0;

    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
    if (FAILED(device_->CreateTexture2D(&td, nullptr, &staging))) return false;
    ctx_->CopyResource(staging.Get(), backBuffer_.Get());

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx_->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;

    Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
    Microsoft::WRL::ComPtr<IWICStream> stream;
    Microsoft::WRL::ComPtr<IWICBitmapEncoder> enc;
    Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;

    bool ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
              SUCCEEDED(wic->CreateStream(&stream)) &&
              SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
              SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
              SUCCEEDED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
              SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) &&
              SUCCEEDED(frame->Initialize(nullptr)) &&
              SUCCEEDED(frame->SetSize(td.Width, td.Height)) &&
              SUCCEEDED(frame->SetPixelFormat(&fmt)) &&
              SUCCEEDED(frame->WritePixels(td.Height, mapped.RowPitch,
                                           mapped.RowPitch * td.Height,
                                           static_cast<BYTE*>(mapped.pData))) &&
              SUCCEEDED(frame->Commit()) &&
              SUCCEEDED(enc->Commit());

    ctx_->Unmap(staging.Get(), 0);
    return ok;
}

} // namespace tv::viewer
