# TailRemote_Extend Progress Tracker

## Baseline & Repository State
- **Upstream Repository**: `https://github.com/LewisOrton/tailremote` (`upstream` remote)
- **Target Fork Repository**: `https://github.com/hmy0901/TailRemote_Extend` (`origin` remote, public)
- **License**: GNU Affero General Public License v3.0 (AGPL-3.0) — preserved with full original history & third-party notices
- **Upstream Baseline Commit**: `f35f2523b973c085f096e1505306072e11428e99` (`Update README installer sizes for v2.4.0`, matches upstream `main` HEAD)
- **Branches**: `main`, `develop` (synced, full history preserved, untouched), and `rewrite/native` (native architecture rewrite branch)
- **Published Pre-releases**:
  - `v0.1.0-beta.1` (`https://github.com/hmy0901/TailRemote_Extend/releases/tag/v0.1.0-beta.1`, tag commit `bd87cd1618a21d652669d5b5cefc22f1f14d70d5`, `isPrerelease: true`, untouched)
  - `v0.1.0-beta.2` (`https://github.com/hmy0901/TailRemote_Extend/releases/tag/v0.1.0-beta.2`, tag commit `be1875b6b44aff1c002b9fd02c249cc2526e5b5f`, `isPrerelease: true`, untouched)
  - `v0.2.0-alpha.1` (pending tag & release publication from `rewrite/native`)
- **Release Signing Keys (stored outside repo)**:
  - ECDSA P-256 Manifest Signing Public Key SPKI SHA-256: `3090fe464fdf5e014660a2833c3b3137f13376f23f1ad083ea1ee00fc6d5ce87`
  - Android Release Keystore Cert SHA-256: `56:13:EF:7C:13:6F:86:CA:62:D7:A2:5C:5D:D3:8D:62:0A:A8:86:BA:A5:E0:FB:15:0E:AF:4C:E1:68:DB:17:4B`

## Completed Milestones
- [x] **Stage 1 — Baseline & Environment Audit**
  - Upstream cloned with full Git history (`upstream` -> `LewisOrton/tailremote`), `develop` branch created.
  - Baseline verified (`minify-web.py`: 21 JS PASS; `node --test`: 37/37 PASS).
- [x] **Stage 2 — Windows Host Multi-Display VDD Ownership & Multi-Session Coordination** (`2a6a7a6`)
  - Implemented `VirtualDisplayOwnership.h`, multi-display MttVDD attach/detach/mode isolation, topology fields (`x/y/dpi/rotation`), multi-session coexistence, shared bitrate budgeting, paused hidden stream capture, `0x09` cross-display button release, and `release-inputs`.
  - Verified `test_vdd_ownership` (41 C++20 checks PASS on GCC `-Wall -Wextra -Werror`) and Windows CI CTest (19/19 PASS).
- [x] **Stage 3 — Multi-Stream Web Viewer, Workspace Layout & 25–400% Client Zoom** (`5f60aa9`)
  - Implemented `workspace-layout.js`, `multi-session.js`, 32:9 horizontal / vertical / actual negative-coord / custom arrangements, 25–400% client zoom/pan without mutating Windows display settings, auto-extend on connect, single audio owner, and cross-display drag routing.
  - Verified `minify-web.py --check` (24 JS PASS), `node --test` (51/51 PASS), and headless Chromium `tests/web_smoke.py` (PASS).
- [x] **Stage 4 — Stable / Beta Cryptographically Signed Auto-Update System** (`b11a86d`)
  - Implemented `shared/UpdatePolicy.h`, `web/updater-policy.js`, Windows CNG ECDSA P-256 verification (`UpdaterApply.cpp`), GitHub Releases Stable/Beta fetcher (`Updater.cpp`), active-session install guard, portable backup/rollback, and `generate-latest-json.mjs` signer.
  - Verified `test_updater_extend` (33 C++20 checks PASS), `tests/updater-policy.test.mjs`, Windows `test_privileged_boundaries.cpp`, and OpenSSL ECDSA P-256 sign/verify round-trip (`Verified OK`).
