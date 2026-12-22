# TailRemote_Extend Progress Tracker

## Baseline & Repository State
- **Upstream Repository**: `https://github.com/LewisOrton/tailremote` (`upstream` remote)
- **Target Fork Repository**: `https://github.com/hmy0901/TailRemote_Extend` (`origin` remote, public)
- **License**: GNU Affero General Public License v3.0 (AGPL-3.0) — preserved with full original history & third-party notices
- **Upstream Baseline Commit**: `f35f2523b973c085f096e1505306072e11428e99` (`Update README installer sizes for v2.4.0`, matches upstream `main` HEAD)
- **Branches**: `main` (ready for fast-forward merge after CI pass), `develop` (active integration branch)
- **Release Signing Keys (outside repo)**:
  - ECDSA P-256 Manifest Signing Public Key SHA-256: `3090fe464fdf5e014660a2833c3b3137f13376f23f1ad083ea1ee00fc6d5ce87`
  - Android Release Keystore Cert SHA-256: `56:13:EF:7C:13:6F:86:CA:62:D7:A2:5C:5D:D3:8D:62:0A:A8:86:BA:A5:E0:FB:15:0E:AF:4C:E1:68:DB:17:4B`

## Completed Milestones
- [x] **Stage 1 — Baseline & Environment Audit**
  - Upstream cloned with full Git history (`upstream` -> `LewisOrton/tailremote`), `develop` branch created.
  - Baseline verified (`minify-web.py`: 21 JS PASS; `node --test`: 37/37 PASS).
- [x] **Stage 2 — Windows Host Multi-Display VDD Ownership & Multi-Session Coordination** (`067e623`)
  - Implemented `VirtualDisplayOwnership.h`, multi-display MttVDD attach/detach/mode isolation, topology fields (`x/y/dpi/rotation`), multi-session coexistence, shared bitrate budgeting, paused hidden stream capture, `0x09` cross-display button release, and `release-inputs`.
  - Verified `test_vdd_ownership` (41 C++20 checks PASS on GCC 14.2 `-Wall -Wextra -Werror`).
- [x] **Stage 3 — Multi-Stream Web Viewer, Workspace Layout & 25–400% Client Zoom** (`179f407`)
  - Implemented `workspace-layout.js`, `multi-session.js`, 32:9 horizontal / vertical / actual negative-coord / custom arrangements, 25–400% client zoom/pan without mutating Windows display settings, auto-extend on connect, single audio owner, and cross-display drag routing.
  - Verified `minify-web.py --check` (23 JS PASS) and `node --test` (47/47 PASS).
- [x] **Stage 4 — Stable / Beta Cryptographically Signed Auto-Update System** (`6e906e4`)
  - Implemented `shared/UpdatePolicy.h`, `web/updater-policy.js`, Windows CNG ECDSA P-256 verification (`UpdaterApply.cpp`), GitHub Releases Stable/Beta fetcher (`Updater.cpp`), active-session install guard, portable backup/rollback, and `generate-latest-json.mjs` signer.
  - Verified `test_updater_extend` (33 C++20 checks PASS), `node --test` (51/51 PASS), `minify-web.py` (24 JS PASS), OpenSSL ECDSA P-256 sign/verify round-trip (`Verified OK`).
- [x] **Stage 5 — Android Kotlin + System WebView App (`com.hmy0901.tailremote.extend`)**
  - Built complete Android app with Gradle 8.11.1 wrapper, `HostAllowlist`, `UpdatePolicy`, `AppUpdater`, `ConnectionStore`, `WebRtcCodecDiagnostics`, and `MainActivity` (immersive fullscreen, DeX, S Pen, hardware keyboard/mouse, external Tailscale app, strict TLS, origin-checked JS bridge).
  - Verified `./gradlew testDebugUnitTest lintDebug assembleRelease` -> **BUILD SUCCESSFUL**, signed release APK = **659 KB**, `apksigner verify` v2/v3 **PASS**.
- [x] **Stage 6 — CI Workflows, Documentation & Security Audit**
  - Configured reproducible GitHub Actions (`build-windows.yml`, `build-android.yml`, `ci-checks.yml`, `release.yml`) with pinned SHAs, minimal permissions, and PR secret isolation.
  - Updated `README.md`, `CHANGELOG.md`, `THIRD_PARTY_LICENSES.md`, `TEST_REPORT.md`.

## Next Steps (Stage 7)
1. Complete repository & Git history secret/PII scan.
2. Create public GitHub repo `hmy0901/TailRemote_Extend`, set `origin` remote, configure encrypted GitHub Actions signing secrets securely via stdin (no secret output).
3. Push `develop` and `main`, verify Windows x64 + Android + Web CI workflows pass completely.
4. Tag `v0.1.0-beta.1` and publish verified GitHub Pre-release with Setup.exe, Portable.zip, signed Android APK, signed `update-manifest.json` + `.sig`, `SHA256SUMS.txt` + `.sig`, and `TEST_REPORT.md`.
