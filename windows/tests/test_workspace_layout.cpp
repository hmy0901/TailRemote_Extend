#include "../../shared/WorkspaceLayout.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {
int g_passed = 0;
void expect(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        std::exit(1);
    }
    ++g_passed;
}
bool near(double a, double b, double eps = 1e-3) {
    return std::fabs(a - b) <= eps;
}
} // namespace

int main() {
    using namespace tv::layout;

    // 1. Two 1920x1080 displays -> exact 3840x1080 (32:9) horizontal workspace
    std::vector<DisplayInfo> dual = {
        {"d1", "Primary", 0, 0, 1920, 1080, 1920, 1080, 96, 0, 60, true, false, false},
        {"d2", "Extended", 1920, 0, 1920, 1080, 1920, 1080, 96, 0, 60, false, true, true},
    };
    auto wsH = computeWorkspaceLayout(dual, ViewMode::All, Arrangement::Horizontal);
    expect(near(wsH.workspaceWidth, 3840.0) && near(wsH.workspaceHeight, 1080.0), "32:9 horizontal workspace size");
    expect(wsH.tiles.size() == 2, "two tiles in horizontal layout");

    float panX = 0.0f, panY = 0.0f;
    computeViewportRects(wsH, 1920.0f, 1080.0f, ZoomMode::Fit, 1.0f, panX, panY);
    expect(near(wsH.effectiveScale, 0.5), "32:9 fit scale inside 1920x1080 viewport");
    expect(near(wsH.originX, 0.0) && near(wsH.originY, 270.0), "32:9 letterbox vertical centering");

    auto hit1 = viewportToDisplay(wsH, 480.0f, 540.0f);
    expect(hit1.found && hit1.displayId == "d1" && near(hit1.u, 0.5) && near(hit1.v, 0.5), "left tile center hit");
    auto hit2 = viewportToDisplay(wsH, 1440.0f, 540.0f);
    expect(hit2.found && hit2.displayId == "d2" && near(hit2.u, 0.5) && near(hit2.v, 0.5), "right tile center hit");
    auto miss = viewportToDisplay(wsH, 500.0f, 100.0f);
    expect(!miss.found, "letterbox area misses");

    auto ptBack = displayToViewport(wsH, "d2", 0.5, 0.5);
    expect(ptBack.valid && near(ptBack.x, 1440.0) && near(ptBack.y, 540.0), "displayToViewport roundtrip");

    // 2. Vertical stacking -> 1920x2160
    auto wsV = computeWorkspaceLayout(dual, ViewMode::All, Arrangement::Vertical);
    expect(near(wsV.workspaceWidth, 1920.0) && near(wsV.workspaceHeight, 2160.0), "vertical stacking size");

    // 3. Actual topology with negative coordinates & mixed DPI
    std::vector<DisplayInfo> neg = {
        {"left", "Left", -1920, -200, 1920, 1080, 1280, 720, 144, 0, 60, false, false, false},
        {"main", "Main", 0, 0, 2560, 1440, 2560, 1440, 96, 0, 120, true, false, false},
    };
    auto wsA = computeWorkspaceLayout(neg, ViewMode::All, Arrangement::Actual);
    expect(near(wsA.workspaceWidth, 4480.0) && near(wsA.workspaceHeight, 1640.0), "negative coord actual bounds");
    expect(near(wsA.tiles[0].workspaceRect.x, 0.0) && near(wsA.tiles[0].workspaceRect.y, 0.0), "negative tile normalized to 0,0");
    expect(near(wsA.tiles[1].workspaceRect.x, 1920.0) && near(wsA.tiles[1].workspaceRect.y, 200.0), "primary shifted right & down");

    // 4. Custom arrangement
    auto wsC = computeWorkspaceLayout(dual, ViewMode::All, Arrangement::Custom, {{"d1", 500, 100}, {"d2", 0, 0}});
    expect(near(wsC.tiles[0].workspaceRect.x, 500.0) && near(wsC.tiles[1].workspaceRect.x, 0.0), "custom offset applied");

    // 5. Display rotation round-trips (0, 90, 180, 270)
    for (int rot : {0, 90, 180, 270}) {
        double su = 0, sv = 0, tu = 0, tv = 0;
        tileToSourceUv(rot, 0.25, 0.75, su, sv);
        sourceToTileUv(rot, su, sv, tu, tv);
        expect(near(tu, 0.25) && near(tv, 0.75), "rotation uv roundtrip");
    }
    DisplayInfo rotated{"r1", "Portrait", 0, 0, 1920, 1080, 1920, 1080, 96, 90, 60, true, false, false};
    auto wsR = computeWorkspaceLayout({rotated}, ViewMode::Primary, Arrangement::Horizontal);
    expect(near(wsR.workspaceWidth, 1080.0) && near(wsR.workspaceHeight, 1920.0), "90deg rotated effective dims");

    // 6. 25%-400% zoom clamps & zoomAtPoint focal preservation
    expect(near(clampZoom(0.05f), 0.25f) && near(clampZoom(9.0f), 4.0f), "zoom clamped to 25-400%");
    computeViewportRects(wsH, 1920.0f, 1080.0f, ZoomMode::Free, 1.0f, panX, panY);
    auto beforeAnchor = viewportToDisplay(wsH, 1200.0f, 540.0f);
    float newZoom = 1.0f;
    zoomAtPoint(wsH, 1920.0f, 1080.0f, 1.0f, 2.0f, 1200.0f, 540.0f, panX, panY, newZoom);
    computeViewportRects(wsH, 1920.0f, 1080.0f, ZoomMode::Free, newZoom, panX, panY);
    auto afterAnchor = viewportToDisplay(wsH, 1200.0f, 540.0f);
    expect(beforeAnchor.found && afterAnchor.found && beforeAnchor.displayId == afterAnchor.displayId, "zoomAtPoint preserves display");
    expect(near(afterAnchor.u, beforeAnchor.u, 0.01) && near(afterAnchor.v, beforeAnchor.v, 0.01), "zoomAtPoint preserves focal point");

    // 7. ViewMode Extended prefers owned virtual display
    auto extIdx = selectVisibleDisplayIndices(dual, ViewMode::Extended);
    expect(extIdx.size() == 1 && dual[extIdx[0]].id == "d2", "extended picks owned virtual display");

    // 8. 1:1 display mode preserves native scale
    computeViewportRects(wsH, 1920.0f, 1080.0f, ZoomMode::Actual1to1, 0.5f, panX, panY);
    expect(near(wsH.effectiveScale, 1.0), "1:1 scale is exactly 1.0");

    std::printf("test_workspace_layout: %d checks PASSED\n", g_passed);
    return 0;
}
