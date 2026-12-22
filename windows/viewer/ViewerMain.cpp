// TailRemote_Extend Lightweight Native Windows Viewer (Win32 + C++20 + System WebView2).
// Zero Electron, zero Flutter, zero forced host startup.

#include "ViewerConfig.h"
#include "ViewerHooks.h"
#include "ViewerUpdater.h"
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <wrl.h>
#include <algorithm>
#include <string>

#ifdef TAILREMOTE_HAVE_WEBVIEW2
#include <WebView2.h>
#endif

#ifndef TAILREMOTE_FULL_VERSION
#define TAILREMOTE_FULL_VERSION "0.1.0-beta.2"
#endif

namespace {

constexpr wchar_t kClassName[] = L"TailRemoteExtendViewerWnd";
constexpr int kBarHeight = 38;
constexpr int kIdUrlEdit = 101;
constexpr int kIdConnectBtn = 102;
constexpr int kIdFullscreenBtn = 103;
constexpr int kIdCaptureBtn = 104;
constexpr int kIdUpdateBtn = 105;

HWND g_hwnd = nullptr;
HWND g_urlEdit = nullptr;
HWND g_captureBtn = nullptr;
bool g_fullscreen = false;
WINDOWPLACEMENT g_prevPlacement{sizeof(g_prevPlacement)};
HHOOK g_kbdHook = nullptr;
tv::viewer::ViewerConfig g_config;
tv::viewer::CaptureHookState g_capture;
std::string g_activeOriginKey;

#ifdef TAILREMOTE_HAVE_WEBVIEW2
Microsoft::WRL::ComPtr<ICoreWebView2Controller> g_controller;
Microsoft::WRL::ComPtr<ICoreWebView2> g_webview;
#endif

std::string getEditUtf8(HWND edit) {
    int len = GetWindowTextLengthW(edit);
    if (len <= 0) return {};
    std::wstring w(static_cast<size_t>(len), L'\0');
    GetWindowTextW(edit, w.data(), len + 1);
    int bytes = WideCharToMultiByte(CP_UTF8, 0, w.data(), len, nullptr, 0, nullptr, nullptr);
    if (bytes <= 0) return {};
    std::string out(static_cast<size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), len, out.data(), bytes, nullptr, nullptr);
    return out;
}

void updateLayout(HWND hwnd) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    const int topBar = g_fullscreen ? 0 : kBarHeight;
    if (!g_fullscreen) {
        int btnW = 86;
        int x = rc.right - btnW * 4 - 24;
        MoveWindow(g_urlEdit, 8, 7, std::max(120, x - 14), 24, TRUE);
        MoveWindow(GetDlgItem(hwnd, kIdConnectBtn), x, 6, btnW - 4, 26, TRUE);
        MoveWindow(GetDlgItem(hwnd, kIdCaptureBtn), x + btnW, 6, btnW - 4, 26, TRUE);
        MoveWindow(GetDlgItem(hwnd, kIdFullscreenBtn), x + btnW * 2, 6, btnW - 4, 26, TRUE);
        MoveWindow(GetDlgItem(hwnd, kIdUpdateBtn), x + btnW * 3, 6, btnW - 4, 26, TRUE);
    }
    const int vis = g_fullscreen ? SW_HIDE : SW_SHOW;
    ShowWindow(g_urlEdit, vis);
    ShowWindow(GetDlgItem(hwnd, kIdConnectBtn), vis);
    ShowWindow(GetDlgItem(hwnd, kIdCaptureBtn), vis);
    ShowWindow(GetDlgItem(hwnd, kIdFullscreenBtn), vis);
    ShowWindow(GetDlgItem(hwnd, kIdUpdateBtn), vis);

#ifdef TAILREMOTE_HAVE_WEBVIEW2
    if (g_controller) {
        RECT bounds{0, topBar, rc.right, rc.bottom};
        g_controller->put_Bounds(bounds);
    }
#endif
}

void toggleFullscreen(HWND hwnd) {
    g_fullscreen = !g_fullscreen;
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
    updateLayout(hwnd);
}

