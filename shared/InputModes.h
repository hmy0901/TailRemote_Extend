#pragma once

#include "CursorProtocol.h"
#include "WorkspaceLayout.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace tv::input {

enum class OpMode : uint8_t {
    DesktopNative = 0,
    RdpTouch = 1,
    TeamViewerTouch = 2,
};

enum class PointerKind : uint8_t {
    Mouse = 0,
    Touch = 1,
    Stylus = 2,
    Touchpad = 3,
};

enum class MouseButton : uint8_t {
    Left = 0,
    Middle = 1,
    Right = 2,
    X1 = 3,
    X2 = 4,
};

namespace wire {

inline void writeLe16(uint8_t* dst, uint16_t v) noexcept {
    dst[0] = static_cast<uint8_t>(v & 0xFFu);
    dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

inline void writeLe32(uint8_t* dst, uint32_t v) noexcept {
    dst[0] = static_cast<uint8_t>(v & 0xFFu);
    dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    dst[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    dst[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

inline void writeLeF32(uint8_t* dst, float v) noexcept {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    writeLe32(dst, bits);
}

inline uint16_t normU16(double norm) noexcept {
    if (!std::isfinite(norm)) return 0;
    return static_cast<uint16_t>(std::lround(std::clamp(norm, 0.0, 1.0) * 65535.0));
}

inline std::vector<uint8_t> encodeMouseMove(uint8_t mods, double u, double v, uint32_t seq) {
    std::vector<uint8_t> p(10);
    p[0] = 0x01u;
    p[1] = mods;
    writeLe16(p.data() + 2, normU16(u));
    writeLe16(p.data() + 4, normU16(v));
    writeLe32(p.data() + 6, seq);
    return p;
}

inline std::vector<uint8_t> encodeMouseButton(bool down, uint8_t mods, uint8_t button, double u, double v, uint32_t seq) {
    std::vector<uint8_t> p(11);
    p[0] = down ? 0x02u : 0x03u;
    p[1] = mods;
    p[2] = button;
    writeLe16(p.data() + 3, normU16(u));
    writeLe16(p.data() + 5, normU16(v));
    writeLe32(p.data() + 7, seq);
    return p;
}

inline std::vector<uint8_t> encodeWheel(uint8_t mods, bool hasPos, double u, double v, float dx, float dy) {
    std::vector<uint8_t> p(15);
    p[0] = 0x04u;
    p[1] = mods;
    p[2] = hasPos ? 0x02u : 0x00u;
    writeLe16(p.data() + 3, normU16(u));
    writeLe16(p.data() + 5, normU16(v));
    writeLeF32(p.data() + 7, dx);
    writeLeF32(p.data() + 11, dy);
    return p;
}

inline std::vector<uint8_t> encodeKey(bool down, uint8_t mods, bool repeat, std::string_view domCode) {
    const size_t n = std::min<size_t>(domCode.size(), 255u);
    std::vector<uint8_t> p(4u + n);
    p[0] = down ? 0x05u : 0x06u;
    p[1] = mods;
    p[2] = repeat ? 1u : 0u;
    p[3] = static_cast<uint8_t>(n);
    if (n > 0) std::memcpy(p.data() + 4, domCode.data(), n);
    return p;
}

inline std::vector<uint8_t> encodeText(std::string_view utf8) {
    const size_t n = std::min<size_t>(utf8.size(), 65535u);
    std::vector<uint8_t> p(3u + n);
    p[0] = 0x07u;
    writeLe16(p.data() + 1, static_cast<uint16_t>(n));
    if (n > 0) std::memcpy(p.data() + 3, utf8.data(), n);
    return p;
}

inline std::vector<uint8_t> encodeButtonUpNoWarp(uint8_t mods, uint8_t button) {
    return {0x09u, mods, button};
}

inline std::vector<uint8_t> encodeLatencyPing(uint64_t clientTsUs) {
    std::vector<uint8_t> p(cursor::kLatencyPingRequestSize);
    cursor::encodeLatencyPing(clientTsUs, p.data());
    return p;
}

} // namespace wire

enum class InputActionKind : uint8_t {
    Move,
    ButtonDown,
    ButtonUp,
    ButtonUpNoWarp,
    Wheel,
    ZoomAt,
    PanBy,
    FollowCursor,
};

struct InputAction {
    InputActionKind kind = InputActionKind::Move;
    std::string displayId;
    uint8_t button = 0;
    double u = 0.0;
    double v = 0.0;
    float dx = 0.0f;
    float dy = 0.0f;
    float zoomFactor = 1.0f;
    float anchorX = 0.0f;
    float anchorY = 0.0f;
};

struct TouchPoint {
    int32_t id = 0;
    float x = 0.0f;
    float y = 0.0f;
};

struct TouchSettings {
    OpMode mode = OpMode::RdpTouch;
    float teamViewerSensitivity = 1.15f; // 0.3 .. 3.0
    bool teamViewerAccel = true;
    bool followCursor = true;
    bool panLock = false;
    uint64_t longPressMs = 350ULL;
    uint64_t doubleTapMs = 280ULL;
    float tapSlopPx = 10.0f;
    float scrollSpeed = 1.5f;
};

class TouchGestureController {
public:
    TouchSettings settings{};
    // Persistent virtual cursor position in workspace viewport coordinates (for TeamViewer mode).
    float cursorVx = 0.0f;
    float cursorVy = 0.0f;
    bool cursorInitialized = false;

    void reset() noexcept {
        activePoints_.clear();
        gestureKind_ = GestureKind::None;
        primaryDown_ = false;
        longPressFired_ = false;
        draggingButton_ = false;
        dragButton_ = 0;
        dragOriginDisplay_.clear();
        lastTapMs_ = 0;
    }

    void ensureCursorInside(const tv::layout::WorkspaceLayout& ws, float viewportW, float viewportH) noexcept {
        if (!cursorInitialized) {
            cursorVx = viewportW * 0.5f;
            cursorVy = viewportH * 0.5f;
            cursorInitialized = true;
        }
        if (ws.workspaceWidth > 0.0f && ws.workspaceHeight > 0.0f && !ws.tiles.empty()) {
            const float minX = ws.originX;
            const float minY = ws.originY;
            const float maxX = ws.originX + ws.workspaceWidth * ws.effectiveScale - 1.0f;
            const float maxY = ws.originY + ws.workspaceHeight * ws.effectiveScale - 1.0f;
            if (maxX >= minX) cursorVx = std::clamp(cursorVx, minX, maxX);
            if (maxY >= minY) cursorVy = std::clamp(cursorVy, minY, maxY);
        }
    }

    std::vector<InputAction> onDown(const tv::layout::WorkspaceLayout& ws,
                                    float viewportW, float viewportH,
                                    const TouchPoint& pt, uint64_t nowMs) {
        std::vector<InputAction> out;
        ensureCursorInside(ws, viewportW, viewportH);

        upsertPoint(pt);
        if (activePoints_.size() == 1) {
            primaryDown_ = true;
            downTimeMs_ = nowMs;
            downX_ = lastX_ = pt.x;
            downY_ = lastY_ = pt.y;
            longPressFired_ = false;
            movedPastSlop_ = false;

            if (settings.panLock) {
                gestureKind_ = GestureKind::Pan;
            } else {
                gestureKind_ = GestureKind::Single;
                // TeamViewer double-tap-and-hold enters drag immediately without jumping cursor.
                const bool withinDoubleTap = (lastTapMs_ > 0 && nowMs >= lastTapMs_ &&
                                              (nowMs - lastTapMs_) <= settings.doubleTapMs);
                const bool nearLastTap = std::hypot(pt.x - lastTapX_, pt.y - lastTapY_) <= settings.tapSlopPx * 3.0f;
                if (settings.mode == OpMode::TeamViewerTouch && withinDoubleTap && nearLastTap) {
                    const auto hit = tv::layout::viewportToDisplay(ws, cursorVx, cursorVy);
                    if (hit.found) {
                        draggingButton_ = true;
                        dragButton_ = static_cast<uint8_t>(MouseButton::Left);
                        dragOriginDisplay_ = hit.displayId;
                        out.push_back({InputActionKind::ButtonDown, hit.displayId, dragButton_, hit.u, hit.v});
                    }
                    lastTapMs_ = 0;
                }
            }
        } else if (activePoints_.size() == 2) {
            releasePendingSingleButton(out);
            gestureKind_ = GestureKind::TwoFinger;
            twoPrevDist_ = pointDistance(activePoints_[0], activePoints_[1]);
            twoPrevMidX_ = (activePoints_[0].x + activePoints_[1].x) * 0.5f;
            twoPrevMidY_ = (activePoints_[0].y + activePoints_[1].y) * 0.5f;
            twoMode_ = TwoFingerMode::Undecided;
        } else if (activePoints_.size() >= 3) {
            releasePendingSingleButton(out);
            gestureKind_ = GestureKind::Pan;
            panPrevMidX_ = averageX();
            panPrevMidY_ = averageY();
        }
        return out;
    }

    std::vector<InputAction> onMove(const tv::layout::WorkspaceLayout& ws,
                                    float viewportW, float viewportH,
                                    const TouchPoint& pt, uint64_t /*nowMs*/) {
        std::vector<InputAction> out;
        ensureCursorInside(ws, viewportW, viewportH);

        const float prevX = lastX_;
        const float prevY = lastY_;
        upsertPoint(pt);

        if (gestureKind_ == GestureKind::Pan) {
            if (activePoints_.size() == 1 && settings.panLock) {
                out.push_back({InputActionKind::PanBy, "", 0, 0, 0, pt.x - prevX, pt.y - prevY});
                lastX_ = pt.x;
                lastY_ = pt.y;
            } else if (activePoints_.size() >= 3) {
                const float mx = averageX();
                const float my = averageY();
                out.push_back({InputActionKind::PanBy, "", 0, 0, 0, mx - panPrevMidX_, my - panPrevMidY_});
                panPrevMidX_ = mx;
                panPrevMidY_ = my;
            }
            return out;
        }

        if (gestureKind_ == GestureKind::TwoFinger && activePoints_.size() >= 2) {
            const float dist = pointDistance(activePoints_[0], activePoints_[1]);
            const float midX = (activePoints_[0].x + activePoints_[1].x) * 0.5f;
            const float midY = (activePoints_[0].y + activePoints_[1].y) * 0.5f;
            const float dDist = dist - twoPrevDist_;
            const float dMidX = midX - twoPrevMidX_;
            const float dMidY = midY - twoPrevMidY_;

            if (twoMode_ == TwoFingerMode::Undecided) {
                if (std::fabs(dDist) > 8.0f && twoPrevDist_ > 1.0f) {
                    twoMode_ = TwoFingerMode::Pinch;
                } else if (std::hypot(dMidX, dMidY) > 6.0f) {
                    twoMode_ = TwoFingerMode::Scroll;
                }
            }
            if (twoMode_ == TwoFingerMode::Pinch && twoPrevDist_ > 1.0f && dist > 1.0f) {
                const float factor = std::clamp(dist / twoPrevDist_, 0.5f, 2.0f);
                out.push_back({InputActionKind::ZoomAt, "", 0, 0, 0, 0, 0, factor, midX, midY});
            } else if (twoMode_ == TwoFingerMode::Scroll) {
                const auto hit = (settings.mode == OpMode::TeamViewerTouch)
                    ? tv::layout::viewportToDisplay(ws, cursorVx, cursorVy)
                    : tv::layout::viewportToDisplay(ws, midX, midY);
                out.push_back({InputActionKind::Wheel, hit.displayId, 0, hit.u, hit.v,
                               -dMidX * settings.scrollSpeed, -dMidY * settings.scrollSpeed});
            }
            twoPrevDist_ = dist;
            twoPrevMidX_ = midX;
            twoPrevMidY_ = midY;
            return out;
        }

        if (gestureKind_ == GestureKind::Single && primaryDown_) {
            const float dx = pt.x - lastX_;
            const float dy = pt.y - lastY_;
            lastX_ = pt.x;
            lastY_ = pt.y;
            const float totalDist = std::hypot(pt.x - downX_, pt.y - downY_);
            if (!movedPastSlop_ && totalDist > settings.tapSlopPx) {
                movedPastSlop_ = true;
                if (settings.mode == OpMode::RdpTouch && !longPressFired_ && !draggingButton_) {
                    // Direct drag in RDP mode begins LMB down at the initial touch position.
                    const auto startHit = tv::layout::viewportToDisplay(ws, downX_, downY_);
                    if (startHit.found) {
                        draggingButton_ = true;
                        dragButton_ = static_cast<uint8_t>(MouseButton::Left);
                        dragOriginDisplay_ = startHit.displayId;
                        out.push_back({InputActionKind::ButtonDown, startHit.displayId, dragButton_, startHit.u, startHit.v});
                    }
                }
            }

            if (settings.mode == OpMode::RdpTouch) {
                const auto hit = tv::layout::viewportToDisplay(ws, pt.x, pt.y);
                if (hit.found) {
                    cursorVx = pt.x;
                    cursorVy = pt.y;
                    out.push_back({InputActionKind::Move, hit.displayId, 0, hit.u, hit.v});
                }
            } else if (settings.mode == OpMode::TeamViewerTouch) {
                // Relative trackpad move: zero jump on re-touch!
                const float rawDist = std::hypot(dx, dy);
                float gain = std::clamp(settings.teamViewerSensitivity, 0.3f, 3.0f);
                if (settings.teamViewerAccel) {
                    gain *= std::clamp(1.0f + rawDist * 0.035f, 1.0f, 2.2f);
                }
                cursorVx += dx * gain;
                cursorVy += dy * gain;
                ensureCursorInside(ws, viewportW, viewportH);
                const auto hit = tv::layout::viewportToDisplay(ws, cursorVx, cursorVy);
                if (hit.found) {
                    out.push_back({InputActionKind::Move, hit.displayId, 0, hit.u, hit.v});
                    if (settings.followCursor) {
                        out.push_back({InputActionKind::FollowCursor, hit.displayId, 0, hit.u, hit.v, cursorVx, cursorVy});
                    }
                }
            }
        }
        return out;
    }

    std::vector<InputAction> tickTimers(const tv::layout::WorkspaceLayout& ws, uint64_t nowMs) {
        std::vector<InputAction> out;
        if (gestureKind_ == GestureKind::Single && primaryDown_ && !movedPastSlop_ && !longPressFired_ && !draggingButton_) {
            if (nowMs >= downTimeMs_ && (nowMs - downTimeMs_) >= settings.longPressMs) {
                longPressFired_ = true;
                const float tx = (settings.mode == OpMode::TeamViewerTouch) ? cursorVx : downX_;
                const float ty = (settings.mode == OpMode::TeamViewerTouch) ? cursorVy : downY_;
                const auto hit = tv::layout::viewportToDisplay(ws, tx, ty);
                if (hit.found) {
                    const uint8_t rmb = static_cast<uint8_t>(MouseButton::Right);
                    out.push_back({InputActionKind::ButtonDown, hit.displayId, rmb, hit.u, hit.v});
                    out.push_back({InputActionKind::ButtonUp, hit.displayId, rmb, hit.u, hit.v});
                }
            }
        }
        return out;
    }

    std::vector<InputAction> onUp(const tv::layout::WorkspaceLayout& ws,
                                  const TouchPoint& pt, uint64_t nowMs) {
        std::vector<InputAction> out;
        removePoint(pt.id);

        if (gestureKind_ == GestureKind::Single) {
            const float tx = (settings.mode == OpMode::TeamViewerTouch) ? cursorVx : pt.x;
            const float ty = (settings.mode == OpMode::TeamViewerTouch) ? cursorVy : pt.y;
            const auto hit = tv::layout::viewportToDisplay(ws, tx, ty);

            if (draggingButton_) {
                if (hit.found && !dragOriginDisplay_.empty() && hit.displayId != dragOriginDisplay_) {
                    // Cross-display drag release: emit 0x09 buttonUpNoWarp on drag origin session!
                    out.push_back({InputActionKind::ButtonUpNoWarp, dragOriginDisplay_, dragButton_, 0, 0});
                } else {
                    const std::string target = hit.found ? hit.displayId : dragOriginDisplay_;
                    out.push_back({InputActionKind::ButtonUp, target, dragButton_, hit.u, hit.v});
                }
                draggingButton_ = false;
                dragOriginDisplay_.clear();
            } else if (!movedPastSlop_ && !longPressFired_ && hit.found) {
                const uint8_t lmb = static_cast<uint8_t>(MouseButton::Left);
                if (settings.mode == OpMode::RdpTouch) {
                    cursorVx = tx;
                    cursorVy = ty;
                }
                out.push_back({InputActionKind::Move, hit.displayId, 0, hit.u, hit.v});
                out.push_back({InputActionKind::ButtonDown, hit.displayId, lmb, hit.u, hit.v});
                out.push_back({InputActionKind::ButtonUp, hit.displayId, lmb, hit.u, hit.v});
                lastTapMs_ = nowMs;
                lastTapX_ = pt.x;
                lastTapY_ = pt.y;
            }
            primaryDown_ = false;
            gestureKind_ = GestureKind::None;
        } else if (activePoints_.empty()) {
            gestureKind_ = GestureKind::None;
            primaryDown_ = false;
            twoMode_ = TwoFingerMode::Undecided;
        }
        return out;
    }

    std::vector<InputAction> releaseAll() {
        std::vector<InputAction> out;
        releasePendingSingleButton(out);
        reset();
        return out;
    }

    bool isDragging() const noexcept { return draggingButton_; }
    const std::string& dragOriginDisplayId() const noexcept { return dragOriginDisplay_; }

private:
    enum class GestureKind : uint8_t { None, Single, TwoFinger, Pan };
    enum class TwoFingerMode : uint8_t { Undecided, Pinch, Scroll };

    std::vector<TouchPoint> activePoints_;
    GestureKind gestureKind_ = GestureKind::None;
    TwoFingerMode twoMode_ = TwoFingerMode::Undecided;

    bool primaryDown_ = false;
    bool movedPastSlop_ = false;
    bool longPressFired_ = false;
    bool draggingButton_ = false;
    uint8_t dragButton_ = 0;
    std::string dragOriginDisplay_;

    uint64_t downTimeMs_ = 0;
    float downX_ = 0.0f, downY_ = 0.0f;
    float lastX_ = 0.0f, lastY_ = 0.0f;
    uint64_t lastTapMs_ = 0;
    float lastTapX_ = 0.0f, lastTapY_ = 0.0f;

    float twoPrevDist_ = 0.0f;
    float twoPrevMidX_ = 0.0f, twoPrevMidY_ = 0.0f;
    float panPrevMidX_ = 0.0f, panPrevMidY_ = 0.0f;

    void releasePendingSingleButton(std::vector<InputAction>& out) {
        if (draggingButton_) {
            out.push_back({InputActionKind::ButtonUpNoWarp, dragOriginDisplay_, dragButton_, 0, 0});
            draggingButton_ = false;
            dragOriginDisplay_.clear();
        }
    }

    void upsertPoint(const TouchPoint& pt) {
        for (auto& p : activePoints_) {
            if (p.id == pt.id) {
                p = pt;
                return;
            }
        }
        activePoints_.push_back(pt);
    }

    void removePoint(int32_t id) {
        for (auto it = activePoints_.begin(); it != activePoints_.end(); ++it) {
            if (it->id == id) {
                activePoints_.erase(it);
                return;
            }
        }
    }

    static float pointDistance(const TouchPoint& a, const TouchPoint& b) noexcept {
        return std::hypot(a.x - b.x, a.y - b.y);
    }

    float averageX() const noexcept {
        if (activePoints_.empty()) return 0.0f;
        float sum = 0.0f;
        for (const auto& p : activePoints_) sum += p.x;
        return sum / static_cast<float>(activePoints_.size());
    }

    float averageY() const noexcept {
        if (activePoints_.empty()) return 0.0f;
        float sum = 0.0f;
        for (const auto& p : activePoints_) sum += p.y;
        return sum / static_cast<float>(activePoints_.size());
    }
};

} // namespace tv::input
