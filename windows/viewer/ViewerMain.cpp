// TailRemote_Extend Native Windows Viewer v0.2.0-alpha.1
// Pure Win32 + C++20 + Direct3D 11 + Direct2D/DirectWrite + Media Foundation + tailrtc_client.
// ZERO WebView2 / ZERO Chromium / ZERO Electron.

#include "AudioPlayer.h"
#include "D3DRenderer.h"
#include "MultiStreamManager.h"
#include "ViewerConfig.h"
#include "ViewerHooks.h"
#include "ViewerUi.h"
#include "ViewerUpdater.h"
#include "../host/json/Json.h"
#include "../../shared/InputModes.h"
#include "../../shared/WorkspaceLayout.h"

#include <windows.h>
#include <windowsx.h>
#include <imm.h>
#include <shellapi.h>
#include <shlobj.h>
#include <algorithm>
#include <cmath>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef TAILREMOTE_FULL_VERSION
#define TAILREMOTE_FULL_VERSION "0.2.0-alpha.1"
#endif

namespace {

constexpr wchar_t kClassName[] = L"TailRemoteExtendNativeViewerWnd";

std::mutex g_stateMutex;
HWND g_hwnd = nullptr;
HHOOK g_kbdHook = nullptr;
tv::viewer::ViewerConfig g_cfg;
tv::viewer::ViewerUiState g_uiState;
tv::viewer::D3DRenderer g_renderer;
tv::viewer::ViewerUi g_ui;
tv::viewer::MultiStreamManager g_mgr;
tv::viewer::AudioPlayer g_audio;
tv::viewer::CaptureHookState g_capture;
tv::input::TouchGestureController g_touch;
tv::layout::WorkspaceLayout g_wsLayout;

std::string g_urlDraft = "https://";
std::string g_passcodeDraft;
size_t g_singleDisplayIdx = 0;
float g_panX = 0.0f;
float g_panY = 0.0f;
uint32_t g_ptrSeq = 1;
bool g_fullscreen = false;
WINDOWPLACEMENT g_prevPlacement{sizeof(g_prevPlacement)};
bool g_draggingButton[5]{};
std::string g_dragOriginDisplay[5];

std::wstring viewerConfigPath() {
    wchar_t base[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, base))) {
        std::wstring dir = std::wstring(base) + L"\\TailRemote_Extend";
        CreateDirectoryW(dir.c_str(), nullptr);
        return dir + L"\\viewer.json";
    }
    return L"viewer.json";
}

void saveViewerConfig() {
    tv::MutJsonDoc doc = tv::MutJsonDoc::object();
    auto r = doc.root();
    r.set("clientId", g_cfg.clientId)
     .set("language", g_cfg.language)
     .set("updateChannel", g_cfg.updateChannel)
     .set("autoExtendOnConnect", g_cfg.autoExtendOnConnect)
     .set("preferredFps", g_cfg.preferredFps)
     .set("perfProfile", g_cfg.perfProfile)
     .set("preferH265", g_cfg.preferH265)
     .set("touchMode", g_cfg.touchMode)
     .set("toolbarDock", g_cfg.toolbarDock)
     .set("releaseCaptureHotkey", g_cfg.releaseCaptureHotkey);
    auto hosts = r.addArr("hosts");
    for (const auto& h : g_cfg.hosts) {
        auto obj = hosts.pushObj();
        obj.set("label", h.label).set("url", h.url).set("favorite", h.favorite);
    }
    const std::string text = doc.dump();
    const std::wstring path = viewerConfigPath();
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD wr = 0;
        WriteFile(f, text.data(), static_cast<DWORD>(text.size()), &wr, nullptr);
        CloseHandle(f);
    }
}

void loadViewerConfig() {
    const std::wstring path = viewerConfigPath();
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(f, &sz) || sz.QuadPart <= 0 || sz.QuadPart > 1024 * 1024) {
        CloseHandle(f);
        return;
    }
    std::string text(static_cast<size_t>(sz.QuadPart), '\0');
    DWORD got = 0;
    ReadFile(f, text.data(), static_cast<DWORD>(text.size()), &got, nullptr);
    CloseHandle(f);
    auto doc = tv::JsonDoc::parse(text);
    if (!doc || !doc.root().isObject()) return;
    const auto r = doc.root();
    g_cfg.clientId = r.str("clientId", g_cfg.clientId);
    g_cfg.language = r.str("language", g_cfg.language);
    g_cfg.updateChannel = r.str("updateChannel", g_cfg.updateChannel);
    g_cfg.autoExtendOnConnect = r.boolean("autoExtendOnConnect", g_cfg.autoExtendOnConnect);
    g_cfg.preferredFps = static_cast<int>(r.i64("preferredFps", g_cfg.preferredFps));
    g_cfg.perfProfile = r.str("perfProfile", g_cfg.perfProfile);
    g_cfg.preferH265 = r.boolean("preferH265", g_cfg.preferH265);
    g_cfg.touchMode = r.str("touchMode", g_cfg.touchMode);
    g_cfg.toolbarDock = r.str("toolbarDock", g_cfg.toolbarDock);
    g_cfg.releaseCaptureHotkey = r.str("releaseCaptureHotkey", g_cfg.releaseCaptureHotkey);
    g_cfg.hosts.clear();
    if (r["hosts"].isArray()) {
        r["hosts"].forEachArray([&](tv::JsonVal h) {
            if (!h.isObject()) return;
            const std::string url = h.str("url");
            if (!url.empty()) g_cfg.hosts.push_back({h.str("label", url), url, h.boolean("favorite", false)});
        });
    }
    if (g_cfg.touchMode == "rdp") g_uiState.opMode = tv::input::OpMode::RdpTouch;
    else if (g_cfg.touchMode == "teamviewer") g_uiState.opMode = tv::input::OpMode::TeamViewerTouch;
    else g_uiState.opMode = tv::input::OpMode::DesktopNative;
    g_touch.settings.mode = g_uiState.opMode;
}