void setCaptureState(bool active) {
    g_capture.releaseHotkey = tv::viewer::parseReleaseHotkey(g_config.releaseCaptureHotkey);
    g_capture.setCapture(active);
    if (g_captureBtn) {
        SetWindowTextW(g_captureBtn, g_capture.captureActive ? L"Capture: ON" : L"Capture");
    }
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
            if (g_captureBtn) SetWindowTextW(g_captureBtn, L"Capture");
#ifdef TAILREMOTE_HAVE_WEBVIEW2
            if (g_webview) g_webview->PostWebMessageAsJson(L"{\"type\":\"capture-released\"}");
#endif
            return 1;
        }
        if (action == tv::viewer::InterceptAction::ForwardToRemote) {
#ifdef TAILREMOTE_HAVE_WEBVIEW2
            if (g_webview) {
                wchar_t msg[128]{};
                wsprintfW(msg, L"{\"type\":\"native-key\",\"vk\":%u,\"down\":%s}",
                          static_cast<unsigned>(kb->vkCode), isDown ? L"true" : L"false");
                g_webview->PostWebMessageAsJson(msg);
            }
#endif
            return 1;
        }
    }
    return CallNextHookEx(g_kbdHook, nCode, wParam, lParam);
}

void navigateToHost(HWND hwnd) {
    const std::string raw = getEditUtf8(g_urlEdit);
    const auto parsed = tv::viewer::parseViewerUrl(raw, g_config.allowPrivateLanHttps);
    if (!parsed.valid) {
        MessageBoxW(hwnd,
            L"Enter a valid HTTPS Tailscale (*.ts.net / 100.64.x.x / fd7a:115c:a1e0::) or private LAN HTTPS address.\nPlaintext HTTP and file:// URLs are blocked.",
            L"TailRemote_Extend Viewer", MB_OK | MB_ICONWARNING);
        return;
    }
    g_activeOriginKey = parsed.originKey;
    g_config.addOrTouchHost(parsed.originKey + parsed.path);
#ifdef TAILREMOTE_HAVE_WEBVIEW2
    if (g_webview) {
        const std::wstring wurl = tv::viewer::utf8ToWide(parsed.originKey + parsed.path);
        g_webview->Navigate(wurl.c_str());
    }
#endif
}

void checkForUpdatesUi(HWND hwnd) {
    const std::wstring msg =
        L"TailRemote_Extend Viewer uses ECDSA P-256 signed GitHub Releases (hmy0901/TailRemote_Extend).\n\nCurrent version: " +
        tv::viewer::utf8ToWide(TAILREMOTE_FULL_VERSION) +
        L"\nChannel: Beta (configurable in viewer config)\n\nClick OK to open the Releases page in your default browser.";
    MessageBoxW(hwnd, msg.c_str(), L"TailRemote_Extend Viewer Updates", MB_OK | MB_ICONINFORMATION);
    ShellExecuteW(hwnd, L"open", L"https://github.com/hmy0901/TailRemote_Extend/releases", nullptr, nullptr, SW_SHOWNORMAL);
}

