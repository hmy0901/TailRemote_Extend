## v0.1.0-beta.2 Additions
- **Video-FPS-Independent Cursor Sync (`shared/CursorProtocol.h`, `web/cursor-sync.js`)**:
  - Dedicated `Session::cursorThread_` polls `GetCursorInfo` + cached `GetIconInfo` hotspot (~120 Hz active, 20 ms idle, 2 s heartbeat) and transmits binary opcode `0x17` + `0x11` over the reliable DataChannel independent of video frame rate.
  - Client controller reconciles low-latency local pointer prediction (`clamp(rttMs + 30, 45, 140)` ms) with authoritative host coordinates, handles off-screen hiding on single-display view, maps active monitor coordinates via `displayToWorkspacePoint` on stitched All-Displays workspaces, and suppresses duplicate cursors in Desktop Native Mode.
- **Performance Profiles & Telemetry (`shared/PerformancePolicy.h`, `web/codec.js`, `web/panel-stream.js`)**:
  - Profiles (`low-latency`, `balanced`, `quality`) tune encoder VBV (`bitrate/8|4|2`), `QualityVsSpeed`, stale-frame drop limits (`1|2|3`, never dropping keyframes), dynamic GDI fallback intervals, and client WebRTC jitter buffer targets (never resetting to `null` ~50 ms default on fast LAN/tailnet links).
  - Full diagnostics surface Capture/Encode/Receive/Decode/Render FPS, RTT (explicitly distinct from E2E), Jitter Buffer ms, Decode ms/f, partial pipeline breakdown, Drops/Loss, Bitrate, HW accel, Tailscale Direct/DERP/LAN, Host RAM/VRAM, and Android PSS.
- **Operation Modes & Floating Toolbar (`web/input-modes.js`)**:
  - RDP Absolute Touch (with S Pen hover & barrel), TeamViewer Relative Touch (no jump on lift, sensitivity/accel/follow-cursor), Desktop Native Mode (capture mode + customizable release hotkey, shortcut fallbacks, clipboard privacy policy), dynamic `pointerType` auto-detection, and customizable Floating Action Toolbar.
- **Lightweight Windows Native Viewer (`windows/viewer/`)**:
  - Pure Win32 + C++20 + system WebView2 (`TailRemoteViewer.exe`) independent from Host service, with Tailscale/LAN HTTPS allowlist, favorites/history, `F11` fullscreen, foreground-gated `WH_KEYBOARD_LL` capture hook, and WebView2 missing-runtime guidance.

---

## Core Architecture (v0.1.0-beta.1)