std::string readClipboardUtf8(HWND hwnd) {
    std::string out;
    if (!OpenClipboard(hwnd)) return out;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        const auto* w = static_cast<const wchar_t*>(GlobalLock(h));
        if (w) {
            const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
            if (n > 1) {
                out.resize(static_cast<size_t>(n - 1));
                WideCharToMultiByte(CP_UTF8, 0, w, -1, out.data(), n, nullptr, nullptr);
            }
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    return out;
}

std::string vkToDomCode(UINT vk, LPARAM lp) {
    if (vk >= 'A' && vk <= 'Z') return std::string("Key") + static_cast<char>(vk);
    if (vk >= '0' && vk <= '9') return std::string("Digit") + static_cast<char>(vk);
    if (vk >= VK_F1 && vk <= VK_F24) return "F" + std::to_string(vk - VK_F1 + 1);
    const bool ext = (lp & (1L << 24)) != 0;
    switch (vk) {
    case VK_ESCAPE: return "Escape";
    case VK_TAB: return "Tab";
    case VK_BACK: return "Backspace";
    case VK_RETURN: return ext ? "NumpadEnter" : "Enter";
    case VK_SPACE: return "Space";
    case VK_LSHIFT: return "ShiftLeft";
    case VK_RSHIFT: return "ShiftRight";
    case VK_SHIFT: return ((lp >> 16) & 0xFF) == 0x36 ? "ShiftRight" : "ShiftLeft";
    case VK_LCONTROL: return "ControlLeft";
    case VK_RCONTROL: return "ControlRight";
    case VK_CONTROL: return ext ? "ControlRight" : "ControlLeft";
    case VK_LMENU: return "AltLeft";
    case VK_RMENU: return "AltRight";
    case VK_MENU: return ext ? "AltRight" : "AltLeft";
    case VK_LWIN: return "MetaLeft";
    case VK_RWIN: return "MetaRight";
    case VK_LEFT: return "ArrowLeft";
    case VK_RIGHT: return "ArrowRight";
    case VK_UP: return "ArrowUp";
    case VK_DOWN: return "ArrowDown";
    case VK_HOME: return "Home";
    case VK_END: return "End";
    case VK_PRIOR: return "PageUp";
    case VK_NEXT: return "PageDown";
    case VK_INSERT: return "Insert";
    case VK_DELETE: return "Delete";
    case VK_CAPITAL: return "CapsLock";
    case VK_NUMLOCK: return "NumLock";
    case VK_PAUSE: return "Pause";
    case VK_OEM_MINUS: return "Minus";
    case VK_OEM_PLUS: return "Equal";
    case VK_OEM_4: return "BracketLeft";
    case VK_OEM_6: return "BracketRight";
    case VK_OEM_5: return "Backslash";
    case VK_OEM_1: return "Semicolon";
    case VK_OEM_7: return "Quote";
    case VK_OEM_3: return "Backquote";
    case VK_OEM_COMMA: return "Comma";
    case VK_OEM_PERIOD: return "Period";
    case VK_OEM_2: return "Slash";
    default: return {};
    }
}

uint8_t currentMods() noexcept {
    uint8_t m = 0;
    if (GetKeyState(VK_SHIFT) & 0x8000) m |= 0x01u;
    if (GetKeyState(VK_CONTROL) & 0x8000) m |= 0x02u;
    if (GetKeyState(VK_MENU) & 0x8000) m |= 0x04u;
    if ((GetKeyState(VK_LWIN) & 0x8000) || (GetKeyState(VK_RWIN) & 0x8000)) m |= 0x08u;
    return m;
}

void rebuildWorkspace() {
    const auto displays = g_mgr.displays();
    std::string singleId;
    if (g_uiState.viewMode == tv::layout::ViewMode::Single && !displays.empty()) {
        singleId = displays[g_singleDisplayIdx % displays.size()].id;
    }
    g_wsLayout = tv::layout::computeWorkspaceLayout(displays, g_uiState.viewMode, g_uiState.arrangement, {}, singleId);
    tv::layout::computeViewportRects(g_wsLayout, static_cast<float>(g_renderer.width()),
                                     static_cast<float>(g_renderer.height()),
                                     g_uiState.zoomMode, g_uiState.zoom, g_panX, g_panY);
    g_uiState.zoom = g_wsLayout.effectiveScale;
    g_uiState.displayCount = static_cast<int>(displays.size());
}

void toggleFullscreen(HWND hwnd) {
    g_fullscreen = !g_fullscreen;
    g_uiState.fullscreen = g_fullscreen;
    if (g_fullscreen) {
        GetWindowPlacement(hwnd, &g_prevPlacement);
        SetWindowLongPtrW(hwnd, GWL_STYLE, (GetWindowLongPtrW(hwnd, GWL_STYLE) & ~WS_OVERLAPPEDWINDOW) | WS_POPUP);
        MONITORINFO mi{sizeof(mi)};
        if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi)) {
            SetWindowPos(hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top,
                         mi.rcMonitor.right - mi.rcMonitor.left,
                         mi.rcMonitor.bottom - mi.rcMonitor.top,
                         SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        }
    } else {
        SetWindowLongPtrW(hwnd, GWL_STYLE, (GetWindowLongPtrW(hwnd, GWL_STYLE) & ~WS_POPUP) | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(hwnd, &g_prevPlacement);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
}

void setCaptureActive(bool active) {
    g_capture.releaseHotkey = tv::viewer::parseReleaseHotkey(g_cfg.releaseCaptureHotkey);
    g_capture.setCapture(active);
    g_uiState.captureActive = g_capture.captureActive;
}

LRESULT CALLBACK lowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION && lParam != 0) {
        const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
        const bool isDown = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
        const bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool alt = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
        const bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
        const bool win = ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0) || ((GetAsyncKeyState(VK_RWIN) & 0x8000) != 0);
        const auto action = g_capture.evaluateKey(kb->vkCode, isDown, ctrl, alt, shift, win);
        if (action == tv::viewer::InterceptAction::ReleaseCapture) {
            g_uiState.captureActive = false;
            g_mgr.releaseAllInputs();
            return 1;
        }
        if (action == tv::viewer::InterceptAction::ForwardToRemote && g_uiState.inSession) {
            const std::string code = vkToDomCode(kb->vkCode, 0);
            if (!code.empty()) {
                g_mgr.sendBinaryAll("input", tv::input::wire::encodeKey(isDown, currentMods(), false, code));
            }
            return 1;
        }
    }
    return CallNextHookEx(g_kbdHook, nCode, wParam, lParam);
}

