#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace tv::layout {

enum class ViewMode : uint8_t {
    Primary = 0,
    Extended = 1,
    Single = 2,
    All = 3,
};

enum class Arrangement : uint8_t {
    Horizontal = 0,
    Vertical = 1,
    Actual = 2,
    Custom = 3,
};

enum class ZoomMode : uint8_t {
    Fit = 0,
    Actual1to1 = 1,
    Free = 2,
};

inline constexpr float kMinZoom = 0.25f;
inline constexpr float kMaxZoom = 4.0f;

struct DisplayInfo {
    std::string id;
    std::string name;
    int x = 0;
    int y = 0;
    int pixelWidth = 1920;
    int pixelHeight = 1080;
    int logicalWidth = 1920;
    int logicalHeight = 1080;
    int dpi = 96;
    int rotation = 0; // 0, 90, 180, 270 clockwise
    int refreshRate = 60;
    bool primary = false;
    bool isVirtual = false;
    bool ownedByExtend = false;
};

struct CustomOffset {
    std::string displayId;
    int offsetX = 0;
    int offsetY = 0;
};

struct RectF {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;

    float right() const noexcept { return x + w; }
    float bottom() const noexcept { return y + h; }
    bool contains(float px, float py) const noexcept {
        return px >= x && px < (x + w) && py >= y && py < (y + h);
    }
};

struct TileLayout {
    size_t displayIndex = 0;
    std::string displayId;
    std::string name;
    int rotation = 0;
    bool primary = false;
    bool isVirtual = false;
    int sourceWidth = 0;
    int sourceHeight = 0;
    RectF workspaceRect; // In workspace pixels (e.g., 3840x1080 for side-by-side 2x 1080p)
    RectF viewportRect;  // In client viewport pixels after Fit/1:1/Free zoom & pan
};

struct WorkspaceLayout {
    float workspaceWidth = 0.0f;
    float workspaceHeight = 0.0f;
    float baseScale = 1.0f;     // Scale factor converting workspace px -> viewport px at zoom=1.0
    float effectiveScale = 1.0f;
    float originX = 0.0f;       // Viewport X of workspace (0,0)
    float originY = 0.0f;       // Viewport Y of workspace (0,0)
    std::vector<TileLayout> tiles;
};

struct DisplayHit {
    bool found = false;
    size_t displayIndex = 0;
    std::string displayId;
    double u = 0.0; // Normalized [0,1] in source display buffer coordinates
    double v = 0.0;
};

struct PointF {
    bool valid = false;
    float x = 0.0f;
    float y = 0.0f;
};

inline int normalizeRotation(int deg) noexcept {
    int r = deg % 360;
    if (r < 0) r += 360;
    if (r >= 45 && r < 135) return 90;
    if (r >= 135 && r < 225) return 180;
    if (r >= 225 && r < 315) return 270;
    return 0;
}

inline void effectiveDimensions(const DisplayInfo& d, int& outW, int& outH) noexcept {
    const int pw = std::max(1, d.pixelWidth);
    const int ph = std::max(1, d.pixelHeight);
    const int rot = normalizeRotation(d.rotation);
    if (rot == 90 || rot == 270) {
        outW = ph;
        outH = pw;
    } else {
        outW = pw;
        outH = ph;
    }
}

inline float clampZoom(float z) noexcept {
    if (!std::isfinite(z)) return 1.0f;
    return std::clamp(z, kMinZoom, kMaxZoom);
}

// Converts rotated tile-local normalized coords (tu, tv) in [0,1] to source buffer (u, v).
inline void tileToSourceUv(int rotation, double tu, double tv, double& outU, double& outV) noexcept {
    tu = std::clamp(tu, 0.0, 1.0);
    tv = std::clamp(tv, 0.0, 1.0);
    switch (normalizeRotation(rotation)) {
    case 90:
        outU = tv;
        outV = 1.0 - tu;
        break;
    case 180:
        outU = 1.0 - tu;
        outV = 1.0 - tv;
        break;
    case 270:
        outU = 1.0 - tv;
        outV = tu;
        break;
    case 0:
    default:
        outU = tu;
        outV = tv;
        break;
    }
}

// Converts source buffer normalized coords (u, v) in [0,1] to rotated tile-local (tu, tv).
inline void sourceToTileUv(int rotation, double u, double v, double& outTu, double& outTv) noexcept {
    u = std::clamp(u, 0.0, 1.0);
    v = std::clamp(v, 0.0, 1.0);
    switch (normalizeRotation(rotation)) {
    case 90:
        outTu = 1.0 - v;
        outTv = u;
        break;
    case 180:
        outTu = 1.0 - u;
        outTv = 1.0 - v;
        break;
    case 270:
        outTu = v;
        outTv = 1.0 - u;
        break;
    case 0:
    default:
        outTu = u;
        outTv = v;
        break;
    }
}

