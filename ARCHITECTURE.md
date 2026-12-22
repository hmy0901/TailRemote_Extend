# TailRemote_Extend v0.2.0-alpha.1 Architecture (`rewrite/native`)

TailRemote_Extend is a fork of [LewisOrton/tailremote](https://github.com/LewisOrton/tailremote) licensed under **AGPL-3.0**.

Starting in **v0.2.0-alpha.1** (`rewrite/native`), **both Windows Viewer (`TailRemoteViewer.exe`) and Android App (`com.hmy0901.tailremote.extend`) are true native applications with ZERO WebView / WebView2 / Chromium / Electron dependencies**, while preserving the mature Windows Host (virtual display driver ownership, WGC/DXGI capture, Media Foundation hardware encoder, TailRTC server, Tailscale Serve & LAN Direct auth, ECDSA P-256 updater).

```
┌──────────────────────────────────────────────────────────────────────┐
│                     Windows Host (TailRemote.exe)                    │
│  MttVDD Ownership │ WGC/DXGI Capture │ MF HW Enc (H.265/H.264)      │
│  TailRTC Server (mbedtls_srv) │ 120 Hz Cursor (0x17) │ Ping (0x18)  │
│  Tailscale Serve HTTPS (:7443) │ LAN Direct HTTP + Passcode CSRF     │
└──────────────────────────┬──────────────────────────┬────────────────┘
                           │ WebRTC UDP (SRTP/SCTP)   │
            ┌──────────────┴──────────────┐    ┌──────┴─────────────────────┐
            │   Native Windows Viewer     │    │    Native Android App       │
            │   TailRemoteViewer.exe      │    │ com.hmy0901.tailremote...   │
            ├─────────────────────────────┤    ├────────────────────────────┤
            │ • Pure Win32 + C++20        │    │ • Pure Kotlin (NO WebView) │
            │ • tailrtc_client (C11)      │    │ • libwebrtc (MediaCodec HW)│
            │ • MF D3D11VA/DXVA HW Decode │    │ • Shared EglBase GLES 3.0  │
            │ • D3D11 NV12→RGB Compositor │    │ • MultiDisplayGlView       │
            │ • Direct2D/DWrite UI (zh/en)│    │ • Native Floating Toolbar  │
            │ • WASAPI/MF Opus Audio      │    │ • Opus (JavaAudioDevice)   │
            │ • WM_IME_COMPOSITION → 0x07 │    │ • S Pen / DeX / Keys / IME │
            │ • WH_KEYBOARD_LL Capture    │    │ • Permanent Signed APK     │
            │ • CNG ECDSA P-256 Updater   │    │ • ECDSA P-256 AppUpdater   │
            └─────────────────────────────┘    └────────────────────────────┘
```

## 1. Shared Native Client Core (`shared/` + `tailrtc/`)
- **`shared/WorkspaceLayout.h`** (header-only C++20, `-fno-exceptions -fno-rtti`):
  - Display selection modes: `Primary`, `Extended` (prefers owned VDD), `Single`, `All`.
  - Arrangements: `Horizontal` (e.g., 2× 1920×1080 → exact `3840×1080` / `32:9`), `Vertical` (`1920×2160`), `Actual` (true Windows `(x, y)` desktop topology supporting negative coordinates, mixed DPI, and 0°/90°/180°/270° rotation), and `Custom`.
  - Viewport transforms: `Fit`, `Actual1to1` (1:1 pixels), `Free` (25%–400%), `zoomAtPoint`, `viewportToDisplay`, `displayToViewport`, and `followCursorPan`. Never mutates Windows display resolution or DPI.
- **`shared/InputModes.h`** (header-only C++20, `-fno-exceptions -fno-rtti`):
  - **RDP Touch (Absolute)**: tap = LMB at point, 350 ms long-press = RMB at point, direct 1-finger drag = LMB hold+move (cross-display release emits `0x09` `buttonUpNoWarp` on drag-origin session).
  - **TeamViewer Touch (Relative)**: relative swipe with configurable sensitivity (`0.3–3.0`) & acceleration, zero jump on lift/re-touch, tap = LMB at cursor, long-press = RMB at cursor, double-tap-and-hold = drag, `followCursor` auto-pan.
  - **Common Multi-Touch**: 2-finger slide = scroll (`0x04`), 2-finger pinch = focal-point zoom (`25%–400%`), 3-finger slide (or Pan Lock) = independent viewport pan.
  - Binary wire encoders for `0x01`–`0x09` and `0x18` (latency ping).
- **`shared/CursorProtocol.h`**:
  - Binary opcode `0x17` (12 bytes): video-FPS-independent Windows cursor position, visibility, inside-display flag, embedded flag, hotspot, and sequence.
  - Binary opcode `0x18` (9B request / 17B response): client monotonic µs echoed by Host (`Session::onDataChannelMessageCb`) with Host QPC monotonic µs for honest RTT telemetry distinct from pipeline E2E estimates.
- **`tailrtc_client` (`tailrtc/include/tailrtc_client.h`, `src/tailrtc_client.c`, `src/rtp_depacketizer.c`)**:
  - Pure C11 WebRTC Offerer linking full `mbedtls.lib` (Windows) or OpenSSL 3 (Linux/macOS) — never `TAILRTC_DTLS_SERVER_ONLY`.
  - Keeps existing `tailrtc` server target size-optimized (`mbedtls_srv.lib`) for `TailRemote.exe`.
  - Implements ICE/STUN, DTLS 1.2 client with strict SHA-256 fingerprint verification, SRTP unprotect, SCTP client + DCEP `"input"` (stream 0, reliable ordered) and `"mouse"` (stream 2, unordered, `maxRetransmits=0`), RFC 6184 H.264 (`Single`/`STAP-A`/`FU-A`), RFC 7798 H.265 (`Single`/`AP`/`FU`), parameter-set caching (`VPS`/`SPS`/`PPS`), reorder buffer (25 ms max wait), RTCP Generic NACK / RFC 4588 RTX OSN stripping, PLI, and RR.

## 2. Native Windows Viewer (`windows/viewer/`)
- **Zero WebView2**: `dumpbin /dependents TailRemoteViewer.exe` verified in Windows CI.
- **Decoding (`VideoDecoder.h/.cpp`)**: Media Foundation hardware MFT (`MFT_ENUM_FLAG_HARDWARE`) bound to renderer's `ID3D11Device` via `IMFDXGIDeviceManager` with `CODECAPI_AVLowLatencyMode = TRUE`, zero-copy GPU NV12 output, and automatic SW fallback.
- **Rendering (`D3DRenderer.h/.cpp`)**: DXGI Flip-Discard waitable swap chain (`SetMaximumFrameLatency(1)`, `ALLOW_TEARING`), HLSL BT.709 NV12→RGB shader, single-pass multi-display tile stitching with rotation & 25–400% zoom/pan, Direct2D/DirectWrite overlay, and 120 Hz independent vector cursor renderer (zero double cursor).
- **Audio (`AudioPlayer.h/.cpp`)**: Media Foundation Opus decoder → WASAPI shared-mode stereo 48 kHz float on the audio-owner stream only.
- **UI & Config (`ViewerUi.h/.cpp`, `ViewerMain.cpp`)**: Bilingual (`繁體中文`/`English`) Home screen (URL, favorites, history, passcode modal, update channel, auto-extend), collapsible/dockable floating toolbar, Diagnostics HUD (RTT vs Est. Pipeline E2E), persistent `%LOCALAPPDATA%\TailRemote_Extend\viewer.json`, `WM_IME_COMPOSITION`→`0x07`, `WM_POINTER*` touch, `WH_KEYBOARD_LL` foreground-gated capture hook (`Ctrl+Alt+Pause`), `Ctrl+Alt+End`→`"sas"`, `Ctrl+V` paste on Home screen, and `--render-screenshots <dir>` offscreen WARP PNG export.
- **Auto-Update (`ViewerUpdater.h/.cpp`)**: WinHTTP HTTPS-only GitHub Releases checker + Windows CNG `BCryptVerifySignature` ECDSA P-256 + SHA-256 + PowerShell `.bak` rollback.

## 3. Native Android App (`android/`)
- **Zero WebView**: `androidx.webkit:webkit` removed; Gradle task `verifyNoWebView` fails the build if `android.webkit.WebView`, `androidx.webkit`, or `JavascriptInterface` appears in `src/main`.
- **WebRTC (`NativeSessionManager.kt`)**: `io.github.webrtc-sdk:android:150.7871.10` with `DefaultVideoDecoderFactory(eglBase.eglBaseContext)` (HW `MediaCodec` H.265/H.264), `JavaAudioDeviceModule` (Opus), independent `PeerConnection` per display stream, hidden stream pausing (`paused: true/false`), `"input"`/`"mouse"` DataChannels, `0x18` ping loop, and Host stats polling.
- **GPU Compositor (`MultiDisplayGlView.kt`)**: `SurfaceView` + dedicated `EglBase.create(sharedEglBase.eglBaseContext, EglBase.CONFIG_PLAIN)` render thread synced to `Choreographer` VSync (60/90/120 Hz), zero-copy `VideoFrameDrawer` + `GlRectDrawer` multi-display tile rendering, rotation, 25–400% zoom/pan, and 120 Hz OpenGL ES cursor overlay.
- **Input (`NativeInputController.kt`, `AndroidKeyMapper.kt`)**: Exact Kotlin mirror of `shared/InputModes.h` plus S Pen (`TOOL_TYPE_STYLUS` hover/barrel), physical mouse/touchpad (`SOURCE_MOUSE`/`SOURCE_TOUCHPAD`), full `KeyEvent` → DOM `code` mapping, IME text forwarding (`0x07`), virtual keyboard + special shortcuts (`Esc`/`Tab`/`Win`/`Alt+Tab`/`Ctrl+Alt+Del (SAS)`/`剪貼簿`), and Samsung DeX freeform resizing (`configChanges` keeps sessions alive).
- **UI (`MainActivity.kt`, `ViewerActivity.kt`)**: Bilingual (`繁體中文`/`English`) native launcher with favorites/history/passcode modal/codec diag/updater, and immersive edge-to-edge viewer with collapsible/dockable floating toolbar exposing all core controls in 1 tap.

## 4. Security Boundaries
- **Tailscale HTTPS**: Strict TLS certificate validation (never bypassed), Tailscale Serve peer allowlist, Funnel forbidden.
- **LAN Direct HTTP**: Android `network_security_config.xml` allows cleartext transport ONLY so explicitly user-approved RFC 1918 LAN Direct hosts (`HostAllowlist.kt`) can perform passcode-authenticated signaling (`tr_direct` cookie + mandatory `Origin` header CSRF check). Tailscale (`*.ts.net`, `100.64.0.0/10`, `fd7a:115c:a1e0::/48`) and all non-LAN hosts strictly require HTTPS. Video, audio, and DataChannels are ALWAYS encrypted end-to-end with WebRTC DTLS-SRTP.
- **Auto-Update Signing**: ECDSA P-256 pinned public key (`SPKI SHA-256: 3090fe464fdf5e014660a2833c3b3137f13376f23f1ad083ea1ee00fc6d5ce87`), SHA-256 digest verification, Stable rejects prereleases/alpha, Beta accepts prereleases strictly newer than current.
- **Android Continuity**: Same `applicationId` (`com.hmy0901.tailremote.extend`) and permanent signing certificate (`56:13:EF:7C:...`), monotonic `versionCode = 20001`.