void dispatchTouchActions(const std::vector<tv::input::InputAction>& actions) {
    using namespace tv::input;
    for (const auto& a : actions) {
        switch (a.kind) {
        case InputActionKind::Move:
            g_mgr.sendBinary(a.displayId, "mouse", wire::encodeMouseMove(currentMods(), a.u, a.v, g_ptrSeq++));
            break;
        case InputActionKind::ButtonDown:
            g_mgr.sendBinary(a.displayId, "input", wire::encodeMouseButton(true, currentMods(), a.button, a.u, a.v, g_ptrSeq++));
            break;
        case InputActionKind::ButtonUp:
            g_mgr.sendBinary(a.displayId, "input", wire::encodeMouseButton(false, currentMods(), a.button, a.u, a.v, g_ptrSeq++));
            break;
        case InputActionKind::ButtonUpNoWarp:
            g_mgr.sendBinary(a.displayId, "input", wire::encodeButtonUpNoWarp(currentMods(), a.button));
            break;
        case InputActionKind::Wheel:
            g_mgr.sendBinary(a.displayId, "input", wire::encodeWheel(currentMods(), true, a.u, a.v, a.dx, a.dy));
            break;
        case InputActionKind::ZoomAt: {
            float nz = g_uiState.zoom;
            tv::layout::zoomAtPoint(g_wsLayout, static_cast<float>(g_renderer.width()),
                                    static_cast<float>(g_renderer.height()),
                                    g_uiState.zoom, g_uiState.zoom * a.zoomFactor,
                                    a.anchorX, a.anchorY, g_panX, g_panY, nz);
            g_uiState.zoomMode = tv::layout::ZoomMode::Free;
            g_uiState.zoom = nz;
            rebuildWorkspace();
            break;
        }
        case InputActionKind::PanBy:
            g_panX += a.dx;
            g_panY += a.dy;
            if (g_uiState.zoomMode == tv::layout::ZoomMode::Fit) g_uiState.zoomMode = tv::layout::ZoomMode::Free;
            rebuildWorkspace();
            break;
        case InputActionKind::FollowCursor:
            tv::layout::followCursorPan(g_wsLayout, static_cast<float>(g_renderer.width()),
                                        static_cast<float>(g_renderer.height()),
                                        a.dx, a.dy, 60.0f, g_panX, g_panY);
            rebuildWorkspace();
            break;
        }
    }
}