inline std::vector<size_t> selectVisibleDisplayIndices(const std::vector<DisplayInfo>& displays,
                                                       ViewMode mode,
                                                       const std::string& singleDisplayId = "") {
    std::vector<size_t> out;
    if (displays.empty()) return out;

    if (mode == ViewMode::All) {
        out.reserve(displays.size());
        for (size_t i = 0; i < displays.size(); ++i) out.push_back(i);
        return out;
    }
    if (mode == ViewMode::Single && !singleDisplayId.empty()) {
        for (size_t i = 0; i < displays.size(); ++i) {
            if (displays[i].id == singleDisplayId) {
                out.push_back(i);
                return out;
            }
        }
    }
    if (mode == ViewMode::Extended) {
        // Prefer owned extended virtual display, then any virtual, then first non-primary.
        for (size_t i = 0; i < displays.size(); ++i) {
            if (displays[i].isVirtual && displays[i].ownedByExtend) {
                out.push_back(i);
                return out;
            }
        }
        for (size_t i = 0; i < displays.size(); ++i) {
            if (displays[i].isVirtual) {
                out.push_back(i);
                return out;
            }
        }
        for (size_t i = 0; i < displays.size(); ++i) {
            if (!displays[i].primary) {
                out.push_back(i);
                return out;
            }
        }
    }
    // Primary (or fallback)
    for (size_t i = 0; i < displays.size(); ++i) {
        if (displays[i].primary) {
            out.push_back(i);
            return out;
        }
    }
    out.push_back(0);
    return out;
}

inline const CustomOffset* findCustomOffset(const std::vector<CustomOffset>& offsets, const std::string& id) noexcept {
    for (const auto& o : offsets) {
        if (o.displayId == id) return &o;
    }
    return nullptr;
}

// Computes workspace tile layout (never mutating Windows display settings or DPI).
inline WorkspaceLayout computeWorkspaceLayout(const std::vector<DisplayInfo>& displays,
                                              ViewMode mode,
                                              Arrangement arrangement,
                                              const std::vector<CustomOffset>& customOffsets = {},
                                              const std::string& singleDisplayId = "") {
    WorkspaceLayout ws{};
    const auto indices = selectVisibleDisplayIndices(displays, mode, singleDisplayId);
    if (indices.empty()) return ws;

    ws.tiles.reserve(indices.size());
    if (indices.size() == 1 || arrangement == Arrangement::Horizontal) {
        float cursorX = 0.0f;
        float maxH = 0.0f;
        for (size_t idx : indices) {
            const auto& d = displays[idx];
            int ew = 0, eh = 0;
            effectiveDimensions(d, ew, eh);
            TileLayout t{};
            t.displayIndex = idx;
            t.displayId = d.id;
            t.name = d.name;
            t.rotation = normalizeRotation(d.rotation);
            t.primary = d.primary;
            t.isVirtual = d.isVirtual;
            t.sourceWidth = std::max(1, d.pixelWidth);
            t.sourceHeight = std::max(1, d.pixelHeight);
            t.workspaceRect = {cursorX, 0.0f, static_cast<float>(ew), static_cast<float>(eh)};
            cursorX += static_cast<float>(ew);
            maxH = std::max(maxH, static_cast<float>(eh));
            ws.tiles.push_back(std::move(t));
        }
        ws.workspaceWidth = cursorX;
        ws.workspaceHeight = maxH;
    } else if (arrangement == Arrangement::Vertical) {
        float cursorY = 0.0f;
        float maxW = 0.0f;
        for (size_t idx : indices) {
            const auto& d = displays[idx];
            int ew = 0, eh = 0;
            effectiveDimensions(d, ew, eh);
            TileLayout t{};
            t.displayIndex = idx;
            t.displayId = d.id;
            t.name = d.name;
            t.rotation = normalizeRotation(d.rotation);
            t.primary = d.primary;
            t.isVirtual = d.isVirtual;
            t.sourceWidth = std::max(1, d.pixelWidth);
            t.sourceHeight = std::max(1, d.pixelHeight);
            t.workspaceRect = {0.0f, cursorY, static_cast<float>(ew), static_cast<float>(eh)};
            cursorY += static_cast<float>(eh);
            maxW = std::max(maxW, static_cast<float>(ew));
            ws.tiles.push_back(std::move(t));
        }
        ws.workspaceWidth = maxW;
        ws.workspaceHeight = cursorY;
    } else {
        // Actual Windows topology or Custom arrangement: normalize minX/minY to (0,0)
        // to handle negative monitor coordinates cleanly.
        bool first = true;
        int minX = 0, minY = 0, maxX = 0, maxY = 0;
        float autoCursorX = 0.0f;
        struct RawTile {
            size_t idx;
            int x;
            int y;
            int w;
            int h;
        };
        std::vector<RawTile> raw;
        raw.reserve(indices.size());
        for (size_t idx : indices) {
            const auto& d = displays[idx];
            int ew = 0, eh = 0;
            effectiveDimensions(d, ew, eh);
            int px = d.x;
            int py = d.y;
            if (arrangement == Arrangement::Custom) {
                if (const auto* co = findCustomOffset(customOffsets, d.id)) {
                    px = co->offsetX;
                    py = co->offsetY;
                } else {
                    px = static_cast<int>(autoCursorX);
                    py = 0;
                }
            }
            autoCursorX += static_cast<float>(ew);
            raw.push_back({idx, px, py, ew, eh});
            if (first) {
                first = false;
                minX = px;
                minY = py;
                maxX = px + ew;
                maxY = py + eh;
            } else {
                minX = std::min(minX, px);
                minY = std::min(minY, py);
                maxX = std::max(maxX, px + ew);
                maxY = std::max(maxY, py + eh);
            }
        }
        for (const auto& rt : raw) {
            const auto& d = displays[rt.idx];
            TileLayout t{};
            t.displayIndex = rt.idx;
            t.displayId = d.id;
            t.name = d.name;
            t.rotation = normalizeRotation(d.rotation);
            t.primary = d.primary;
            t.isVirtual = d.isVirtual;
            t.sourceWidth = std::max(1, d.pixelWidth);
            t.sourceHeight = std::max(1, d.pixelHeight);
            t.workspaceRect = {
                static_cast<float>(rt.x - minX),
                static_cast<float>(rt.y - minY),
                static_cast<float>(rt.w),
                static_cast<float>(rt.h),
            };
            ws.tiles.push_back(std::move(t));
        }
        ws.workspaceWidth = static_cast<float>(std::max(1, maxX - minX));
        ws.workspaceHeight = static_cast<float>(std::max(1, maxY - minY));
    }
    return ws;
}

