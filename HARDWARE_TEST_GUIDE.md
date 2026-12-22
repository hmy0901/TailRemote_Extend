# TailRemote_Extend v0.2.0-alpha.1 Real-Hardware Test Guide

Use this checklist on your physical Windows 10/11 PC and Android tablet/phone (e.g., Samsung Galaxy Tab S9 / S25 Ultra) to verify native rewrite features that cannot be tested on headless Debian/CI runners.

## 1. Environment & In-Place Upgrade Check
- **Windows Host**: Install `TailRemote_Extend-0.2.0-alpha.1-windows-x64-setup.exe` (or extract portable zip). Record OS build, CPU, GPU driver, monitor resolution/Hz/DPI, MttVDD version.
- **Windows Native Viewer**: Extract `TailRemote_Extend-0.2.0-alpha.1-windows-viewer-x64.zip` and run `TailRemoteViewer.exe` standalone (no WebView2 Runtime required!).
- **Android Native App**: Install `TailRemote_Extend-0.2.0-alpha.1-android-release.apk` directly OVER `v0.1.0-beta.2` (`versionCode=10002 -> 20001`, same package ID & permanent signing key). Confirm saved host history & preferences are preserved.

## 2. Native UI & Discoverability (P0)
- [ ] **Android Home**: Clean native dark screen (no browser chrome), bilingual (`繁中 / EN`), Favorites & Recent Hosts, `開啟 Tailscale`, `硬體解碼診斷`, Stable / Beta update channel toggle.
- [ ] **Android Viewer Floating Toolbar**: Collapsible (`▴` / `≡ 工具列`), dockable top/bottom (`↑` / `↓`), 1-tap visible buttons for:
  - `主螢幕` / `延伸` / `指定` / `全部` / `+VDD`
  - `RDP` / `TeamViewer`
  - `32:9` / `垂直` / `拓撲`
  - `−` / `%` / `+` / `適應` / `1:1` / `平移`
  - `Auto/30/60/90/120FPS`, `低延遲/平衡/畫質`, `HUD`, `鍵盤`, `全螢幕`, `斷線`
- [ ] **Windows Native Viewer**: Same clean native Direct2D dark UI, URL input with `Ctrl+V` paste, passcode dialog for LAN Direct, collapsible/dockable toolbar, `F11` fullscreen.

## 3. RDP & TeamViewer Touch Modes (P0)
- [ ] **RDP Mode (Absolute)**:
  - Tap directly on desktop icons/buttons -> cursor jumps to touch point and left-clicks.
  - Long-press (~350 ms) -> opens context menu (right-click) at touch location.
  - Single-finger drag -> moves/selects/drags window directly.
- [ ] **TeamViewer Mode (Relative Trackpad)**:
  - Drag anywhere on screen -> cursor moves relatively by distance & direction.
  - Lift finger and touch a completely different corner -> cursor MUST NOT jump.
  - Single tap -> left-click at current cursor location.
  - Long-press -> right-click at current cursor location.
  - Double-tap-and-hold-drag -> drags window/selection at current cursor.
- [ ] **Common Multi-Touch & Mode Switch**:
  - Switch `RDP` <-> `TeamViewer` mid-session without reconnecting.
  - 2-finger slide scrolls; 2-finger pinch zooms smoothly between 25%–400%; 3-finger slide (or `平移` lock) pans.
- [ ] **S Pen & DeX (Android)**: S Pen hover moves cursor; barrel button right-clicks; DeX window resize keeps WebRTC session live without reconnect.
- [ ] **Windows Native Desktop Input**: Mouse L/R/M/side buttons, wheel, hover, drag, IME Chinese composition (no duplicate/dropped chars), `捕捉` (`WH_KEYBOARD_LL`) + `Ctrl+Alt+Pause` release, `Ctrl+Alt+End` -> SAS, Alt-Tab away releases all held keys.

## 4. Multi-Display Stitching & Zoom (P0)
- [ ] Auto-extend creates/reuses genuine Windows extended virtual display without altering physical monitor resolution/DPI.
- [ ] Drag a Windows window from Primary onto Extended display and release cleanly (no stuck button!).
- [ ] Switch `主螢幕` / `延伸` / `指定` / `全部` -> virtual monitor stays attached and window layout is unchanged.
- [ ] `32:9` horizontal mode renders dual 1920×1080 as 3840×1080 side-by-side; test `垂直` (1920×2160) and `拓撲` (negative-coord / mixed-DPI / rotated monitors).
- [ ] Zoom `25%–400%`, `適應`, and `1:1` -> confirm Windows Display Settings resolution/DPI NEVER change.

## 5. Cursor Sync, FPS & Latency Benchmarks (P0)
- [ ] Move Windows physical mouse on a static screen -> cursor tracks smoothly independent of video FPS, zero double cursor, accurate shape (`arrow`, `text`, `crosshair`, `wait`).
- [ ] Record real Diagnostics HUD values on **LAN Direct** vs **Tailscale Direct** vs **DERP**:
  - Codec (`H.265` / `H.264`) and HW decoder status
  - `Cap / Enc / Dec / Ren FPS` (target: stable 60 FPS on motion; test 90/120 FPS where supported)
  - `RTT (ms)` (via `0x18` ping) vs `Est E2E (ms)` (target: ≤ 35 ms LAN, stretch ≤ 20 ms)
  - Drops / NACK / Bitrate / Host RAM / Android PSS

## 6. Auto-Update Channel Safety (P1)
- [ ] On **Stable** channel, `v0.2.0-alpha.1` is NOT offered.
- [ ] On **Beta / Alpha** channel, `v0.1.0-beta.2` detects `v0.2.0-alpha.1`, verifies ECDSA P-256 + SHA-256 signatures, and updates cleanly.