void beginConnection(const std::string& rawUrl) {
    const auto parsed = tv::viewer::parseViewerUrl(rawUrl, g_cfg.allowPrivateLanHttps, g_cfg.allowPrivateLanHttp);
    if (!parsed.valid) {
        g_uiState.errorBanner = "Enter a valid Tailscale HTTPS (*.ts.net / 100.x) or private LAN Direct URL.";
        return;
    }
    g_uiState.errorBanner.clear();
    g_uiState.busy = true;
    g_uiState.statusBanner = "Connecting to " + parsed.originKey + "...";

    std::thread([parsed, rawUrl]() {
        bool needPass = false;
        std::string err;
        tv::viewer::ViewerConfig cfgCopy;
        {
            std::lock_guard lock(g_stateMutex);
            cfgCopy = g_cfg;
        }
        auto st = g_mgr.connectHost(parsed, cfgCopy, needPass, err);
        if (needPass) {
            std::lock_guard lock(g_stateMutex);
            g_cfg.clientId = cfgCopy.clientId;
            g_uiState.busy = false;
            g_uiState.passcodePrompt = true;
            g_uiState.statusBanner.clear();
            return;
        }
        if (!st.ok) {
            std::lock_guard lock(g_stateMutex);
            g_uiState.busy = false;
            g_uiState.errorBanner = err;
            g_uiState.statusBanner.clear();
            return;
        }
        if (cfgCopy.autoExtendOnConnect && st.virtualDisplayDriverInstalled) {
            tv::layout::DisplayInfo vddInfo{};
            std::string vErr;
            if (g_mgr.addVirtualDisplay(cfgCopy, vddInfo, vErr)) {
                st.displays = g_mgr.displays();
            }
        }
        const auto indices = tv::layout::selectVisibleDisplayIndices(st.displays, g_uiState.viewMode);
        if (!g_mgr.startStreamsForDisplays(st.displays, indices, cfgCopy, err)) {
            std::lock_guard lock(g_stateMutex);
            g_uiState.busy = false;
            g_uiState.errorBanner = err.empty() ? "Failed to start stream" : err;
            return;
        }
        {
            std::lock_guard lock(g_stateMutex);
            g_cfg.clientId = cfgCopy.clientId;
            g_cfg.addOrTouchHost(rawUrl, st.hostName.empty() ? parsed.host : st.hostName);
            saveViewerConfig();
            g_uiState.busy = false;
            g_uiState.inSession = true;
            g_uiState.statusBanner.clear();
            rebuildWorkspace();
        }
    }).detach();
}