- [x] **Stage 5 — Android Kotlin + System WebView App (`com.hmy0901.tailremote.extend`)** (`0e552e3`)
  - Built complete Android app with Gradle 8.11.1 wrapper, `HostAllowlist`, `UpdatePolicy`, `AppUpdater`, `ConnectionStore`, `WebRtcCodecDiagnostics`, and `MainActivity` (immersive fullscreen, DeX, S Pen, hardware keyboard/mouse, external Tailscale app, strict TLS, origin-checked JS bridge).
  - Verified `./gradlew testDebugUnitTest lintDebug assembleRelease` -> **BUILD SUCCESSFUL**, signed release APK verified v2/v3 (`apksigner verify` PASS).
- [x] **Stage 6 — CI Workflows, Documentation & Security Audit** (`0ca5a0b`, `01057df`, `bd87cd1`)
  - Configured reproducible GitHub Actions (`build-windows.yml`, `build-android.yml`, `ci-checks.yml`, `release.yml`) with pinned SHAs, minimal permissions, and PR secret isolation.
  - Updated `README.md`, `CHANGELOG.md`, `THIRD_PARTY_LICENSES.md`, `TEST_REPORT.md`.
  - Audited full Git history and working tree: zero secrets, tokens, or private local paths.
- [x] **Stage 7 — Public Repository, Green CI & Signed Pre-release (`v0.1.0-beta.1`)**
  - Published public repository `https://github.com/hmy0901/TailRemote_Extend` with encrypted Actions secrets.
  - All CI workflows green (`Build Windows`, `Build Android`, `CI Checks` including macOS/Linux/TailRTC/Web, and `Release TailRemote_Extend` run `51045116748`).
  - Published Pre-release `v0.1.0-beta.1` (`isPrerelease: true`, `isDraft: false`) with independently verified SHA-256 checksums, ECDSA P-256 `.sig` signatures (`Verified OK`), and Android v2/v3 APK signature:
    - `TailRemote_Extend-0.1.0-beta.1-windows-x64-setup.exe` (550,912 B) — `73d74f96ec722c44ca8e35a50e9d25ca6bbc20f13257f6059753c6c13b494f43`
    - `TailRemote_Extend-0.1.0-beta.1-windows-x64.zip` (699,280 B) — `0cbbf514321a62f280fc151a4e39b5178ac0264412dd83e7a61d96b0a9c215c0`
    - `TailRemote_Extend-0.1.0-beta.1-android-release.apk` (674,563 B) — `44fe6f4f4498e18c3c1acd15b4f7643b4d2b0780d34ce0550c03a0ef4c328104`
    - `update-manifest.json` (4,873 B) — `8c11cdc61b1d1cd3d9a96b4a8bc4f763a7bdadc5e2253e98a6c94ff1027fcd5c` (+ `.sig`)
    - `SHA256SUMS.txt` (436 B) (+ `.sig`) & `TEST_REPORT.md` (7,839 B)
