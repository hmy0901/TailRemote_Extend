#pragma once

#include "VideoDecoder.h"
#include "../../shared/WorkspaceLayout.h"
#include <d2d1_1.h>
#include <d3d11.h>
#include <dwrite.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <string>
#include <unordered_map>
#include <vector>

namespace tv::viewer {

struct TileDrawItem {
    tv::layout::RectF destRect;
    int rotation = 0; // 0, 90, 180, 270
    DecodedFrame frame;
    std::string displayId;
    std::string label;
    bool connected = false;
};

struct CursorOverlay {
    bool visible = false;
    float x = 0.0f;
    float y = 0.0f;
    float hotX = 0.0f;
    float hotY = 0.0f;
    std::string shape = "default";
};

class D3DRenderer {
public:
    D3DRenderer() = default;
    ~D3DRenderer();

    bool init(HWND hwnd, int width, int height);
    bool initOffscreenWarp(int width, int height);
    void resize(int width, int height);
    void shutdown();

    ID3D11Device* device() const noexcept { return device_.Get(); }
    ID3D11DeviceContext* context() const noexcept { return ctx_.Get(); }
    ID2D1DeviceContext* d2dContext() const noexcept { return d2dCtx_.Get(); }
    IDWriteFactory* dwriteFactory() const noexcept { return dwrite_.Get(); }
    int width() const noexcept { return width_; }
    int height() const noexcept { return height_; }
    double renderedFps() const noexcept { return renderedFps_; }

    bool beginFrame();
    void drawVideoTiles(const std::vector<TileDrawItem>& tiles);
    bool beginOverlay();
    void drawCursor(const CursorOverlay& cursor);
    void endFrame(bool presentNow = true);

    bool saveBackBufferPng(const std::wstring& path);

private:
    bool createShadersAndPipeline();
    bool createTargetResources();
    void releaseTargetResources();
    void ensureCopyTexture(const std::string& id, int w, int h);

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx_;
    Microsoft::WRL::ComPtr<IDXGISwapChain3> swapChain_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> backBuffer_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rtv_;

    Microsoft::WRL::ComPtr<ID3D11VertexShader> vs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> ps_;
    Microsoft::WRL::ComPtr<ID3D11InputLayout> inputLayout_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> vb_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler_;
    Microsoft::WRL::ComPtr<ID3D11BlendState> blend_;

    Microsoft::WRL::ComPtr<ID2D1Factory1> d2dFactory_;
    Microsoft::WRL::ComPtr<ID2D1Device> d2dDevice_;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> d2dCtx_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> d2dTarget_;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;

    struct CopySlot {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srvY;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srvUv;
        int w = 0;
        int h = 0;
    };
    std::unordered_map<std::string, CopySlot> copySlots_;

    int width_ = 1280;
    int height_ = 720;
    bool offscreen_ = false;
    bool tearingSupported_ = false;
    bool d2dDrawing_ = false;

    uint64_t fpsStartUs_ = 0;
    int fpsFrames_ = 0;
    double renderedFps_ = 0.0;
};

} // namespace tv::viewer