void handleUiClick(HWND hwnd, tv::viewer::UiButtonId id, int param) {
    using tv::viewer::UiButtonId;
    switch (id) {
    case UiButtonId::HomeConnect:
        beginConnection(g_urlDraft);
        break;
    case UiButtonId::HomeLangToggle:
        g_cfg.language = (g_cfg.language == "en") ? "zh-TW" : "en";
        saveViewerConfig();
        break;
    case UiButtonId::HomeChannelStable:
        g_cfg.updateChannel = "stable";
        saveViewerConfig();
        break;
    case UiButtonId::HomeChannelBeta:
        g_cfg.updateChannel = "beta";
        saveViewerConfig();
        break;
    case UiButtonId::HomeAutoExtendToggle:
        g_cfg.autoExtendOnConnect = !g_cfg.autoExtendOnConnect;
        saveViewerConfig();
        break;
    case UiButtonId::HomeCheckUpdate:
        std::thread([ch = g_cfg.updateChannel]() {
            const auto res = tv::viewer::checkForViewerUpdates(TAILREMOTE_FULL_VERSION, ch);
            std::lock_guard lock(g_stateMutex);
            g_uiState.updateStatus = res;
        }).detach();
        break;
    case UiButtonId::HomeInstallUpdate:
        if (g_uiState.updateStatus.updateAvailable) {
            std::thread([]() {
                wchar_t tmpDir[MAX_PATH]{};
                GetTempPathW(MAX_PATH, tmpDir);
                std::wstring zip = std::wstring(tmpDir) + L"TailRemote_Extend_viewer_update.zip";
                std::string err;
                if (tv::viewer::downloadAndVerifySha256(g_uiState.updateStatus.downloadUrl,
                                                         g_uiState.updateStatus.expectedSha256, zip, err)) {
                    tv::viewer::applyStagedViewerZip(zip, err);
                    PostQuitMessage(0);
                } else {
                    g_uiState.errorBanner = err;
                }
            }).detach();
        }
        break;
    case UiButtonId::HomeHostConnectBase:
        if (param >= 0 && static_cast<size_t>(param) < g_cfg.hosts.size()) {
            g_urlDraft = g_cfg.hosts[static_cast<size_t>(param)].url;
            beginConnection(g_urlDraft);
        }
        break;
    case UiButtonId::HomeHostFavBase:
        if (param >= 0 && static_cast<size_t>(param) < g_cfg.hosts.size()) {
            g_cfg.toggleFavorite(g_cfg.hosts[static_cast<size_t>(param)].url);
        }
        break;
    case UiButtonId::HomeHostDelBase:
        if (param >= 0 && static_cast<size_t>(param) < g_cfg.hosts.size()) {
            g_cfg.removeHost(g_cfg.hosts[static_cast<size_t>(param)].url);
        }
        break;
    case UiButtonId::PasscodeCancel:
        g_uiState.passcodePrompt = false;
        g_passcodeDraft.clear();
        break;
    case UiButtonId::PasscodeSubmit:
        std::thread([pw = g_passcodeDraft]() {
            tv::viewer::HostStatus st{};
            std::string err;
            if (!g_mgr.submitPasscode(pw, st, err)) {
                g_uiState.errorBanner = err;
                return;
            }
            g_uiState.passcodePrompt = false;
            g_passcodeDraft.clear();
            const auto indices = tv::layout::selectVisibleDisplayIndices(st.displays, g_uiState.viewMode);
            if (g_mgr.startStreamsForDisplays(st.displays, indices, g_cfg, err)) {
                g_cfg.addOrTouchHost(g_urlDraft, st.hostName.empty() ? g_urlDraft : st.hostName);
                g_uiState.inSession = true;
                rebuildWorkspace();
            } else {
                g_uiState.errorBanner = err;
            }
        }).detach();
        break;
    case UiButtonId::TbCollapseToggle:
        g_uiState.toolbarCollapsed = !g_uiState.toolbarCollapsed;
        break;
    case UiButtonId::TbDisplayPrimary:
        g_uiState.viewMode = tv::layout::ViewMode::Primary;
        rebuildWorkspace();
        g_mgr.syncVisibleDisplays(g_mgr.displays(), tv::layout::selectVisibleDisplayIndices(g_mgr.displays(), g_uiState.viewMode), g_cfg);
        break;
    case UiButtonId::TbDisplayExtended:
        g_uiState.viewMode = tv::layout::ViewMode::Extended;
        rebuildWorkspace();
        g_mgr.syncVisibleDisplays(g_mgr.displays(), tv::layout::selectVisibleDisplayIndices(g_mgr.displays(), g_uiState.viewMode), g_cfg);
        break;
    case UiButtonId::TbDisplaySingle: {
        const auto displays = g_mgr.displays();
        if (!displays.empty()) {
            g_singleDisplayIdx = (g_uiState.viewMode == tv::layout::ViewMode::Single)
                ? (g_singleDisplayIdx + 1) % displays.size() : 0;
            g_uiState.viewMode = tv::layout::ViewMode::Single;
            rebuildWorkspace();
            const std::string sid = displays[g_singleDisplayIdx].id;
            g_mgr.syncVisibleDisplays(displays, tv::layout::selectVisibleDisplayIndices(displays, g_uiState.viewMode, sid), g_cfg);
        }
        break;
    }
    case UiButtonId::TbDisplayAll:
        g_uiState.viewMode = tv::layout::ViewMode::All;
        rebuildWorkspace();
        g_mgr.syncVisibleDisplays(g_mgr.displays(), tv::layout::selectVisibleDisplayIndices(g_mgr.displays(), g_uiState.viewMode), g_cfg);
        break;
    case UiButtonId::TbAddVirtual:
        std::thread([]() {
            tv::layout::DisplayInfo info{};
            std::string err;
            if (g_mgr.addVirtualDisplay(g_cfg, info, err)) {
                g_uiState.viewMode = tv::layout::ViewMode::All;
                rebuildWorkspace();
                g_mgr.syncVisibleDisplays(g_mgr.displays(), tv::layout::selectVisibleDisplayIndices(g_mgr.displays(), g_uiState.viewMode), g_cfg);
            }
        }).detach();
        break;
    case UiButtonId::TbModeDesktop:
        g_uiState.opMode = tv::input::OpMode::DesktopNative;
        g_touch.settings.mode = g_uiState.opMode;
        break;
    case UiButtonId::TbModeRdp:
        g_uiState.opMode = tv::input::OpMode::RdpTouch;
        g_touch.settings.mode = g_uiState.opMode;
        break;
    case UiButtonId::TbModeTeamViewer:
        g_uiState.opMode = tv::input::OpMode::TeamViewerTouch;
        g_touch.settings.mode = g_uiState.opMode;
        break;
    case UiButtonId::TbLayoutHorizontal:
        g_uiState.arrangement = tv::layout::Arrangement::Horizontal;
        rebuildWorkspace();
        break;
    case UiButtonId::TbLayoutVertical:
        g_uiState.arrangement = tv::layout::Arrangement::Vertical;
        rebuildWorkspace();
        break;
    case UiButtonId::TbLayoutActual:
        g_uiState.arrangement = tv::layout::Arrangement::Actual;
        rebuildWorkspace();
        break;
    case UiButtonId::TbZoomOut:
        g_uiState.zoomMode = tv::layout::ZoomMode::Free;
        g_uiState.zoom = tv::layout::clampZoom(g_uiState.zoom * 0.85f);
        rebuildWorkspace();
        break;
    case UiButtonId::TbZoomIn:
        g_uiState.zoomMode = tv::layout::ZoomMode::Free;
        g_uiState.zoom = tv::layout::clampZoom(g_uiState.zoom * 1.15f);
        rebuildWorkspace();
        break;
    case UiButtonId::TbZoomFit:
        g_uiState.zoomMode = tv::layout::ZoomMode::Fit;
        rebuildWorkspace();
        break;
    case UiButtonId::TbZoom1to1:
        g_uiState.zoomMode = tv::layout::ZoomMode::Actual1to1;
        rebuildWorkspace();
        break;
    case UiButtonId::TbCaptureToggle:
        setCaptureActive(!g_capture.captureActive);
        break;
    case UiButtonId::TbSendSas:
        g_mgr.sendTextAll("sas");
        break;
    case UiButtonId::TbSendWin:
        g_mgr.sendBinaryAll("input", tv::input::wire::encodeKey(true, 0, false, "MetaLeft"));
        g_mgr.sendBinaryAll("input", tv::input::wire::encodeKey(false, 0, false, "MetaLeft"));
        break;
    case UiButtonId::TbClipboardSync:
        std::thread([]() {
            std::string remoteText;
            if (g_mgr.hostClient().getClipboard(remoteText) && OpenClipboard(g_hwnd)) {
                EmptyClipboard();
                const std::wstring w = tv::viewer::utf8ToWide(remoteText);
                HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * sizeof(wchar_t));
                if (mem) {
                    auto* dst = static_cast<wchar_t*>(GlobalLock(mem));
                    std::copy(w.begin(), w.end(), dst);
                    dst[w.size()] = L'\0';
                    GlobalUnlock(mem);
                    SetClipboardData(CF_UNICODETEXT, mem);
                }
                CloseClipboard();
            }
        }).detach();
        break;
    case UiButtonId::TbCycleFps: {
        static constexpr int kFpsCycle[] = {0, 30, 60, 90, 120};
        size_t idx = 0;
        for (size_t i = 0; i < 5; ++i) if (kFpsCycle[i] == g_cfg.preferredFps) idx = (i + 1) % 5;
        g_cfg.preferredFps = kFpsCycle[idx];
        g_mgr.applyStreamSettings(g_cfg.preferredFps, g_cfg.perfProfile);
        break;
    }
    case UiButtonId::TbCycleProfile:
        if (g_cfg.perfProfile == "low-latency") g_cfg.perfProfile = "balanced";
        else if (g_cfg.perfProfile == "balanced") g_cfg.perfProfile = "quality";
        else g_cfg.perfProfile = "low-latency";
        g_mgr.applyStreamSettings(g_cfg.preferredFps, g_cfg.perfProfile);
        break;
    case UiButtonId::TbToggleHud:
        g_uiState.showHud = !g_uiState.showHud;
        break;
    case UiButtonId::TbToggleDock:
        g_cfg.toolbarDock = (g_cfg.toolbarDock == "bottom") ? "top" : "bottom";
        break;
    case UiButtonId::TbFullscreen:
        toggleFullscreen(hwnd);
        break;
    case UiButtonId::TbDisconnect:
        setCaptureActive(false);
        g_mgr.disconnect();
        g_uiState.inSession = false;
        g_wsLayout = {};
        break;
    default:
        break;
    }
}

