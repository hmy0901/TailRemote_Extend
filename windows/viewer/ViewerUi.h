#pragma once

#include "D3DRenderer.h"
#include "MultiStreamManager.h"
#include "ViewerConfig.h"
#include "ViewerUpdater.h"
#include "../../shared/InputModes.h"
#include "../../shared/WorkspaceLayout.h"
#include <string>
#include <vector>

namespace tv::viewer {

enum class UiButtonId : uint16_t {
    None = 0,
    // Home screen
    HomeConnect,
    HomeLangToggle,
    HomeChannelStable,
    HomeChannelBeta,
    HomeAutoExtendToggle,
    HomeCheckUpdate,
    HomeInstallUpdate,
    HomeHostConnectBase = 100, // + index
    HomeHostFavBase = 200,     // + index
    HomeHostDelBase = 300,     // + index
    // Passcode modal
    PasscodeSubmit = 400,
    PasscodeCancel,
    // Session toolbar
    TbCollapseToggle = 500,
    TbDisplayPrimary,
    TbDisplayExtended,
    TbDisplaySingle,
    TbDisplayAll,
    TbAddVirtual,
    TbModeDesktop,
    TbModeRdp,
    TbModeTeamViewer,
    TbLayoutHorizontal,
    TbLayoutVertical,
    TbLayoutActual,
    TbZoomOut,
    TbZoomIn,
    TbZoomFit,
    TbZoom1to1,
    TbCaptureToggle,
    TbSendSas,
    TbSendWin,
    TbClipboardSync,
    TbCycleFps,
    TbCycleProfile,
    TbToggleHud,
    TbToggleDock,
    TbFullscreen,
    TbDisconnect,
};

struct UiHitTarget {
    UiButtonId id = UiButtonId::None;
    tv::layout::RectF rect{};
    int param = 0;
};

struct ViewerUiState {
    bool inSession = false;
    bool passcodePrompt = false;
    bool toolbarCollapsed = false;
    bool showHud = true;
    bool captureActive = false;
    bool fullscreen = false;
    bool busy = false;
    std::string statusBanner;
    std::string errorBanner;

    tv::layout::ViewMode viewMode = tv::layout::ViewMode::All;
    tv::layout::Arrangement arrangement = tv::layout::Arrangement::Horizontal;
    tv::layout::ZoomMode zoomMode = tv::layout::ZoomMode::Fit;
    float zoom = 1.0f;
    tv::input::OpMode opMode = tv::input::OpMode::DesktopNative;

    ViewerUpdateStatus updateStatus{};
    StreamDiagnostics diag{};
    int displayCount = 0;
};

class ViewerUi {
public:
    ViewerUi() = default;

    void drawHome(ID2D1DeviceContext* dc, IDWriteFactory* dw, int w, int h,
                  const ViewerConfig& cfg, const ViewerUiState& st,
                  const std::string& urlDraft, const std::string& passcodeDraft);

    void drawSessionOverlay(ID2D1DeviceContext* dc, IDWriteFactory* dw, int w, int h,
                            const ViewerConfig& cfg, const ViewerUiState& st);

    void drawDemoWorkspace(ID2D1DeviceContext* dc, IDWriteFactory* dw, int w, int h,
                           const ViewerConfig& cfg, const ViewerUiState& st);

    UiButtonId hitTest(float x, float y, int& outParam) const noexcept;

private:
    std::vector<UiHitTarget> targets_;
    void addTarget(UiButtonId id, float x, float y, float w, float h, int param = 0);
    bool isZh(const ViewerConfig& cfg) const noexcept { return cfg.language != "en"; }
};

} // namespace tv::viewer