TailRemote_Extend is a fork of [LewisOrton/tailremote](https://github.com/LewisOrton/tailremote) licensed under **AGPL-3.0**, preserving its lightweight native C/C++ Windows host, zero-dependency TailRTC WebRTC stack, and modular Web Viewer while adding:

1. **Automatic Extended Virtual Display & Explicit Ownership Lifecycle (Windows Host)**
2. **Multi-Session Dual/Multi-Display Streaming & Unified Workspace Viewer**
3. **25%–400% Client-Side Zoom/Pan Without Modifying Windows Display Settings**
4. **Independent Stable / Beta Cryptographically Signed Auto-Update System**
5. **Android Kotlin + System WebView Companion App (`com.hmy0901.tailremote.extend`)**

---

## 1. Multi-Stream Architecture (Per-Display WebRTC Sessions)

### Why Per-Display Independent WebRTC Sessions
Upstream TailRTC (`tailrtc/`) provides a highly optimized single-video-track + optional Opus audio + dual DataChannel (`input` reliable, `mouse` unreliable) transport over UDP/ICE/DTLS/SRTP/SCTP with zero heap allocation on the media hot path.

Instead of rewriting TailRTC's SDP/RTP demuxer for multi-track bundling (which risks regressions in BWE, NACK/PLI, and hardware encoder pacing), TailRemote_Extend uses **one independent `Session` (`RTCPeerConnection`) per active display**:

```
Web Viewer / Android WebView (single clientId)
 ├── Session #1 (Display 1 - Primary)   ──► TailRTC UDP #1 ──► Desktop Capture #1 ──► HW Encoder #1
 │     ├── Video (H.265/H.264)
 │     ├── Audio (Opus) [audioOwner = true]
 │     └── DataChannels (input + mouse) [bounds = Display 1 RECT]
 └── Session #2 (Display 2 - Extended)  ──► TailRTC UDP #2 ──► Desktop Capture #2 ──► HW Encoder #2
       ├── Video (H.265/H.264)
       ├── Audio (disabled — prevents duplicate audio)
       └── DataChannels (input + mouse) [bounds = Display 2 RECT]
```

### Session Identity, Replacement & Input Ownership
- **Client Identity**: Every viewer instance sends a persistent `clientId` plus optional `streamKey` (display ID) and `workspaceMode`.
- **Non-Destructive Multi-Stream**: A new `/api/offer` from the same `clientId` for a different `displayID` coexists with sibling sessions (up to 8 sessions). It replaces only an older session matching the same `(clientId, displayID)`.
- **Multi-Device Coexistence**: Distinct `clientId`s that each target distinct owned virtual displays can coexist (up to 4 managed virtual displays); conflicting access to the same display follows explicit session ownership rules.
- **Shared Bandwidth Budget**: The host computes a shared total bitrate budget per client across active unpaused streams (e.g., splitting ceiling fairly across 2× 1080p60 streams) and restores full single-stream budget when secondary streams are paused/hidden.
- **Hidden Stream Throttling**: When switching from "All Displays" to a single display, hidden streams send `paused: true` to `/api/sessions/{id}/stream` (halting capture/encode work) and immediately trigger `paused: false` + `forceKeyFrame` upon switch-back.
- **Single Audio Owner**: Only one session per workspace requests/enables Opus loopback audio.
- **Cross-Display Input & Dragging**:
  - Every `Input` instance maps `[0, 1]` coordinates into its display's exact Windows `RECT` (using `SM_XVIRTUALSCREEN`/`SM_YVIRTUALSCREEN` for negative coordinates and mixed DPIs).
  - Binary opcode `0x09` (`buttonUpNoWarp`) allows releasing a mouse button on the drag-originating session after moving the Windows cursor onto the destination display's session — avoiding cursor warp-back or stuck buttons during cross-display window drags.
  - Text control command `"release-inputs"` releases all held keys/buttons on display switch, focus loss, or disconnect.

---

## 2. Windows Host VDD Ownership & Lifecycle (`VirtualDisplayOwnership.h`)

- **Driver Provenance**: Uses `VirtualDrivers/Virtual-Display-Driver` (MIT, pinned v26.12.3, SHA-256 pinned, `MttVDD.dll` & `MttVDD.cat` Authenticode verified via `WinVerifyTrust`). Never disables Secure Boot or driver signature verification. Upstream `updates.tailremote.com` driver manifest lookups are disabled.
- **Explicit Ownership Table**:
  - Tracks virtual displays created by TailRemote_Extend with `(deviceName, displayId, ownerClientId, slotIndex [0..3], keepOnDisconnect, createdAtMs)`.
  - Pre-existing virtual displays not created by TailRemote_Extend are classified as `external` and are **never** modified or detached.
  - Reconnecting with the same `clientId` reuses its existing owned virtual display, preserving Windows desktop layout and open window positions.
  - Removing a virtual display detaches **only** the targeted owned output via `SetDisplayConfig` (`QDC_ONLY_ACTIVE_PATHS`) without touching physical displays or other clients' virtual outputs.
  - Multi-device capacity is bounded to 4 managed virtual displays (`kMaxManagedVirtualDisplays = 4`, matching MttVDD `vdd_settings.xml` limits) and returns an explicit `409 Conflict` / capacity error when exceeded.
- **No Unrequested Windows Setting Changes**: Switching views, zooming (25%–400%), or panning never alters Windows display resolution, DPI scaling, refresh rate, or topology. Host display mode changes occur only when the user explicitly selects a mode in Display Settings.

---

## 3. Unified Workspace Layout & Viewport Transform (`web/workspace-layout.js`)

- **Display Selection Modes**: `primary`, `extended`, `single` (any display), `all` (unified multi-display workspace).
- **Arrangements**:
  - `horizontal`: Side-by-side stitching (e.g., two 1920×1080 displays → exact 3840×1080 / 32:9).
  - `vertical`: Top-to-bottom stitching (e.g., 1920×2160).
  - `actual`: True Windows desktop topology from `(x, y, pixelWidth, pixelHeight)`, supporting negative coordinates, mixed resolutions, and 0°/90°/180°/270° rotations.
  - `custom`: User-customizable per-display `(offsetX, offsetY)` and ordering.
- **Client-Side Zoom & Pan**:
  - Independent of stream quality (Auto / Data Saver).
  - Supports `fit`, `actual` (1:1 pixels), continuous zoom **25%–400%**, pinch-to-zoom, and drag/scroll panning.
  - Exact inverse coordinate projection converts any viewport `(clientX, clientY)` through letterbox offset, pan, zoom, tile offset, and display rotation into exact display-local `(u, v) ∈ [0, 1]²`.

---

## 4. Network & Security Model

- **Tailscale Serve HTTPS**: Preserves upstream Tailscale Serve (`https://<magicdns>:7443` → `http://127.0.0.1:17581`), peer IP allowlisting against Tailscale status, LocalSystem `tailscaled.exe` TCP table verification, strict `Origin` CSRF checks, and `Tailscale-Funnel-Request` rejection (Funnel strictly forbidden).
- **LAN Direct Network**: Retains explicit opt-in passcode auth with constant-time comparison, HttpOnly SameSite cookies, per-peer rate limiting, and TLS/trusted-origin requirements in the Android client (never bypasses TLS certificate validation).
- **No Sensitive Leakage**: Tokens are redacted from diagnostic/AI copy outputs and never logged.

---

## 5. Stable / Beta Cryptographically Signed Auto-Update System

- **Independent Update Source**: Queries `https://api.github.com/repos/hmy0901/TailRemote_Extend/releases` exclusively. Upstream `updates.tailremote.com` is completely disabled.
- **Channel & SemVer 2.0.0 Rules** (`shared/UpdatePolicy.h`, `web/updater-policy.js`, `android/.../UpdatePolicy.kt`):
  - `stable`: Accepts only non-prerelease releases (`prerelease == false` and no `-prerelease` suffix).
  - `beta`: Accepts both prereleases and stable releases, selecting the highest SemVer strictly greater than `currentVersion`.
  - Strict SemVer 2.0.0 ordering (`0.1.0-beta.2 < 0.1.0-beta.10 < 0.1.0-rc.1 < 0.1.0`) prevents accidental downgrades.
- **Defense-in-Depth Cryptographic Verification**:
  - Every release publishes `update-manifest.json` (listing platform asset URLs + SHA-256 digests) plus `update-manifest.json.sig` (ECDSA P-256 + SHA-256 signature generated by an offline release signing key).
  - Both Windows (CNG `BCryptVerifySignature`) and Android (`SHA256withECDSA`) embed ONLY the pinned ECDSA P-256 public key.
  - An update is **rejected** if: URL is not HTTPS on an allowed GitHub host, manifest signature verification fails, downloaded artifact SHA-256 does not match the signed manifest, or Authenticode verification fails (when running a signed Windows build).
- **Safe Apply & Rollback**:
  - Host refuses to interrupt active streaming sessions unless explicitly confirmed (`confirmInterrupt: true`).
  - Portable Windows updates stage and back up current binaries before replacing, restoring the backup on any copy error.
  - Android updates invoke the system package installer via `FileProvider` (requiring identical signing certificate and user confirmation; never claims silent install or arbitrary downgrade).

---

## 6. Android Companion App (`android/`)

- **Package**: `com.hmy0901.tailremote.extend` (Kotlin, Android System WebView, Gradle wrapper, pinned dependencies).
- **Form Factors**: Phone & tablet responsive UI (Samsung Galaxy Tab S9, S25 Ultra), edge-to-edge immersive fullscreen, landscape/portrait without session teardown, Samsung DeX freeform resizing, hardware keyboard/mouse, S Pen basic pointer (`TOOL_TYPE_STYLUS`), pinch-to-zoom, Keep Screen On toggle, connection history, and background/foreground reconnection.
- **External Tailscale App**: Detects and launches `com.tailscale.ipn`; does not embed a VPN client.
- **WebView Hardening**:
  - Strict host allowlist (`*.ts.net`, `100.64.0.0/10`, `fd7a:115c:a1e0::/48`, plus explicit user-confirmed private LAN hosts).
  - Blocks `file://`, `content://`, `javascript:`, and untrusted external origins.
  - `onReceivedSslError` strictly calls `handler.cancel()` — never bypasses TLS errors.
  - `TailRemoteExtendAndroid` JS bridge verifies the active WebView origin against the allowlist before executing any method.
- **Future Native Decoder Roadmap**: WebView Chromium WebRTC supports hardware H.264/HEVC decoding on Snapdragon/Exynos devices (Tab S9 / S25 Ultra) with H.264 fallback; if future multi-stream 4K60/120Hz targets exceed WebView MediaCodec instance limits, a native Kotlin/JNI `MediaCodec` + `SurfaceView` decoder module can replace the WebView video surface while reusing the same signaling/input protocol.

---

## 7. Performance Targets (Optimization Goals, Not Guarantees)

| Metric | Target | Notes |
|---|---|---|
| Dual-stream priority | 2× 1080p60 | Primary acceptance target (HW NVENC/AMF/QSV preferred, SW fallback preserved) |
| Advanced target | 1× 4K60 / 120Hz | Best-effort where host GPU & client decoder permit |
| Windows Host RAM (idle) | ~30 MB | Native C++ Win32 + TailRTC, no Electron |
| Windows Host RAM (1 stream) | ~100 MB | Depends on GPU driver D3D11/MF allocations |
| Windows Host RAM (2 streams) | ~200 MB | Dual capture/encoder pipelines |
| Android APK size | ≤ 10 MB | Thin Kotlin + System WebView, R8 minified |
| LAN end-to-end latency | ≤ 40 ms | Measured on real hardware (unverified on Debian CI host) |