void renderFrame() {
    if (!g_renderer.beginFrame()) return;
    if (!g_uiState.inSession) {
        if (g_renderer.beginOverlay()) {
            g_ui.drawHome(g_renderer.d2dContext(), g_renderer.dwriteFactory(),
                          g_renderer.width(), g_renderer.height(),
                          g_cfg, g_uiState, g_urlDraft, g_passcodeDraft);
        }
    } else {
        std::vector<tv::viewer::TileDrawItem> tiles;
        tiles.reserve(g_wsLayout.tiles.size());
        for (const auto& t : g_wsLayout.tiles) {
            tv::viewer::TileDrawItem item{};
            item.destRect = t.viewportRect;
            item.rotation = t.rotation;
            item.displayId = t.displayId;
            item.label = t.name;
            item.connected = g_mgr.getLatestFrame(t.displayId, item.frame);
            tiles.push_back(std::move(item));
        }
        g_renderer.drawVideoTiles(tiles);
        g_renderer.beginOverlay();

        // Draw remote cursor overlay (zero double cursor: hidden if embeddedInVideo or Desktop mode local mouse)
        const auto cur = g_mgr.cursorSnapshot();
        if (cur.valid && cur.visible && cur.insideDisplay && !cur.embeddedInVideo &&
            g_uiState.opMode != tv::input::OpMode::DesktopNative) {
            const auto pt = tv::layout::displayToViewport(g_wsLayout, cur.displayId, cur.u, cur.v);
            if (pt.valid) {
                tv::viewer::CursorOverlay co{true, pt.x, pt.y,
                    static_cast<float>(cur.hotX), static_cast<float>(cur.hotY), cur.shape};
                g_renderer.drawCursor(co);
            }
        } else if (g_uiState.opMode == tv::input::OpMode::TeamViewerTouch && g_touch.cursorInitialized) {
            tv::viewer::CursorOverlay co{true, g_touch.cursorVx, g_touch.cursorVy, 0, 0, "default"};
            g_renderer.drawCursor(co);
        }

        g_uiState.diag = g_mgr.diagnostics(g_renderer.renderedFps());
        g_ui.drawSessionOverlay(g_renderer.d2dContext(), g_renderer.dwriteFactory(),
                                g_renderer.width(), g_renderer.height(), g_cfg, g_uiState);
    }
    g_renderer.endFrame(true);
}

