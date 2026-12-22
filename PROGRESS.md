# TailRemote_Extend Progress Tracker

## Baseline & Repository State
- **Upstream Repository**: `https://github.com/LewisOrton/tailremote` (`upstream` remote)
- **Target Fork Repository**: `https://github.com/hmy0901/TailRemote_Extend` (`origin` remote, public)
- **License**: GNU Affero General Public License v3.0 (AGPL-3.0) — preserved with full original history & third-party notices
- **Upstream Baseline Commit**: `f35f2523b973c085f096e1505306072e11428e99` (`Update README installer sizes for v2.4.0`, matches upstream `main` HEAD)
- **Branches**: `main` (preserved clean baseline until verified merge), `develop` (active integration branch)
- **Release Signing Keys (outside repo)**:
  - ECDSA P-256 Manifest Signing Public Key SHA-256: `3090fe464fdf5e014660a2833c3b3137f13376f23f1ad083ea1ee00fc6d5ce87`
  - Android Release Keystore Cert SHA-256: `56:13:EF:7C:13:6F:86:CA:62:D7:A2:5C:5D:D3:8D:62:0A:A8:86:BA:A5:E0:FB:15:0E:AF:4C:E1:68:DB:17:4B`
  - Private keys stored exclusively under `~/.config/tailremote-extend/keys/` (`0600`), never committed or logged.

## Completed Milestones
- [x] **Stage 1 — Baseline & Environment Audit**
  - Verified `gh` auth (`hmy0901`, scopes `gist, read:org, repo, workflow`) and confirmed `hmy0901/TailRemote_Extend` does not yet exist.
  - Cloned full upstream history from `LewisOrton/tailremote` (`upstream`), created `develop` branch.
  - Verified local toolchains: Node `v22.24.0`, Python `3.13.5`, GCC `14.2.0`, OpenSSL `3.5.9`, JDK 17, Android SDK (`android-36`, `build-tools/35.0.0`), Gradle `8.11.1` wrapper cache.
  - Baseline tests executed:
    - `python3 scripts/minify-web.py --check` -> **PASS** (21 JS files verified)
    - `node --test tests/*.test.mjs` -> **PASS** (37/37 passed)
  - Audited upstream source paths: `VirtualDisplay.cpp`, `VirtualDisplayPackage.cpp`, `DisplayModes.cpp`, `Host.cpp`, `HostAuth.cpp`, `HostRoutes.cpp`, `HostSessionRoutes.cpp`, `rtc/Session.cpp`, `rtc/Input.cpp`, `rtc/RtcMedia.cpp`, `updater/Updater.cpp`, `updater/UpdaterApply.cpp`, `web/app.js`, `web/session.js`, `web/zoom.js`, `web/input.js`, `web/input-sender.js`, `web/panels.js`, `tailrtc/include/tailrtc.h`.

## In Progress
- [ ] **Stage 2 — Windows Host Multi-Display VDD Ownership & Multi-Session Coordination**
- [ ] **Stage 3 — Multi-Stream Web Viewer, 32:9 Workspace Layout, 25–400% Zoom/Pan & Cross-Display Input**
- [ ] **Stage 4 — Stable / Beta Signed Auto-Update System (Windows + Android + Policy)**
- [ ] **Stage 5 — Android Kotlin WebView App (`com.hmy0901.tailremote.extend`)**
- [ ] **Stage 6 — Reproducible CI Workflows, Security/Secret Audit & Automated Test Suite**
- [ ] **Stage 7 — GitHub Repo Creation, CI Verification & `v0.1.0-beta.1` Pre-Release**

## Real-Hardware Verification Blockers (Debian Host)
- Windows physical GPU (NVENC/AMF/QSV), live MttVDD driver install/attach/detach, live Windows DPI/multi-monitor topology, and physical Android devices (Tab S9 / S25 Ultra / DeX / S Pen) cannot be directly exercised on this Debian build host.
- All such items are explicitly tracked in the real-hardware verification checklist and will never be reported as hardware-verified.

## Next Steps
1. Implement `VirtualDisplayOwnership.h`, multi-display VDD management, and multi-session/shared-budget/cross-display-input support in Windows Host.
2. Compile and execute portable C++20 unit tests locally on Debian (`g++ -std=c++20`) and register them in `windows/CMakeLists.txt`.
3. Implement Web Viewer multi-session workspace (`workspace-layout.js`, `multi-session.js`), 25–400% zoom/pan, and Stable/Beta updater UI.