inline void computeViewportRects(WorkspaceLayout& ws,
                                 float viewportW,
                                 float viewportH,
                                 ZoomMode zoomMode,
                                 float zoom,
                                 float& panX,
                                 float& panY) noexcept {
    if (ws.workspaceWidth <= 0.0f || ws.workspaceHeight <= 0.0f || viewportW <= 0.0f || viewportH <= 0.0f) {
        ws.effectiveScale = 1.0f;
        ws.originX = 0.0f;
        ws.originY = 0.0f;
        return;
    }
    const float fitScale = std::min(viewportW / ws.workspaceWidth, viewportH / ws.workspaceHeight);
    ws.baseScale = fitScale;

    if (zoomMode == ZoomMode::Fit) {
        ws.effectiveScale = fitScale;
        panX = 0.0f;
        panY = 0.0f;
    } else if (zoomMode == ZoomMode::Actual1to1) {
        ws.effectiveScale = 1.0f;
    } else {
        ws.effectiveScale = clampZoom(zoom);
    }

    const float contentW = ws.workspaceWidth * ws.effectiveScale;
    const float contentH = ws.workspaceHeight * ws.effectiveScale;

    if (contentW <= viewportW) {
        panX = 0.0f;
    } else {
        const float maxPanX = (contentW - viewportW) * 0.5f;
        panX = std::clamp(panX, -maxPanX, maxPanX);
    }
    if (contentH <= viewportH) {
        panY = 0.0f;
    } else {
        const float maxPanY = (contentH - viewportH) * 0.5f;
        panY = std::clamp(panY, -maxPanY, maxPanY);
    }

    ws.originX = (viewportW - contentW) * 0.5f + panX;
    ws.originY = (viewportH - contentH) * 0.5f + panY;

    for (auto& t : ws.tiles) {
        t.viewportRect = {
            ws.originX + t.workspaceRect.x * ws.effectiveScale,
            ws.originY + t.workspaceRect.y * ws.effectiveScale,
            t.workspaceRect.w * ws.effectiveScale,
            t.workspaceRect.h * ws.effectiveScale,
        };
    }
}

