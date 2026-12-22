# TailRemote_Extend v0.1.0-beta.2 Real-Hardware Test Guide

Use this checklist on your physical Windows 10/11 PC and Samsung Galaxy Tab S9 (or phone/desktop) to validate items that cannot be executed on the Debian build server.

## 1. Environment Recording
- Windows PC: OS build, CPU, GPU model + driver version, physical monitor resolution/Hz/DPI, MttVDD version.
- Android Device: Model (e.g., Galaxy Tab S9), Android / One UI version, System WebView version, DeX on/off, Wi-Fi band (5 GHz / 6 GHz).
- Connection path reported in Diagnostics panel: `LAN Direct` / `Tailscale Direct` / `DERP Relay (<region>)`.

## 2. Cursor Sync (P0)
- [ ] On initial connect (before touching tablet), move the **Windows physical mouse** around a completely static desktop -> tablet cursor moves immediately away from center and follows accurately.
- [ ] Move Windows mouse across **primary -> extended virtual display** -> single-display view hides ghost cursor when outside; All-Displays view moves one unified cursor seamlessly across the border.
- [ ] Verify cursor shape changes (`default`, `text` I-beam, `pointer` hand, `ew-resize` / `ns-resize` window edges).
- [ ] Test at 25%, 50%, 100%, 200%, 400% client zoom and after panning -> no offset or stuck cursor.
- [ ] Desktop Native Mode with physical mouse inside window -> verify NO double cursor.

## 3. Frame Rate & Latency (P0)
- [ ] Open **Stream -> Advanced Diagnostics** and record:
  - Capture backend (`DXGI` / `WGC` / `WGC_BRIDGE` / `GDI_SOFTWARE`).
  - Capture FPS / Encode FPS / Receive FPS / Decode FPS / Render FPS.
  - Network RTT vs Jitter Buffer ms vs Decode ms/f vs Encode ms/f.
- [ ] Play continuous motion (e.g., 60 fps scrolling / video / UFO test) with:
  - `Low Latency` + `60 FPS` (target: stable 60 FPS on LAN, low jitter buffer ~0–10ms).
  - `Low Latency` + `120 FPS` (if host display/VDD & GPU support 120 Hz).
  - `Balanced` vs `Quality` profiles.
- [ ] Stop motion on desktop -> confirm static backoff lowers idle FPS/bandwidth; move window again -> confirm instant recovery to target FPS.
- [ ] Compare `Tailscale Direct` vs `LAN Direct` and `Android APK` vs `Chrome/Edge`.

## 4. Operation Modes & Gestures (P1)
- [ ] **RDP Touch Mode**: tap = left click at point; long press = right click; single-finger drag = move/drag; double tap = double click; S Pen hover & barrel button.
- [ ] **TeamViewer Relative Mode**: swipe moves cursor relatively; lift & touch elsewhere does NOT jump cursor; double-tap-and-hold drags; adjust Relative Speed (0.8×–2.4×) and Follow Cursor.
- [ ] **Desktop Native Mode**: physical mouse hover/left/right/middle/X1/X2/wheel; keyboard repeat & chords (`Ctrl+C/V`, `Alt+Tab`, `Win+D`); Chinese IME typing (no double/dropped characters); capture mode toggle + release hotkey (`Ctrl+Alt+Pause`); focus loss releases all held keys.
- [ ] **Common Gestures**: 2-finger parallel slide = scroll; 2-finger pinch = client-side zoom (confirm Windows Display Settings resolution/DPI unchanged!); floating toolbar drag, resize (`S/M/L`), hide/show.

## 5. Multi-Display & Windows Native Viewer (P1)
- [ ] Auto-Extend on Connect creates extended virtual monitor without altering physical monitor resolution/DPI.
- [ ] Dual 1920×1080 horizontal All-Displays workspace renders as 3840×1080 (32:9); test vertical, actual negative-coord, and custom layouts.
- [ ] Cross-display window drag completes cleanly without stuck mouse button.
- [ ] Reconnect after temporary Wi-Fi drop & after switching away to another Android app (e.g., Tailscale).
- [ ] Test `TailRemoteViewer.exe` (Windows Native Viewer) standalone without starting Host.

## 6. Auto-Update (`v0.1.0-beta.1` -> `v0.1.0-beta.2`) (P1)
- [ ] Windows Host `beta.1` on **Beta** channel detects `v0.1.0-beta.2`; on **Stable** channel ignores `v0.1.0-beta.2`.
- [ ] Active session prompts before interrupting update install; verify ECDSA P-256 signature & portable rollback.
- [ ] Android APK `beta.1` (`versionCode=10001`) upgrades directly in-place to `beta.2` (`versionCode=10002`, same permanent signing key) without losing connection history or channel preferences.