- [x] **Stage 8 — `v0.1.0-beta.2`: Cursor Sync, 15 FPS Root-Cause Fixes, Input Modes & Native Windows Viewer** (`162ca72`, `607a517`, `7a6469b`, `4105d2d`, `15a7779`, `be1875b`)
  - Implemented video-FPS-independent cursor sync (`shared/CursorProtocol.h`, opcode `0x17`, Windows cursor thread ~120 Hz moving / 20 ms idle / 2 s heartbeat, `web/cursor-sync.js`, zero double-cursor rules, multi-display/rotation/zoom mapping).
  - Fixed 15 FPS / 28ms root causes (`shared/PerformancePolicy.h`, dynamic GDI interval, half-interval pacing guard, MttVDD 60 Hz request, VBV/QualityVsSpeed/stale-frame drop cap, jitter buffer target for low-RTT LAN/tailnet links, multi-stream tile jitter buffer & uncapped FPS, Android `hardwareAccelerated="true"` / `LAYER_TYPE_HARDWARE` / 120 Hz `preferredDisplayModeId`, full Diagnostics HUD & panel distinguishing RTT from E2E).
  - Implemented RDP absolute touch, TeamViewer relative touch, and Desktop Native Mode (`web/input-modes.js`), pointerType auto-detection, bidirectional `#mouseButton`/`#opModeBtn` sync, Direct long-press drag, capture mode with customizable release hotkey (`Ctrl+Alt+Pause`), clipboard privacy policy, and customizable floating action toolbar.
  - Added lightweight Win32 + C++20 + system WebView2 Windows Native Viewer (`windows/viewer/`, zero Electron/Flutter, Tailscale/LAN HTTPS allowlist, favorites/history, `F11` fullscreen, `WH_KEYBOARD_LL` foreground-gated capture hook, shared ECDSA P-256 updater policy).
  - Bumped Android to `0.1.0-beta.2` / `versionCode=10002` with identical package ID (`com.hmy0901.tailremote.extend`) and permanent signing certificate for in-place `beta.1 -> beta.2` updates.
  - All automated checks green:
    - Local Debian: `minify-web.py --check` (26 JS PASS), `node --test tests/*.test.mjs` (67/67 PASS), portable C++20 tests (`test_vdd_ownership` 41, `test_updater_extend` 38, `test_cursor_protocol` 40, `test_perf_profile` 34, `test_viewer_config` 27), `extract-changelog.py 0.1.0-beta.2`, Android Gradle `testDebugUnitTest`/`lintDebug`/`assembleRelease`.
    - GitHub Actions: `Build Android (APK)` (`51053768926`), `CI Checks` (`51055598557`, incl. headless Chromium `web_smoke.py`, Linux amd64/arm64/Arch, macOS), `Build Windows (x64)` (`51055598660`), `Release TailRemote_Extend` (`51056349939`).
  - Published Pre-release `v0.1.0-beta.2` (`isPrerelease: true`, `isDraft: false`) with independently re-downloaded & verified checksums, ECDSA P-256 signatures (`Verified OK`), and Android v2/v3 APK signature:
    - `TailRemote_Extend-0.1.0-beta.2-windows-x64-setup.exe` (561,152 B, vs beta.1 550,912 B) — `8ccd5708d9d0603e4b5cd9a0a5144576a85489772ba67d5dd278fc9fb73ac1a2`
    - `TailRemote_Extend-0.1.0-beta.2-windows-x64.zip` (712,504 B, vs beta.1 699,280 B) — `b27d9d14aa79eba7f4c34152a06919c3241a5900ef9bf190777bf047e0197816`
    - `TailRemote_Extend-0.1.0-beta.2-windows-viewer-x64.zip` (61,973 B, new) — `a5b66cc572eea253aa480921e91ea59533ea5f4ab078fea852213c7b8ee3895b`
    - `TailRemote_Extend-0.1.0-beta.2-android-release.apk` (675,767 B, vs beta.1 674,563 B, `versionCode=10002`) — `6f02a234b5f272fe4a82710725418b691ca717d000920fd5a40c53616da81d9a`
    - `update-manifest.json` (5,504 B) — `0bc95cb01e510f70b9546f1ec37395c9548e7d403aaf71ffe9ca307a340be523` (+ `.sig`)
    - `SHA256SUMS.txt` (556 B) (+ `.sig`), `TEST_REPORT.md` (11,085 B), `PERFORMANCE_ANALYSIS.md` (5,667 B), `HARDWARE_TEST_GUIDE.md` (4,122 B)