// Adjusts pan so the point (anchorX, anchorY) in viewport coordinates remains stationary while zooming.
inline void zoomAtPoint(const WorkspaceLayout& ws,
                        float viewportW,
                        float viewportH,
                        float oldZoom,
                        float newZoom,
                        float anchorX,
                        float anchorY,
                        float& panX,
                        float& panY,
                        float& outZoom) noexcept {
    const float oz = std::max(0.001f, oldZoom);
    const float nz = clampZoom(newZoom);
    const float contentW0 = ws.workspaceWidth * oz;
    const float contentH0 = ws.workspaceHeight * oz;
    const float ox0 = (viewportW - contentW0) * 0.5f + panX;
    const float oy0 = (viewportH - contentH0) * 0.5f + panY;

    const float wx = (anchorX - ox0) / oz;
    const float wy = (anchorY - oy0) / oz;

    const float contentW1 = ws.workspaceWidth * nz;
    const float contentH1 = ws.workspaceHeight * nz;
    panX = anchorX - wx * nz - (viewportW - contentW1) * 0.5f;
    panY = anchorY - wy * nz - (viewportH - contentH1) * 0.5f;
    outZoom = nz;

    if (contentW1 <= viewportW) panX = 0.0f;
    else {
        const float maxPanX = (contentW1 - viewportW) * 0.5f;
        panX = std::clamp(panX, -maxPanX, maxPanX);
    }
    if (contentH1 <= viewportH) panY = 0.0f;
    else {
        const float maxPanY = (contentH1 - viewportH) * 0.5f;
        panY = std::clamp(panY, -maxPanY, maxPanY);
    }
}

inline DisplayHit viewportToDisplay(const WorkspaceLayout& ws, float vx, float vy) noexcept {
    DisplayHit hit{};
    if (ws.tiles.empty() || ws.effectiveScale <= 0.0f) return hit;

    const float wx = (vx - ws.originX) / ws.effectiveScale;
    const float wy = (vy - ws.originY) / ws.effectiveScale;
    for (const auto& t : ws.tiles) {
        if (t.workspaceRect.contains(wx, wy)) {
            const double tu = (t.workspaceRect.w > 0.0f)
                ? static_cast<double>(wx - t.workspaceRect.x) / static_cast<double>(t.workspaceRect.w)
                : 0.0;
            const double tv = (t.workspaceRect.h > 0.0f)
                ? static_cast<double>(wy - t.workspaceRect.y) / static_cast<double>(t.workspaceRect.h)
                : 0.0;
            hit.found = true;
            hit.displayIndex = t.displayIndex;
            hit.displayId = t.displayId;
            tileToSourceUv(t.rotation, tu, tv, hit.u, hit.v);
            return hit;
        }
    }
    return hit;
}

inline PointF displayToViewport(const WorkspaceLayout& ws, const std::string& displayId, double u, double v) noexcept {
    PointF pt{};
    for (const auto& t : ws.tiles) {
        if (t.displayId == displayId) {
            double tu = 0.0, tv = 0.0;
            sourceToTileUv(t.rotation, u, v, tu, tv);
            pt.valid = true;
            pt.x = t.viewportRect.x + static_cast<float>(tu) * t.viewportRect.w;
            pt.y = t.viewportRect.y + static_cast<float>(tv) * t.viewportRect.h;
            return pt;
        }
    }
    return pt;
}

inline void followCursorPan(const WorkspaceLayout& ws,
                            float viewportW,
                            float viewportH,
                            float cursorVx,
                            float cursorVy,
                            float marginPx,
                            float& panX,
                            float& panY) noexcept {
    if (viewportW <= 0.0f || viewportH <= 0.0f) return;
    const float m = std::min(marginPx, std::min(viewportW, viewportH) * 0.25f);
    if (cursorVx < m) panX += (m - cursorVx);
    else if (cursorVx > viewportW - m) panX -= (cursorVx - (viewportW - m));
    if (cursorVy < m) panY += (m - cursorVy);
    else if (cursorVy > viewportH - m) panY -= (cursorVy - (viewportH - m));

    const float contentW = ws.workspaceWidth * ws.effectiveScale;
    const float contentH = ws.workspaceHeight * ws.effectiveScale;
    if (contentW <= viewportW) panX = 0.0f;
    else {
        const float maxPanX = (contentW - viewportW) * 0.5f;
        panX = std::clamp(panX, -maxPanX, maxPanX);
    }
    if (contentH <= viewportH) panY = 0.0f;
    else {
        const float maxPanY = (contentH - viewportH) * 0.5f;
        panY = std::clamp(panY, -maxPanY, maxPanY);
    }
}

} // namespace tv::layout
