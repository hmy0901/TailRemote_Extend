# TailRemote_Extend v0.1.0-beta.2 Performance Analysis

> **Honesty Note**: This analysis documents real code-level root causes confirmed in `v0.1.0-beta.1`, concrete changes implemented in `v0.1.0-beta.2`, and automated test coverage. Physical GPU / Wi-Fi / Android Galaxy Tab S9 FPS and glass-to-glass latency numbers MUST be measured on real hardware using `HARDWARE_TEST_GUIDE.md` — no unmeasured hardware benchmarks are claimed here.

## 1. End-to-End Pipeline Reviewed
`Windows DXGI / WGC / GDI Capture -> D3D11 NV12 Shader -> Media Foundation HW/SW Encoder -> TailRTC (ICE/DTLS/SRTP/BWE) -> Tailscale WireGuard (Direct / DERP Relay) or LAN -> Android WebView / Desktop Browser WebRTC Decode -> Compositor Render`

## 2. Root Causes Identified for 15 FPS / 28ms on Galaxy Tab S9 (beta.1)

| Layer | Finding in `v0.1.0-beta.1` | Impact | Fix in `v0.1.0-beta.2` |
| --- | --- | --- | --- |
| **Capture Pacing** (`RtcMedia.cpp`) | `guardInterval = frameInterval * 3 / 4` on native rate can miss alternate VSync windows; static settle backs off to 4 FPS (250ms). | Perceived choppiness or halving of 60/120 Hz cadence. | Half-interval guard (`frameInterval / 2`), profile-tuned static backoff with instant full-FPS recovery on motion. |
| **Software GDI Fallback** (`DesktopGdi.cpp`) | Hard-coded `nextGdiCaptureAt_ = now + 33ms` (<=30 FPS cap; ~15 FPS on large surfaces with CPU BitBlt + NV12 conversion). | Hard 15–30 FPS ceiling when DXGI/WGC falls back to GDI. | Dynamic interval `max(gdiMinIntervalMs, 1000 / targetFps)` via `shared/PerformancePolicy.h`. |
| **Encoder Buffering** (`Encoder.cpp`) | Fixed `AVEncCommonBufferSize = bitrate / 2` (500ms VBV) and no in-flight stale-frame cap. | Burst latency spikes on Wi-Fi; stale frames queue behind encoder. | Profile-tuned VBV (`bitrate/8` Low Latency, `bitrate/4` Balanced, `bitrate/2` Quality), `QualityVsSpeed` (`25/50/75`), and `maxPendingEncoderFrames` (`1/2/3`) dropping stale non-keyframes. |
| **Virtual Display Refresh** (`VirtualDisplay.cpp`) | `attachVirtualDisplay()` omitted `DM_DISPLAYFREQUENCY`. | Driver could attach extended monitor at lower/default Hz. | Requests 60 Hz+ preferred refresh via `DM_DISPLAYFREQUENCY` + `applyModeToDevice(..., 60)`. |
| **Web Jitter Buffer** (`web/codec.js`) | `apply(null)` on 3–15ms RTT reverted Android WebView/Chromium to ~40–60ms default jitter buffer; missing in `multi-session.js`. | Added tens of ms of hidden display latency on fast LAN/tailnet links. | Explicit `computeJitterBufferTargetMs(rttMs, profile)`: `0ms` on Low Latency <25ms RTT, attached to BOTH single and multi-display sessions. |
| **Multi-Stream FPS Cap** (`multi-session.js`) | Hard-coded `Math.min(prefs.fps, 60)` prevented 90/120 FPS in All-Displays mode. | Capped 120 Hz displays to 60 FPS. | Supports `Auto / 30 / 60 / 90 / 120` FPS and FPS-weighted bandwidth sharing across unpaused streams. |
| **Android WebView Rendering** (`MainActivity.kt`) | Missing explicit `hardwareAccelerated="true"`, hardware WebView layer, and `preferredDisplayModeId`. | Potential 60 Hz lock or software compositor overhead on Tab S9. | Enabled `hardwareAccelerated="true"`, `LAYER_TYPE_HARDWARE`, and automatic highest supported refresh rate selection on Android 11+. |
| **Cursor Sync Coupling** | Host sent `0x10`/`0x11` only inside `captureFrame` loop and never sent `(x, y)`. | Cursor stuck at center `(0.5, 0.5)` and tied to video FPS. | Dedicated `cursorThread_` (`0x17`, ~120 Hz moving / 20ms idle / 2s heartbeat) completely independent of video FPS. |

## 3. Telemetry & RTT vs E2E Honesty
- `v0.1.0-beta.1` displayed raw WebRTC `currentRoundTripTime` as `28 ms` in the compact HUD, which users could confuse with glass-to-glass latency.
- `v0.1.0-beta.2` explicitly labels compact HUD as `RTT <n> ms` and adds an expanded Performance Diagnostics panel separating:
  - **Host**: Capture backend, Capture FPS (+ static-idle flag), Encode FPS, Encode ms/frame, Stale frame drops, Target bitrate, Process RAM, GPU VRAM (when reported by DXGI).
  - **Network**: Path (`Tailscale Direct`, `DERP Relay (<region>)`, `LAN Direct`), RTT (explicitly labeled `RTT != E2E`), Packet loss %.
  - **Client**: Receive FPS, Decode FPS, Render FPS (`requestVideoFrameCallback`), Jitter buffer delay (ms), Decode ms/frame, Frame drop %, Codec & HW accel flag, Android App PSS memory (incl. WebView when reported by OS).
  - **Partial Pipeline Estimate**: `enc + rtt/2 + jb + dec` explicitly marked **partial (excl. display scanout)**.

## 4. Connection Path Comparison (Theoretical / Pending Hardware Verification)
| Path | Expected Behavior | How to Verify |
| --- | --- | --- |
| **LAN Direct** | Lowest jitter & lowest RTT (often 1–5ms on Wi-Fi 6 / Ethernet). | Diagnostics panel shows `LAN Direct`. |
| **Tailscale Direct (same LAN)** | WireGuard overhead typically adds <1–3ms RTT over LAN. | Diagnostics panel shows `Tailscale Direct`. |
| **Tailscale DERP Relay** | Significantly higher RTT and lower throughput cap; avoid for 120 FPS. | Diagnostics panel shows `DERP Relay (<region>)` with copy-prompt hint. |
| **Android APK vs Browser** | Same Chromium WebRTC stack; APK adds `LAYER_TYPE_HARDWARE`, immersive fullscreen, Keep Screen On, and Tab S9 120 Hz mode preference. | Compare Receive/Decode/Render FPS & Jitter Buffer ms side-by-side. |

## 5. Binary Size Comparison (beta.1 baseline vs beta.2)
Exact final `v0.1.0-beta.2` sizes and SHA-256 digests are recorded after GitHub Actions release build in `PROGRESS.md` and `SHA256SUMS.txt`.
- `v0.1.0-beta.1` baselines:
  - Windows Host Setup: `550,912 B`
  - Windows Host Portable ZIP: `699,280 B`
  - Android Release APK: `674,563 B`