- [x] **Stage 9 — `v0.2.0-alpha.1`: True Native Rewrite (Zero WebView / Zero WebView2)** (`de1a762`, `18f18db`, `c2fd2af`)
  - Replaced WebView (Android) and WebView2 (Windows Viewer) completely with native GPU-rendered clients while keeping the mature Windows Host (MttVDD, WGC/DXGI, MF HW encoder, TailRTC server, ECDSA P-256 updater).
  - Added header-only C++20 `shared/WorkspaceLayout.h` (23 checks), `shared/InputModes.h` (25 checks), and `0x18` latency ping-pong opcode (`shared/CursorProtocol.h`, `windows/host/rtc/Session.cpp`).
  - Built native C11 `tailrtc_client` (`tailrtc/include/tailrtc_client.h`, `tailrtc/src/tailrtc_client.c`, `tailrtc/src/rtp_depacketizer.c`) + loopback H.264/H.265 `test_client_e2e` (passing on Windows MSVC, Linux MbedTLS ASan/UBSan, and Linux OpenSSL ASan/UBSan).
  - Built pure Win32/C++20/D3D11/MF/D2D/DirectWrite/WASAPI/TailRTC `TailRemoteViewer.exe` (`windows/viewer/`, **204 KB** zip, `dumpbin /dependents` verified zero WebView2, offscreen D3D11 WARP UI layout PNGs inspected: `home_zhtw.png`, `workspace_32x9_toolbar.png`).
  - Rewrote Android app (`com.hmy0901.tailremote.extend`, `versionCode=20001`) on `io.github.webrtc-sdk:android:150.7871.10` + dedicated OpenGL ES 3.0 `MultiDisplayGlView` (`verifyNoWebView` CLEAN, `aapt2`/`dexdump`/`strings` zero WebView classes, 19/19 JVM tests incl. real `ServerSocket` loopback `SignalingProtocolTest`, `lintDebug` 0 errors, R8 shrunk 4-ABI APK ~47 MB).
  - All automated checks green:
    - Local Debian: `minify-web.py --check` (26 JS PASS), `node --test tests/*.test.mjs` (67/67 PASS), `extract-changelog.py 0.2.0-alpha.1`, Android Gradle full build/test/lint/assembleRelease.
    - GitHub Actions: `Build Android (APK)` ([`51066346761`](https://github.com/hmy0901/TailRemote_Extend/actions/runs/51066346761)), `CI Checks` ([`51067329061`](https://github.com/hmy0901/TailRemote_Extend/actions/runs/51067329061)), `Build Windows (x64)` ([`51068320423`](https://github.com/hmy0901/TailRemote_Extend/actions/runs/51068320423) — CTest `25/25`, HTTP contract `36/36`, zero WebView2 verified, screenshots rendered).

## Pending Real-Hardware Verification (`待實測` — Before Stable v0.2.0)
- [ ] Physical Windows 11/10 host GPU + MttVDD attach/reuse/detach, cursor tracking at static screen, and real 60/90/120 FPS + E2E latency benchmarking (see `HARDWARE_TEST_GUIDE.md` and `PERFORMANCE_ANALYSIS.md`).
- [ ] Multi-display capture & 32:9 side-by-side / mixed-DPI / rotated display streaming + cross-display drag accuracy on real Windows GPU.
- [ ] Physical Samsung Galaxy Tab S9 / S25 Ultra native Android app verification: WebRTC HW `MediaCodec` decode, GLES 3.0 multi-display stitching, 25–400% pinch zoom, RDP/TeamViewer/S Pen/DeX/external KB+mouse, LAN vs Tailscale Direct/DERP.
- [ ] Pure native Windows Viewer (`TailRemoteViewer.exe`) DXVA/D3D11VA HW decode, Chinese IME, `WH_KEYBOARD_LL` capture & `Ctrl+Alt+Pause` release, focus-loss key release, Opus audio, and favorites/history.
- [ ] Live in-place `v0.1.0-beta.2` -> `v0.2.0-alpha.1` auto-update on Beta/Alpha channel (confirming Stable channel ignores `0.2.0-alpha.1`) and Windows portable rollback.