int renderScreenshotsCli(const std::wstring& outDir) {
    CreateDirectoryW(outDir.c_str(), nullptr);
    tv::viewer::D3DRenderer off;
    if (!off.initOffscreenWarp(1280, 720)) return 2;

    tv::viewer::ViewerConfig demoCfg;
    demoCfg.language = "zh-TW";
    demoCfg.hosts = {
        {"Workstation-RTX4090", "https://workstation.tailnet.ts.net:7443", true},
        {"Office-PC (LAN Direct)", "http://192.168.1.50:17582", false},
    };
    tv::viewer::ViewerUi ui;
    tv::viewer::ViewerUiState st;
    st.updateStatus.checked = true;

    // 1. Home screen (Traditional Chinese)
    off.beginFrame();
    off.beginOverlay();
    ui.drawHome(off.d2dContext(), off.dwriteFactory(), 1280, 720, demoCfg, st,
                "https://workstation.tailnet.ts.net:7443", "");
    off.endFrame(false);
    off.saveBackBufferPng(outDir + L"\\home_zhtw.png");

    // 2. 32:9 Dual-Display Workspace & Dockable Floating Toolbar
    st.inSession = true;
    st.opMode = tv::input::OpMode::RdpTouch;
    st.viewMode = tv::layout::ViewMode::All;
    st.arrangement = tv::layout::Arrangement::Horizontal;
    st.showHud = true;
    st.diag.networkPath = "Tailscale Direct";
    st.diag.videoCodec = "H.265";
    st.diag.decoderHw = true;
    st.diag.captureFps = 0.0;
    st.diag.encodeFps = 0.0;
    st.diag.decodeFps = 0.0;
    st.diag.renderFps = 0.0;
    st.diag.rttMs = 0.0;
    st.diag.estE2eMs = 0.0;
    off.beginFrame();
    off.beginOverlay();
    ui.drawDemoWorkspace(off.d2dContext(), off.dwriteFactory(), 1280, 720, demoCfg, st);
    off.endFrame(false);
    off.saveBackBufferPng(outDir + L"\\workspace_32x9_toolbar.png");

    return 0;
}

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_SIZE:
        g_renderer.resize(LOWORD(lp), HIWORD(lp));
        if (g_uiState.inSession) rebuildWorkspace();
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) {
            g_capture.onFocusLost();
            g_uiState.captureActive = false;
            g_mgr.releaseAllInputs();
        } else {
            g_capture.onFocusGained();
        }
        return 0;
    case WM_KILLFOCUS:
        g_capture.onFocusLost();
        g_uiState.captureActive = false;
        g_mgr.releaseAllInputs();
        return 0;
    case WM_CHAR:
        if (!g_uiState.inSession) {
            if (wp == 0x16) { // Ctrl+V paste
                const std::string pasted = readClipboardUtf8(hwnd);
                auto& dst = g_uiState.passcodePrompt ? g_passcodeDraft : g_urlDraft;
                dst.append(pasted);
            } else if (wp == '\r') {
                if (g_uiState.passcodePrompt) handleUiClick(hwnd, tv::viewer::UiButtonId::PasscodeSubmit, 0);
                else handleUiClick(hwnd, tv::viewer::UiButtonId::HomeConnect, 0);
            } else if (wp == '\b') {
                auto& dst = g_uiState.passcodePrompt ? g_passcodeDraft : g_urlDraft;
                if (!dst.empty()) dst.pop_back();
            } else if (wp >= 32 && wp < 127) {
                auto& dst = g_uiState.passcodePrompt ? g_passcodeDraft : g_urlDraft;
                dst.push_back(static_cast<char>(wp));
            }
            return 0;
        }
        break;
    case WM_IME_COMPOSITION:
        if (g_uiState.inSession && (lp & GCS_RESULTSTR)) {
            HIMC himc = ImmGetContext(hwnd);
            if (himc) {
                LONG bytes = ImmGetCompositionStringW(himc, GCS_RESULTSTR, nullptr, 0);
                if (bytes > 0) {
                    std::wstring w(static_cast<size_t>(bytes) / sizeof(wchar_t), L'\0');
                    ImmGetCompositionStringW(himc, GCS_RESULTSTR, w.data(), static_cast<DWORD>(bytes));
                    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
                    if (n > 0) {
                        std::string u8(static_cast<size_t>(n), '\0');
                        WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), u8.data(), n, nullptr, nullptr);
                        g_mgr.sendBinaryAll("input", tv::input::wire::encodeText(u8));
                    }
                }
                ImmReleaseContext(hwnd, himc);
            }
        }
        break;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYUP: {
        const bool down = (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN);
        if (down && wp == VK_F11) { toggleFullscreen(hwnd); return 0; }
        if (down && g_uiState.inSession && wp == VK_END &&
            (GetKeyState(VK_CONTROL) & 0x8000) && (GetKeyState(VK_MENU) & 0x8000)) {
            g_mgr.sendTextAll("sas"); // Safe Ctrl+Alt+Del alternative
            return 0;
        }
        if (g_uiState.inSession) {
            const bool repeat = (lp & (1L << 30)) != 0;
            const std::string code = vkToDomCode(static_cast<UINT>(wp), lp);
            if (!code.empty()) {
                g_mgr.sendBinaryAll("input", tv::input::wire::encodeKey(down, currentMods(), repeat, code));
            }
            return 0;
        }
        break;
    }
    case WM_MOUSEMOVE:
        if (g_uiState.inSession) {
            const float mx = static_cast<float>(GET_X_LPARAM(lp));
            const float my = static_cast<float>(GET_Y_LPARAM(lp));
            const auto hit = tv::layout::viewportToDisplay(g_wsLayout, mx, my);
            if (hit.found) {
                g_mgr.sendBinary(hit.displayId, "mouse",
                    tv::input::wire::encodeMouseMove(currentMods(), hit.u, hit.v, g_ptrSeq++));
            }
        }
        return 0;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_XBUTTONDOWN: {
        const float mx = static_cast<float>(GET_X_LPARAM(lp));
        const float my = static_cast<float>(GET_Y_LPARAM(lp));
        int param = 0;
        const auto btnId = g_ui.hitTest(mx, my, param);
        if (btnId != tv::viewer::UiButtonId::None) {
            handleUiClick(hwnd, btnId, param);
            return 0;
        }
        if (g_uiState.inSession) {
            const uint8_t btn = (msg == WM_LBUTTONDOWN) ? 0 :
                                (msg == WM_MBUTTONDOWN) ? 1 :
                                (msg == WM_RBUTTONDOWN) ? 2 :
                                (GET_XBUTTON_WPARAM(wp) == XBUTTON1 ? 3 : 4);
            const auto hit = tv::layout::viewportToDisplay(g_wsLayout, mx, my);
            if (hit.found) {
                g_draggingButton[btn] = true;
                g_dragOriginDisplay[btn] = hit.displayId;
                g_mgr.sendBinary(hit.displayId, "input",
                    tv::input::wire::encodeMouseButton(true, currentMods(), btn, hit.u, hit.v, g_ptrSeq++));
            }
        }
        return 0;
    }
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
    case WM_MBUTTONUP:
    case WM_XBUTTONUP:
        if (g_uiState.inSession) {
            const uint8_t btn = (msg == WM_LBUTTONUP) ? 0 :
                                (msg == WM_MBUTTONUP) ? 1 :
                                (msg == WM_RBUTTONUP) ? 2 :
                                (GET_XBUTTON_WPARAM(wp) == XBUTTON1 ? 3 : 4);
            const float mx = static_cast<float>(GET_X_LPARAM(lp));
            const float my = static_cast<float>(GET_Y_LPARAM(lp));
            const auto hit = tv::layout::viewportToDisplay(g_wsLayout, mx, my);
            if (g_draggingButton[btn] && hit.found && hit.displayId != g_dragOriginDisplay[btn]) {
                g_mgr.sendBinary(g_dragOriginDisplay[btn], "input",
                    tv::input::wire::encodeButtonUpNoWarp(currentMods(), btn));
            } else if (hit.found) {
                g_mgr.sendBinary(hit.displayId, "input",
                    tv::input::wire::encodeMouseButton(false, currentMods(), btn, hit.u, hit.v, g_ptrSeq++));
            }
            g_draggingButton[btn] = false;
            g_dragOriginDisplay[btn].clear();
        }
        return 0;
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
        if (g_uiState.inSession) {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &pt);
            const auto hit = tv::layout::viewportToDisplay(g_wsLayout, static_cast<float>(pt.x), static_cast<float>(pt.y));
            const float delta = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wp));
            if (hit.found) {
                const float dx = (msg == WM_MOUSEHWHEEL) ? delta : 0.0f;
                const float dy = (msg == WM_MOUSEWHEEL) ? -delta : 0.0f;
                g_mgr.sendBinary(hit.displayId, "input",
                    tv::input::wire::encodeWheel(currentMods(), true, hit.u, hit.v, dx, dy));
            }
        }
        return 0;
    case WM_POINTERDOWN:
    case WM_POINTERUPDATE:
    case WM_POINTERUP:
        if (g_uiState.inSession) {
            const UINT32 pid = GET_POINTERID_WPARAM(wp);
            POINTER_INFO pi{};
            if (GetPointerInfo(pid, &pi) && pi.pointerType == PT_TOUCH) {
                POINT pt = pi.ptPixelLocation;
                ScreenToClient(hwnd, &pt);
                const tv::input::TouchPoint tp{static_cast<int32_t>(pid), static_cast<float>(pt.x), static_cast<float>(pt.y)};
                const uint64_t now = GetTickCount64();
                if (msg == WM_POINTERDOWN) {
                    int param = 0;
                    const auto id = g_ui.hitTest(tp.x, tp.y, param);
                    if (id != tv::viewer::UiButtonId::None) {
                        handleUiClick(hwnd, id, param);
                        return 0;
                    }
                    dispatchTouchActions(g_touch.onDown(g_wsLayout, static_cast<float>(g_renderer.width()),
                                                        static_cast<float>(g_renderer.height()), tp, now));
                } else if (msg == WM_POINTERUPDATE) {
                    dispatchTouchActions(g_touch.onMove(g_wsLayout, static_cast<float>(g_renderer.width()),
                                                        static_cast<float>(g_renderer.height()), tp, now));
                } else {
                    dispatchTouchActions(g_touch.onUp(g_wsLayout, tp, now));
                }
                return 0;
            }
        }
        break;
    case WM_DESTROY:
        if (g_kbdHook) { UnhookWindowsHookEx(g_kbdHook); g_kbdHook = nullptr; }
        g_mgr.disconnect();
        g_audio.shutdown();
        g_renderer.shutdown();
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int nCmdShow) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc >= 3 && std::wstring(argv[1]) == L"--render-screenshots") {
        const int rc = renderScreenshotsCli(argv[2]);
        LocalFree(argv);
        CoUninitialize();
        return rc;
    }
    if (argv) LocalFree(argv);

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = wndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);

    const std::wstring title = L"TailRemote_Extend Native Viewer " + tv::viewer::utf8ToWide(TAILREMOTE_FULL_VERSION);
    g_hwnd = CreateWindowExW(0, kClassName, title.c_str(),
                             WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1280, 760,
                             nullptr, nullptr, hInst, nullptr);
    if (!g_hwnd) {
        CoUninitialize();
        return 1;
    }

    loadViewerConfig();
    g_renderer.init(g_hwnd, 1280, 760);
    g_mgr.setD3DDevice(g_renderer.device());
    g_audio.init();
    g_mgr.setAudioPlayer(&g_audio);

    g_kbdHook = SetWindowsHookExW(WH_KEYBOARD_LL, lowLevelKeyboardProc, hInst, 0);
    ShowWindow(g_hwnd, nCmdShow);
    UpdateWindow(g_hwnd);

    MSG msg{};
    bool running = true;
    while (running) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { running = false; break; }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!running) break;
        if (g_uiState.inSession) {
            dispatchTouchActions(g_touch.tickTimers(g_wsLayout, GetTickCount64()));
        }
        {
            std::lock_guard lock(g_stateMutex);
            renderFrame();
        }
        Sleep(4);
    }

    CoUninitialize();
    return static_cast<int>(msg.wParam);
}
