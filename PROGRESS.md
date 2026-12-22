# TailRemote_Extend Progress Tracker

## Baseline & Repository State
- **Upstream Repository**: `https://github.com/LewisOrton/tailremote` (`upstream` remote)
- **Target Fork Repository**: `https://github.com/hmy0901/TailRemote_Extend` (`origin` remote, public)
- **License**: GNU Affero General Public License v3.0 (AGPL-3.0) — preserved with full original history & third-party notices
- **Upstream Baseline Commit**: `f35f2523b973c085f096e1505306072e11428e99` (`Update README installer sizes for v2.4.0`, matches upstream `main` HEAD)
- **Branches**: `main` and `develop` (synced, full history preserved, never force-pushed)
- **Published Pre-release**: `v0.1.0-beta.1` (`https://github.com/hmy0901/TailRemote_Extend/releases/tag/v0.1.0-beta.1`, tag commit `bd87cd1618a21d652669d5b5cefc22f1f14d70d5`, `isPrerelease: true`)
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

## Pending Real-Hardware Verification (Before Stable v0.1.0)
- [ ] Physical Windows 11/10 host GPU + MttVDD v26.12.3 install/attach/reuse/detach & physical display non-interference check (see `TEST_REPORT.md`).
- [ ] Multi-display capture & 32:9 side-by-side / mixed-DPI / rotated display streaming + cross-display drag accuracy on real Windows GPU.
- [ ] Physical Android device verification (Samsung Galaxy Tab S9 / S25 Ultra, DeX freeform resize, S Pen hover/button, hardware keyboard/mouse, external Tailscale app handoff).
- [ ] Live end-to-end Stable/Beta auto-update upgrade & portable rollback test across `v0.1.0-beta.1` -> `v0.1.0-beta.2` on physical Windows & Android.
