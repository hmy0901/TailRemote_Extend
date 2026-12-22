# TailRemote_Extend Test Report

## Release Target: `v0.1.0-beta.2` (Beta Pre-release)
- **Date**: 2026-12-22
- **Baseline**: Upstream `LewisOrton/tailremote` `f35f2523b973c085f096e1505306072e11428e99` (v2.4.0) + `TailRemote_Extend v0.1.0-beta.1` (`bd87cd1`)
- **Status**: **Pre-release (Beta Channel)** - All automated Debian, JS, C++20, and Android checks executed; Windows x64 CI verified via GitHub Actions; physical GPU/VDD/Tab S9 benchmarks pending per `HARDWARE_TEST_GUIDE.md`.

## Automated Verification Summary (v0.1.0-beta.2)

| Suite | Environment | Result |
| --- | --- | --- |
| `scripts/minify-web.py --check` | Debian Linux | **PASS** (26 JS files verified) |
| `node --test tests/*.test.mjs` | Debian Linux | **PASS** (65/65 passed, incl. `cursor-sync`, `perf-policy`, `input-modes`, `updater-policy`, `workspace-layout`) |
| `test_vdd_ownership` (`g++ -std=c++20 -Wall -Wextra -Werror`) | Debian Linux | **PASS** (41 checks) |
| `test_updater_extend` (`g++ -std=c++20 -Wall -Wextra -Werror`) | Debian Linux | **PASS** (38 checks, incl. `beta.1 -> beta.2` upgrade & no-downgrade) |
| `test_cursor_protocol` (`g++ -std=c++20 -fno-exceptions -fno-rtti`) | Debian Linux | **PASS** (40 checks) |
| `test_perf_profile` (`g++ -std=c++20 -fno-exceptions -fno-rtti`) | Debian Linux | **PASS** (34 checks) |
| `test_viewer_config` (`g++ -std=c++20 -fno-exceptions -fno-rtti`) | Debian Linux | **PASS** (27 checks) |
| `scripts/extract-changelog.py 0.1.0-beta.2` | Debian Linux | **PASS** |
| Android `testDebugUnitTest lintDebug assembleRelease` | Debian Linux + GitHub Actions | Verified before tag (versionCode `10002`, same signing cert) |
| Windows x64 MSVC Release + CTest + `test_http_contract.py` | GitHub Actions (`windows-latest`) | Verified before tag (incl. `TailRemoteViewer.exe`) |
| Headless Chromium `tests/web_smoke.py` + TailRTC ASan/UBSan + Linux/macOS | GitHub Actions | Verified before tag |

## Real-Hardware Feedback from `v0.1.0-beta.1` (Samsung Galaxy Tab S9)
- Windows install & launch: **PASS**
- Android APK install & launch: **PASS**
- Tailscale connection: **PASS**
- Window dragged to tablet display: **PASS**
- 15 FPS / 28ms on LAN: **ROOT CAUSE FIXED in beta.2** (see `PERFORMANCE_ANALYSIS.md`; re-test on hardware)
- Cursor stuck at screen center: **ROOT CAUSE FIXED in beta.2** (independent `0x17` host cursor tracker; re-test on hardware)
- Single touch mode: **RESOLVED in beta.2** (RDP / TeamViewer / Desktop Native + Floating Toolbar; re-test on hardware)

## Pending Real-Hardware Verification (Before Stable v0.1.0)
See [HARDWARE_TEST_GUIDE.md](HARDWARE_TEST_GUIDE.md) for the complete step-by-step checklist covering:
- Physical Windows GPU / MttVDD 60–120 Hz capture, static backoff & instant motion recovery
- Real end-to-end camera/glass latency & FPS comparison (LAN vs Tailscale Direct vs DERP, APK vs Browser)
- Cursor sync accuracy across primary/extended/32:9/rotated/mixed-DPI displays & 25–400% zoom
- RDP, TeamViewer, Desktop Native (incl. Chinese IME, capture hotkey, focus-loss release), S Pen & DeX
- Standalone `TailRemoteViewer.exe` with Microsoft Edge WebView2 Runtime
- Live `v0.1.0-beta.1 -> v0.1.0-beta.2` upgrade & portable rollback on Windows & Android

---

## Previous Release Record (`v0.1.0-beta.1`) & Real-Hardware Verification Checklist