#ifdef TAILREMOTE_HAVE_WEBVIEW2
void initWebView2(HWND hwnd) {
    HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
        nullptr, nullptr, nullptr,
        Microsoft::WRL::Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [hwnd](HRESULT res, ICoreWebView2Environment* env) -> HRESULT {
                if (FAILED(res) || !env) {
                    const int choice = MessageBoxW(hwnd,
                        L"Microsoft Edge WebView2 Runtime is required to run TailRemote_Extend Native Viewer.\n\nOpen the official Microsoft Evergreen Runtime download page?",
                        L"WebView2 Runtime Missing", MB_YESNO | MB_ICONWARNING);
                    if (choice == IDYES) {
                        ShellExecuteW(hwnd, L"open",
                            L"https://developer.microsoft.com/en-us/microsoft-edge/webview2/",
                            nullptr, nullptr, SW_SHOWNORMAL);
                    }
                    return res;
                }
                return env->CreateCoreWebView2Controller(
                    hwnd,
                    Microsoft::WRL::Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                        [hwnd](HRESULT ctrlRes, ICoreWebView2Controller* controller) -> HRESULT {
                            if (FAILED(ctrlRes) || !controller) return ctrlRes;
                            g_controller = controller;
                            g_controller->get_CoreWebView2(&g_webview);
                            if (g_webview) {
                                Microsoft::WRL::ComPtr<ICoreWebView2Settings> settings;
                                if (SUCCEEDED(g_webview->get_Settings(&settings)) && settings) {
                                    settings->put_AreDefaultContextMenusEnabled(FALSE);
                                    settings->put_IsStatusBarEnabled(FALSE);
                                    settings->put_IsZoomControlEnabled(FALSE);
                                }
                                g_webview->AddScriptToExecuteOnDocumentCreated(
                                    L"window.__trNativeBridge={setCapture:function(v){window.chrome&&window.chrome.webview&&window.chrome.webview.postMessage(JSON.stringify({type:'set-capture',active:!!v}));}};",
                                    nullptr);
                                g_webview->add_WebMessageReceived(
                                    Microsoft::WRL::Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                                        [](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                                            LPWSTR raw = nullptr;
                                            if (SUCCEEDED(args->TryGetWebMessageAsString(&raw)) && raw) {
                                                const std::wstring msg(raw);
                                                CoTaskMemFree(raw);
                                                if (msg.find(L"\"set-capture\"") != std::wstring::npos) {
                                                    const bool active = msg.find(L"\"active\":true") != std::wstring::npos;
                                                    setCaptureState(active);
                                                }
                                            }
                                            return S_OK;
                                        }).Get(),
                                    nullptr);
                                g_webview->add_NavigationStarting(
                                    Microsoft::WRL::Callback<ICoreWebView2NavigationStartingEventHandler>(
                                        [](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
                                            LPWSTR uri = nullptr;
                                            args->get_Uri(&uri);
                                            if (uri) {
                                                int bytes = WideCharToMultiByte(CP_UTF8, 0, uri, -1, nullptr, 0, nullptr, nullptr);
                                                std::string s(bytes > 0 ? static_cast<size_t>(bytes - 1) : 0, '\0');
                                                if (bytes > 1) WideCharToMultiByte(CP_UTF8, 0, uri, -1, s.data(), bytes, nullptr, nullptr);
                                                CoTaskMemFree(uri);
                                                if (!g_activeOriginKey.empty() &&
                                                    !tv::viewer::isSameOriginUrl(s, g_activeOriginKey, g_config.allowPrivateLanHttps)) {
                                                    args->put_Cancel(TRUE);
                                                }
                                            }
                                            return S_OK;
                                        }).Get(),
                                    nullptr);
                            }
                            updateLayout(hwnd);
                            return S_OK;
                        }).Get());
            }).Get());
    if (FAILED(hr)) {
        MessageBoxW(hwnd,
            L"Could not initialize WebView2 Runtime. Install Microsoft Edge WebView2 Evergreen Runtime and retry.",
            L"TailRemote_Extend Viewer", MB_OK | MB_ICONERROR);
    }
}
#endif

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        g_urlEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"https://",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 8, 7, 400, 24, hwnd,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdUrlEdit)), nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"Connect", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            420, 6, 80, 26, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdConnectBtn)), nullptr, nullptr);
        g_captureBtn = CreateWindowW(L"BUTTON", L"Capture", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            504, 6, 80, 26, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdCaptureBtn)), nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"Full (F11)", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            588, 6, 80, 26, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdFullscreenBtn)), nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"Updates", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            672, 6, 80, 26, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdUpdateBtn)), nullptr, nullptr);
        updateLayout(hwnd);
#ifdef TAILREMOTE_HAVE_WEBVIEW2
        initWebView2(hwnd);
#endif
        return 0;
    case WM_SIZE:
        updateLayout(hwnd);
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) {
            g_capture.onFocusLost();
            if (g_captureBtn) SetWindowTextW(g_captureBtn, L"Capture");
        } else {
            g_capture.onFocusGained();
        }
        return 0;
    case WM_KILLFOCUS:
        g_capture.onFocusLost();
        if (g_captureBtn) SetWindowTextW(g_captureBtn, L"Capture");
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_F11) { toggleFullscreen(hwnd); return 0; }
        break;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case kIdConnectBtn: navigateToHost(hwnd); return 0;
        case kIdCaptureBtn: setCaptureState(!g_capture.captureActive); return 0;
        case kIdFullscreenBtn: toggleFullscreen(hwnd); return 0;
        case kIdUpdateBtn: checkForUpdatesUi(hwnd); return 0;
        default: break;
        }
        break;
    case WM_DESTROY:
        if (g_kbdHook) { UnhookWindowsHookEx(g_kbdHook); g_kbdHook = nullptr; }
        g_capture.onFocusLost();
#ifdef TAILREMOTE_HAVE_WEBVIEW2
        g_webview.Reset();
        if (g_controller) { g_controller->Close(); g_controller.Reset(); }
#endif
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int nCmdShow) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = wndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);

    const std::wstring title = L"TailRemote_Extend Viewer " + tv::viewer::utf8ToWide(TAILREMOTE_FULL_VERSION);
    g_hwnd = CreateWindowExW(
        0, kClassName, title.c_str(),
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1280, 760,
        nullptr, nullptr, hInst, nullptr);
    if (!g_hwnd) return 1;

    g_kbdHook = SetWindowsHookExW(WH_KEYBOARD_LL, lowLevelKeyboardProc, hInst, 0);
    ShowWindow(g_hwnd, nCmdShow);
    UpdateWindow(g_hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    CoUninitialize();
    return static_cast<int>(msg.wParam);
}
