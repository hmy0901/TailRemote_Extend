# TailRemote_Extend Test Report

## Release Target: `v0.2.0-alpha.1` (Native Architecture Rewrite - Alpha Pre-release)
- **Date**: 2026-12-22
- **Branch**: `rewrite/native` (commits `de1a762`, `18f18db`, `c2fd2af`)
- **Baseline**: Upstream `LewisOrton/tailremote` `f35f2523b973c085f096e1505306072e11428e99` (v2.4.0) + `v0.1.0-beta.1` (`bd87cd1`) + `v0.1.0-beta.2` (`be1875b`)
- **Status**: **Pre-release (Alpha / 測試版)** — All automated local & GitHub Actions builds, unit tests, integration tests, loopback E2E tests, zero-WebView/WebView2 binary audits, and offscreen D3D11 WARP UI layout screenshots passed. **All physical Windows GPU, MttVDD, and Android real-device tests remain `待實測` (NOT claimed passed).**

> **Honesty & Transparency Notice**: Offscreen D3D11 WARP PNGs (`home_zhtw.png`, `workspace_32x9_toolbar.png`) verify Direct2D/DirectWrite layout, Traditional Chinese rendering, toolbar clarity, and 32:9 tile geometry — they are **not** live GPU video stream footage. Performance goals (60–120 FPS, ≤35 ms LAN E2E) are architectural targets and have **not** been fabricated or measured on real hardware yet.

---

### Mandatory 6-Stage Acceptance Matrix (`v0.2.0-alpha.1`)

Legend: `通過` = Verified with real command/CI evidence | `待實測` = Requires physical Windows GPU / MttVDD / Android hardware | `—` = N/A at this layer

| Feature / Subsystem | 已實作 | 已編譯 | 單元測試通過 | 整合測試通過 | 端到端測試通過 | 實體硬體測試通過 | Evidence / Notes |
| --- | :---: | :---: | :---: | :---: | :---: | :---: | --- |
| Shared `WorkspaceLayout.h` (Primary/Extended/Single/All, 32:9/Vertical/Actual/Custom, negative coords, mixed DPI, rotation 0/90/180/270, 25–400% zoom/pan) | 通過 | 通過 | 通過 | 通過 | — | 待實測 | GCC 14 & MSVC Release `test_workspace_layout` (23 checks) |
| Shared `InputModes.h` (RDP abs, TeamViewer rel zero-jump, double-tap drag, 2-finger scroll/pinch, 3-finger pan, `0x01`–`0x09`/`0x18`) | 通過 | 通過 | 通過 | 通過 | — | 待實測 | GCC 14 & MSVC Release `test_input_modes` (25 checks) |
| Shared `CursorProtocol.h` + Host `0x18` Latency Ping-Pong (`Session.cpp`) | 通過 | 通過 | 通過 | 通過 | — | 待實測 | GCC 14 & MSVC Release `test_cursor_protocol` (40 checks) |
| Native C11 `tailrtc_client` (Offerer, ICE/STUN, DTLS 1.2 client, SRTP, SCTP/DCEP `"input"`+`"mouse"`, H.264/H.265 depacketizer, NACK/RTX/PLI) | 通過 | 通過 | 通過 | 通過 | 通過 (Loopback) | 待實測 | `test_client_e2e` passed on Windows MSVC (0.08 s) + Linux ASan/UBSan MbedTLS (0.11 s) & OpenSSL (0.09 s) |
| Windows Host (`TailRemote.exe`, MttVDD ownership, WGC/DXGI, MF HW encode, HTTP auth/CSRF, ECDSA updater) | 通過 | 通過 | 通過 | 通過 | — | 待實測 | Windows CI CTest 25/25 + HTTP contract 36/36 + Setup/Portable packaged |
| Native Windows Viewer (`TailRemoteViewer.exe`, zero WebView2, Win32+D3D11+MF+D2D+WASAPI+TailRTC) | 通過 | 通過 | 通過 | 通過 | 待實測 | 待實測 | `dumpbin /dependents` verified zero WebView2; ZIP = 204 KB; `test_viewer_config` (27 checks) |
| Windows Viewer Bilingual UI & Floating Toolbar (`home_zhtw.png`, `workspace_32x9_toolbar.png`) | 通過 | 通過 | — | 通過 (WARP PNG) | — | 待實測 | Real offscreen D3D11 WARP + Direct2D PNGs visually inspected (crisp ZH-TW, zero overlap/clipping) |
| Windows Viewer Real GPU DXVA/D3D11VA Decode, IME, `WH_KEYBOARD_LL` Capture, Opus Audio, Live Update | 通過 | 通過 | — | — | 待實測 | 待實測 | Compiled cleanly on MSVC; requires physical Windows 10/11 GPU |
| Native Android App (`com.hmy0901.tailremote.extend`, `versionCode=20001`, zero WebView, WebRTC `150.7871.10`) | 通過 | 通過 | 通過 | 通過 | 待實測 | 待實測 | `verifyNoWebView` CLEAN; `aapt2`/`dexdump`/`strings` zero WebView classes; 19/19 JVM tests; `lintDebug` 0 errors |
| Android Signaling Client (`HostApiClient.kt`: `Origin` header, `tr_direct` cookie, strict TLS) | 通過 | 通過 | 通過 | 通過 (Loopback) | — | 待實測 | `SignalingProtocolTest` real `java.net.ServerSocket` loopback HTTP test |
| Android OpenGL ES 3.0 `MultiDisplayGlView` (shared `EglBase`, `Choreographer` VSync, 32:9 stitch, 120 Hz cursor) | 通過 | 通過 | — | — | 待實測 | 待實測 | Compiled & R8-shrunk into APK; requires physical Android GPU |
| Android RDP/TeamViewer/S Pen/Physical KB+Mouse/Samsung DeX/Background Resume | 通過 | 通過 | 通過 | — | 待實測 | 待實測 | `NativeInputControllerTest` (4) + `CursorSyncControllerTest` (1) + `WorkspaceLayoutEngineTest` (3) passed |
| Auto-Update Continuity (Stable/Beta/Alpha, SemVer, ECDSA P-256, SHA-256, Android permanent signing cert) | 通過 | 通過 | 通過 | 通過 | — | 待實測 | `test_updater_extend` (38 checks), `UpdatePolicyTest` (6 checks), `generate-latest-json.mjs` + OpenSSL verification after release tag |

