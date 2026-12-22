#include "../../shared/InputModes.h"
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
bool near(double a, double b, double eps = 1e-2) {
    return std::fabs(a - b) <= eps;
}
} // namespace

int main() {
    using namespace tv::layout;
    using namespace tv::input;

    std::vector<DisplayInfo> dual = {
        {"d1", "Primary", 0, 0, 1920, 1080, 1920, 1080, 96, 0, 60, true, false, false},
        {"d2", "Extended", 1920, 0, 1920, 1080, 1920, 1080, 96, 0, 60, false, true, true},
    };
    auto ws = computeWorkspaceLayout(dual, ViewMode::All, Arrangement::Horizontal);
    float panX = 0.0f, panY = 0.0f;
    computeViewportRects(ws, 1920.0f, 1080.0f, ZoomMode::Fit, 1.0f, panX, panY);

    // 1. RDP mode: tap moves cursor to exact position & clicks left
    TouchGestureController ctrl;
    ctrl.settings.mode = OpMode::RdpTouch;
    ctrl.onDown(ws, 1920, 1080, {1, 480, 540}, 100);
    auto tapUp = ctrl.onUp(ws, {1, 480, 540}, 150);
    expect(tapUp.size() == 3, "RDP tap emits Move + Down + Up");
    expect(tapUp[0].kind == InputActionKind::Move && tapUp[0].displayId == "d1" && near(tapUp[0].u, 0.5), "RDP tap exact coord");
    expect(tapUp[1].kind == InputActionKind::ButtonDown && tapUp[1].button == 0, "RDP tap LMB down");
    expect(tapUp[2].kind == InputActionKind::ButtonUp && tapUp[2].button == 0, "RDP tap LMB up");

    // 2. RDP mode: long-press emits right click at touch location
    ctrl.onDown(ws, 1920, 1080, {1, 1440, 540}, 200);
    auto rmb = ctrl.tickTimers(ws, 600);
    expect(rmb.size() == 2 && rmb[0].displayId == "d2" && rmb[0].button == 2 && rmb[1].button == 2, "RDP long-press RMB on d2");
    auto afterRmb = ctrl.onUp(ws, {1, 1440, 540}, 650);
    expect(afterRmb.empty(), "no trailing LMB after long-press RMB");

    // 3. RDP mode: cross-display drag emits 0x09 buttonUpNoWarp on drag origin session
    ctrl.onDown(ws, 1920, 1080, {1, 500, 540}, 1000);
    auto drag1 = ctrl.onMove(ws, 1920, 1080, {1, 600, 540}, 1020);
    expect(ctrl.isDragging() && ctrl.dragOriginDisplayId() == "d1", "RDP drag starts on d1");
    expect(drag1.size() >= 2 && drag1[0].kind == InputActionKind::ButtonDown, "RDP drag sends LMB down");
    auto drag2 = ctrl.onMove(ws, 1920, 1080, {1, 1400, 540}, 1050);
    expect(drag2.size() == 1 && drag2[0].displayId == "d2", "RDP drag moves onto d2");
    auto dragEnd = ctrl.onUp(ws, {1, 1400, 540}, 1080);
    expect(dragEnd.size() == 1 && dragEnd[0].kind == InputActionKind::ButtonUpNoWarp && dragEnd[0].displayId == "d1",
           "cross-display release emits buttonUpNoWarp on origin d1");

    // 4. TeamViewer mode: relative move, lift + re-touch NEVER jumps cursor
    ctrl.reset();
    ctrl.settings.mode = OpMode::TeamViewerTouch;
    ctrl.settings.teamViewerSensitivity = 1.0f;
    ctrl.settings.teamViewerAccel = false;
    ctrl.cursorVx = 480.0f;
    ctrl.cursorVy = 540.0f;
    ctrl.cursorInitialized = true;

    ctrl.onDown(ws, 1920, 1080, {1, 100, 300}, 2000);
    auto tvMove = ctrl.onMove(ws, 1920, 1080, {1, 140, 300}, 2016);
    expect(!tvMove.empty() && tvMove[0].kind == InputActionKind::Move, "TeamViewer move emitted");
    expect(near(ctrl.cursorVx, 520.0, 0.5) && near(ctrl.cursorVy, 540.0, 0.5), "TeamViewer moved relatively (+40px)");
    auto tvUp = ctrl.onUp(ws, {1, 140, 300}, 2030);
    expect(tvUp.empty(), "TeamViewer drag release does not click");

    // Re-touch far away (1500, 400): cursor MUST stay at (520, 540)
    ctrl.onDown(ws, 1920, 1080, {1, 1500, 400}, 2200);
    expect(near(ctrl.cursorVx, 520.0, 0.5) && near(ctrl.cursorVy, 540.0, 0.5), "TeamViewer re-touch does not jump");
    auto tvTap = ctrl.onUp(ws, {1, 1500, 400}, 2240);
    expect(tvTap.size() == 3 && tvTap[0].displayId == "d1", "TeamViewer tap clicks at current cursor (not finger)");

    // 5. TeamViewer double-tap-and-hold drag
    ctrl.onDown(ws, 1920, 1080, {1, 1500, 400}, 2350);
    expect(ctrl.isDragging(), "TeamViewer double-tap-hold enters drag");
    auto tvDragEnd = ctrl.onUp(ws, {1, 1550, 420}, 2400);
    expect(!tvDragEnd.empty() && tvDragEnd[0].kind == InputActionKind::ButtonUp, "TeamViewer drag releases button");

    // 6. Two-finger pinch zoom & scroll
    ctrl.reset();
    ctrl.settings.mode = OpMode::RdpTouch;
    ctrl.onDown(ws, 1920, 1080, {1, 500, 500}, 3000);
    ctrl.onDown(ws, 1920, 1080, {2, 600, 500}, 3010);
    auto pinch = ctrl.onMove(ws, 1920, 1080, {2, 700, 500}, 3025);
    expect(!pinch.empty() && pinch[0].kind == InputActionKind::ZoomAt && pinch[0].zoomFactor > 1.5f, "2-finger pinch zoom");

    ctrl.reset();
    ctrl.onDown(ws, 1920, 1080, {1, 500, 500}, 3200);
    ctrl.onDown(ws, 1920, 1080, {2, 600, 500}, 3210);
    auto scr = ctrl.onMove(ws, 1920, 1080, {1, 500, 520}, 3225);
    ctrl.onMove(ws, 1920, 1080, {2, 600, 520}, 3225);
    expect(!scr.empty() && scr[0].kind == InputActionKind::Wheel, "2-finger scroll wheel");

    // 7. Three-finger pan
    ctrl.reset();
    ctrl.onDown(ws, 1920, 1080, {1, 400, 500}, 3500);
    ctrl.onDown(ws, 1920, 1080, {2, 500, 500}, 3505);
    ctrl.onDown(ws, 1920, 1080, {3, 600, 500}, 3510);
    auto pan = ctrl.onMove(ws, 1920, 1080, {1, 430, 500}, 3525);
    expect(!pan.empty() && pan[0].kind == InputActionKind::PanBy && pan[0].dx > 0.0f, "3-finger pan");

    // 8. Wire encoders including 0x18 latency ping/pong
    auto mm = wire::encodeMouseMove(0, 0.5, 0.25, 42);
    expect(mm.size() == 10 && mm[0] == 0x01u, "encodeMouseMove size & opcode");
    auto mb = wire::encodeMouseButton(true, 0, 2, 1.0, 0.0, 7);
    expect(mb.size() == 11 && mb[0] == 0x02u && mb[2] == 2u, "encodeMouseButton");
    auto nw = wire::encodeButtonUpNoWarp(0, 0);
    expect(nw.size() == 3 && nw[0] == 0x09u, "encodeButtonUpNoWarp");
    auto ping = wire::encodeLatencyPing(123456789ULL);
    expect(ping.size() == 9 && ping[0] == 0x18u, "encodeLatencyPing");
    uint8_t pong[tv::cursor::kLatencyPingResponseSize]{};
    tv::cursor::encodeLatencyPong(123456789ULL, 987654321ULL, pong);
    uint64_t ct = 0, ht = 0;
    expect(tv::cursor::decodeLatencyPong(pong, sizeof(pong), ct, ht) && ct == 123456789ULL && ht == 987654321ULL,
           "decodeLatencyPong roundtrip");

    std::printf("test_input_modes: %d checks PASSED\n", g_passed);
    return 0;
}