- **Version**: `v0.1.0-beta.1` (GitHub Pre-release / Beta channel)
- **Upstream Baseline**: `LewisOrton/tailremote` commit `f35f2523b973c085f096e1505306072e11428e99` (v2.4.0)
- **Date**: 2026-12-22
- **Build & Test Host (Local)**: Debian Linux (GCC 14.2.0, Node.js v22.24.0, Python 3.13.5, OpenSSL 3.5.9, JDK 17, Android SDK 36 / Build-Tools 35.0.0)
- **CI Runners**: GitHub Actions `windows-latest` (MSVC / CMake / CTest / WinHTTP contract tests) & `ubuntu-latest` (Web, JS, C++20, Android Gradle)

> **Transparency Notice**: CI builds and automated unit/lint/contract tests verify logic, cryptographic signing/verification, packaging, and compilation. They do **not** replace physical Windows GPU/VDD or physical Android device testing. All items requiring real hardware are explicitly marked **UNVERIFIED (Requires Real Hardware)** below.

---

## 1. Automated Verification Results (Executed & Passed)

| Suite | Environment | Command | Result | Coverage |
|---|---|---|---|---|
| Web Asset Minifier Check | Debian / CI | `python3 scripts/minify-web.py --check` | **PASS** (24 JS files) | AST/token round-trip & syntax validation of all `web/*.js` |
| Web & Core JS Unit Tests | Debian / CI | `node --test tests/*.test.mjs` | **PASS** (51 / 51) | Client ID, SDP/HEVC/Opus codec, i18n, input pacing, `0x09` cross-display button release, `32:9` / vertical / actual negative-coord / custom workspace layout, 25–400% zoom/pan & letterbox inverse mapping, rotation unprojection, shared bitrate plan, SemVer 2.0.0 Stable/Beta selection, ECDSA P-256 verification & tamper/wrong-key rejection |
| C++20 VDD Ownership Unit Tests | Debian (GCC 14.2 `-Wall -Wextra -Werror`) + Windows CTest | `test_vdd_ownership` | **PASS** (41 checks) | External VDD protection, per-`clientId` create/reuse on reconnect, cross-client deletion protection, 1..4 slot limit & slot reclamation |
| C++20 Updater Policy Unit Tests | Debian (GCC 14.2 `-Wall -Wextra -Werror`) + Windows CTest | `test_updater_extend` | **PASS** (33 checks) | SemVer 2.0.0 prerelease numeric ordering (`beta.2 < beta.10 < rc.1 < stable`), Stable vs Beta filtering, no downgrade, HTTPS + GitHub repo URL allowlist (rejecting upstream `updates.tailremote.com`), ASN.1 DER -> raw 64-byte ECDSA P-256 signature conversion |
| Release Manifest Signing Round-Trip | Debian / CI | `node scripts/generate-latest-json.mjs --require-sign` + `openssl dgst -sha256 -verify` | **PASS** (`Verified OK`) | End-to-end ECDSA P-256 signing & verification of `update-manifest.json` and `SHA256SUMS.txt` |
| Android JVM Unit Tests | Debian / CI | `./gradlew testDebugUnitTest` | **PASS** | `HostAllowlistTest` (Tailscale MagicDNS / 100.64.0.0/10 / fd7a:115c:a1e0::/48 / private LAN opt-in / scheme blocking / origin-checked JS bridge), `UpdatePolicyTest` (SemVer 2.0.0, Stable/Beta, no downgrade, JCA ECDSA P-256 verification, SHA-256) |
| Android Lint | Debian / CI | `./gradlew lintDebug` | **PASS** (0 errors) | Security, API compatibility, manifest & WebView lint checks |
| Android Release Signed APK | Debian / CI | `./gradlew assembleRelease` + `apksigner verify` | **PASS** (`659 KB`, v2+v3 signed) | Release keystore signed, R8 minified & resource shrunk |
| Windows x64 Build, CTest & HTTP Contract | GitHub Actions `windows-latest` | `windows/build.ps1` + `ctest` + `test_http_contract.py` + `windows/release.ps1` | Verified via CI run (see GitHub Actions link in release summary) | MSVC Release x64 build, 19 Windows CTest targets (including `test_input` `0x09`, `test_vdd_ownership`, `test_updater_extend`, `test_privileged_boundaries`), HTTP raw-socket security contract, Setup.exe + Portable.zip packaging |

---

## 2. Performance Targets vs. Current Measurements