---

### Automated Verification Runs & Exact Results (`v0.2.0-alpha.1`)

| Workflow / Suite | Environment | Run / Commit | Result |
| --- | --- | --- | --- |
| `scripts/minify-web.py --check` | Debian 13 | Local (`rewrite/native`) | **PASS** (26 JS files verified) |
| `node --test tests/*.test.mjs` | Debian 13 | Local (`rewrite/native`) | **PASS** (67 / 67 passed) |
| `scripts/extract-changelog.py 0.2.0-alpha.1` | Debian 13 | Local (`rewrite/native`) | **PASS** |
| Android Gradle `verifyNoWebView testDebugUnitTest lintDebug assembleRelease` | Debian 13 (JDK 17, SDK 36) | Local (`rewrite/native`) | **BUILD SUCCESSFUL** (19 / 19 unit tests, 0 lint errors, R8 shrunk, 47 MB 4-ABI APK) |
| Android APK Inspection (`aapt2` + `dexdump` + `strings`) | Debian 13 (build-tools 35.0.0) | Local APK | `com.hmy0901.tailremote.extend`, `versionCode=20001`, `versionName=0.2.0-alpha.1`, `arm64-v8a`/`armeabi-v7a`/`x86`/`x86_64`, **0 WebView/androidx.webkit/JavascriptInterface classes** |
| `Build Android (APK)` | GitHub Actions `ubuntu-latest` | Run [`51066346761`](https://github.com/hmy0901/TailRemote_Extend/actions/runs/51066346761) (`de1a762`) | **SUCCESS** |
| `CI Checks` (TailRTC ASan/UBSan MbedTLS+OpenSSL, Linux amd64/arm64/Arch, macOS) | GitHub Actions | Run [`51067329061`](https://github.com/hmy0901/TailRemote_Extend/actions/runs/51067329061) (`18f18db`) | **SUCCESS** — TailRTC `10/10` (both backends incl. `test_client_e2e`), Linux amd64 `18/18`, arm64 `18/18`, Arch `18/18` + ASan/UBSan `16/16` |
| `Build Windows (x64)` (MSVC Release, `dumpbin`, WARP screenshots, CTest, HTTP contract, Packaging) | GitHub Actions `windows-latest` | Run [`51068320423`](https://github.com/hmy0901/TailRemote_Extend/actions/runs/51068320423) (`c2fd2af`) | **SUCCESS** — `TailRemoteViewer.exe` zero WebView2 verified; CTest `25/25` (incl. `test_client_e2e` 0.08 s); HTTP contract `36/36`; `home_zhtw.png` (50 KB) & `workspace_32x9_toolbar.png` (36 KB) rendered |

### Artifact Sizes (from Windows CI `51068320423` & Local Android Build)
- `TailRemote_Extend-0.2.0-alpha.1-windows-x64-setup.exe`: **549 KB** (`561,664 B`)
- `TailRemote_Extend-0.2.0-alpha.1-windows-x64.zip`: **697 KB**
- `TailRemote_Extend-0.2.0-alpha.1-windows-viewer-x64.zip`: **204 KB** (pure native Win32/D3D11/MF/D2D/WASAPI/TailRTC, zero WebView2)
- `TailRemote_Extend-0.2.0-alpha.1-android-release.apk`: **~47 MB** (includes native `libjingle_peerconnection_so.so` for `arm64-v8a`, `armeabi-v7a`, `x86`, `x86_64`)

### UI Screenshot Visual Inspection
- **`home_zhtw.png`** (1280×720 D3D11 WARP + Direct2D/DirectWrite): Clear Traditional Chinese labels, `EN / 繁中` toggle, host URL input + `立即連線`, favorites/history list with star & delete buttons, `連線後自動建立延伸螢幕：開啟`, `Stable 穩定版` / `Beta / Alpha 測試版`, `立即檢查更新`, and `解除輸入捕捉快捷鍵：Ctrl+Alt+Pause`. Zero overlaps or text clipping.
- **`workspace_32x9_toolbar.png`** (1280×720 D3D11 WARP + Direct2D/DirectWrite): Single-row collapsible floating toolbar with every core control (`▲`, `主螢幕`, `延伸`, `指定`, `全部`, `+VDD`, `桌面`, `RDP`, `TV`, `32:9`, `垂直`, `拓撲`, `−`, `100%`, `+`, `適應`, `1:1`, `捕捉`, `SAS`, `Win`, `剪貼簿`, `60F`, `低延遲`, `HUD`, `↓`, `F11`, `斷線`), translucent diagnostics HUD clearly distinguishing `RTT` vs `Est E2E`, and 2× `1920×1080` → `3840×1080` (32:9) dual-tile geometry. Explicitly stamped `NOTE: Offscreen D3D11 WARP UI layout snapshot — NOT live GPU stream footage`.

### Pending Real-Hardware Validation (`待實測`)
See [HARDWARE_TEST_GUIDE.md](HARDWARE_TEST_GUIDE.md) for the complete reproducible checklist:
1. Windows 10/11 physical GPU + MttVDD attach/reuse/detach, negative coords, mixed DPI, rotation.
2. Live 60/90/120 FPS & glass-to-glass latency benchmark (distinguishing `RTT` vs `Est E2E` vs actual camera/glass latency).
3. Native Windows Viewer (`TailRemoteViewer.exe`) DXVA/D3D11VA HW decode, IME, `WH_KEYBOARD_LL` capture & `Ctrl+Alt+Pause` release, focus-loss key release, Opus audio.
4. Physical Android device (Galaxy Tab S9 / S25 Ultra): WebRTC HW `MediaCodec` decode, GLES 3.0 multi-display stitching, 25–400% pinch zoom, RDP vs TeamViewer touch ergonomics, S Pen, external mouse/keyboard, Samsung DeX, background resume.
5. Live in-place `v0.1.0-beta.2 -> v0.2.0-alpha.1` update on Beta/Alpha channel (and confirming Stable channel ignores `0.2.0-alpha.1`).

---

## Previous Release Record: `v0.1.0-beta.2` (Beta Pre-release)
- **Date**: 2026-12-22
- **Baseline**: Upstream `LewisOrton/tailremote` `f35f2523b973c085f096e1505306072e11428e99` (v2.4.0) + `TailRemote_Extend v0.1.0-beta.1` (`bd87cd1`)
- **Note**: Real-device feedback on `beta.2` revealed WebView/WebView2 UX and multi-display limitations that triggered the `v0.2.0-alpha.1` native rewrite above.

| Suite | Environment | Result |
| --- | --- | --- |
| `scripts/minify-web.py --check` | Debian Linux | **PASS** (26 JS files verified) |
| `node --test tests/*.test.mjs` | Debian Linux | **PASS** (65/65 passed) |
| `test_vdd_ownership` / `test_updater_extend` / `test_cursor_protocol` / `test_perf_profile` / `test_viewer_config` | Debian Linux | **PASS** (41 / 38 / 40 / 34 / 27 checks) |
| Android `testDebugUnitTest lintDebug assembleRelease` | Debian + GitHub Actions | **PASS** (`versionCode=10002`, same signing cert) |
| Windows x64 MSVC Release + CTest + `test_http_contract.py` | GitHub Actions | **PASS** |

---

## Previous Release Record: `v0.1.0-beta.1` (Beta Pre-release)
- **Date**: 2026-12-22
- **Baseline**: `LewisOrton/tailremote` `f35f2523b973c085f096e1505306072e11428e99` (v2.4.0)
- **Automated Verification**: `minify-web.py` (24 JS PASS), `node --test` (51/51 PASS), `test_vdd_ownership` (41), `test_updater_extend` (33), Android signed release APK (`659 KB`, v2+v3 signed), Windows CTest (19 targets) & HTTP contract tests passed in CI.
