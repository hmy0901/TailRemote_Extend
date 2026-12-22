#pragma once

#include "ViewerConfig.h"
#include <cstdint>

namespace tv::viewer {

enum class InterceptAction : uint8_t {
    PassThrough = 0,
    ForwardToRemote = 1,
    ReleaseCapture = 2,
};

// Pure decision engine for keyboard capture mode in Windows Native Viewer.
// NOTE: Standard WH_KEYBOARD_LL cannot capture Windows SAS (Ctrl+Alt+Del);
// that action must always go through the Host Service API.
struct CaptureHookState {
    bool captureActive = false;
    bool viewerForeground = false;
    HotkeySpec releaseHotkey{};

    void setCapture(bool active) noexcept {
        captureActive = active && viewerForeground;
    }

    void onFocusLost() noexcept {
        viewerForeground = false;
        captureActive = false;
    }

    void onFocusGained() noexcept {
        viewerForeground = true;
    }

    InterceptAction evaluateKey(uint32_t vk, bool isKeyDown,
                                bool ctrlDown, bool altDown, bool shiftDown, bool winDown) noexcept {
        if (!captureActive || !viewerForeground) return InterceptAction::PassThrough;
        if (isKeyDown && matchesReleaseHotkey(releaseHotkey, vk, ctrlDown, altDown, shiftDown, winDown)) {
            captureActive = false;
            return InterceptAction::ReleaseCapture;
        }
        // Intercept Win keys and Alt+Tab while capture is active so they control the remote desktop.
        constexpr uint32_t kVkTab = 0x09u;
        constexpr uint32_t kVkLWin = 0x5Bu;
        constexpr uint32_t kVkRWin = 0x5Cu;
        constexpr uint32_t kVkEscape = 0x1Bu;
        if (vk == kVkLWin || vk == kVkRWin) return InterceptAction::ForwardToRemote;
        if (altDown && (vk == kVkTab || vk == kVkEscape)) return InterceptAction::ForwardToRemote;
        if (winDown) return InterceptAction::ForwardToRemote;
        return InterceptAction::PassThrough;
    }
};

} // namespace tv::viewer