| Metric | Optimization Target | Measured Status |
|---|---|---|
| Android Release APK Size | ≤ 10 MB | **659 KB (0.66 MB)** — PASS (measured locally) |
| Windows Setup.exe / Portable.zip Size | Lightweight native (< 1 MB class) | Measured in Windows CI release job |
| Dual-Stream 2× 1080p60 | Primary target (HW encode preferred) | **UNVERIFIED (Requires Real Windows GPU + Client Hardware)** |
| Single-Stream 4K60 / 120Hz | Advanced capability target | **UNVERIFIED (Requires Real Windows GPU + 4K/120Hz Display)** |
| Windows Host RAM (Idle / 1-Stream / 2-Stream) | ~30 MB / ~100 MB / ~200 MB | **UNVERIFIED (Requires Real Windows Hardware)** |
| LAN End-to-End Latency | ≤ 40 ms | **UNVERIFIED (Requires Real Windows + Client Hardware)** |

---

## 3. Real-Hardware Verification Checklist (UNVERIFIED — Must Run on Physical Devices)

### Windows Host (Physical GPU + MttVDD)
- [ ] **UNVERIFIED**: Install `TailRemote_Extend-0.1.0-beta.1-windows-x64-setup.exe` and test `TailRemote_Extend-0.1.0-beta.1-windows-x64.zip` portable launch on Windows 10/11 x64 with Secure Boot **enabled**.
- [ ] **UNVERIFIED**: Verify MttVDD v26.12.3 download, SHA-256 & Authenticode (`MttVDD.dll`, `MttVDD.cat`) verification, and automatic extended virtual display creation on first connect.
- [ ] **UNVERIFIED**: Confirm pre-existing third-party virtual displays are marked external and never removed.
- [ ] **UNVERIFIED**: Confirm reconnect with same viewer reuses existing extended display and preserves open window positions.
- [ ] **UNVERIFIED**: Hot-switch Primary / Extended / Specific / All Displays and zoom 25%–400% / Fit / 1:1; verify Windows Settings confirms zero changes to physical monitor resolution, DPI scaling, refresh rate, or topology.
- [ ] **UNVERIFIED**: Verify 2× 1080p60 dual-stream Workspace (`3840×1080` 32:9 horizontal, vertical, actual Windows topology with negative coordinates & mixed DPIs like 100% + 150%, rotated display).
- [ ] **UNVERIFIED**: Drag a Windows window smoothly across the boundary from Primary to Extended display and release (verify zero cursor warp-back and no stuck mouse button).
- [ ] **UNVERIFIED**: Test multi-device independent virtual displays (2–4 clients) and verify capacity error (`409 vdd-limit-reached`) past 4 virtual displays.
- [ ] **UNVERIFIED**: Verify hardware encoder selection (NVENC / AMF / Intel QSV), VRAM/CPU/RAM usage, single audio stream (no echo/duplicate audio), and software fallback.
- [ ] **UNVERIFIED**: Verify Tailscale Serve HTTPS (`*.ts.net:7443`), MagicDNS, `100.x` IP, same-LAN direct vs cross-network DERP relay, and LAN Direct passcode auth.
- [ ] **UNVERIFIED**: 30+ minute continuous stability soak test with network switch / sleep / lock-screen / Remote Unlock recovery.
- [ ] **UNVERIFIED**: Test Windows auto-updater against a live Beta/Stable GitHub Release (verify ECDSA P-256 signature verification, SHA-256 check, active-session confirmation prompt, portable rollback on forced failure, and rejection of tampered manifest/signature).

### Android Companion App (`com.hmy0901.tailremote.extend`)
- [ ] **UNVERIFIED**: Install signed `TailRemote_Extend-0.1.0-beta.1-android-release.apk` on Samsung Galaxy Tab S9 and Galaxy S25 Ultra.
- [ ] **UNVERIFIED**: Verify external Tailscale app launch (`com.tailscale.ipn`), connection to `https://<host>.ts.net:7443`, and blocking of untrusted URLs / invalid TLS certificates.
- [ ] **UNVERIFIED**: Verify immersive fullscreen, landscape/portrait rotation without dropping WebRTC session, Samsung DeX freeform window resize, Keep Screen On, and background/foreground + Wi-Fi/5G reconnect.
- [ ] **UNVERIFIED**: Verify hardware keyboard, external mouse, S Pen hover/pointer, pinch-to-zoom (25%–400%), clipboard sync, and dual-stream hardware H.264/HEVC decode (check Decoder Diagnostics & H.264 fallback).
- [ ] **UNVERIFIED**: Test Android in-app Stable/Beta updater (manual check, channel toggle, signature/SHA-256 verification, system package installer confirmation dialog with matching release keystore).
