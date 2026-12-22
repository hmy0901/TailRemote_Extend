#include "../../shared/CursorProtocol.h"
#include <cassert>
#include <cstdio>
#include <cstring>

using namespace tv::cursor;

static int g_checks = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond); return 1; } } while (0)

int main() {
    // 1. Primary display [0, 0, 1920, 1080] center and corners
    {
        auto topLeft = computeCursorStateForBounds(0, 0, true, false, 0, 0, 1920, 1080, 4, 2, true, 1);
        CHECK(topLeft.visible);
        CHECK(topLeft.insideDisplay);
        CHECK(!topLeft.embeddedInVideo);
        CHECK(topLeft.hasHotspot);
        CHECK(topLeft.xU16 == 0);
        CHECK(topLeft.yU16 == 0);
        CHECK(topLeft.hotX == 4 && topLeft.hotY == 2);

        auto bottomRight = computeCursorStateForBounds(1919, 1079, true, false, 0, 0, 1920, 1080);
        CHECK(bottomRight.insideDisplay);
        CHECK(bottomRight.xU16 == 65535);
        CHECK(bottomRight.yU16 == 65535);

        auto outside = computeCursorStateForBounds(2500, 300, true, false, 0, 0, 1920, 1080);
        CHECK(!outside.insideDisplay);
        CHECK(outside.xU16 == 65535); // clamped
    }

    // 2. Extended display with negative virtual desktop coordinates (monitor left of primary)
    {
        auto st = computeCursorStateForBounds(-960, -270, true, false, -1920, -540, 0, 540, 0, 0, false, 42);
        CHECK(st.insideDisplay);
        CHECK(st.visible);
        // (-960 - (-1920)) / 1919 ~= 0.50026 -> ~32785
        CHECK(st.xU16 >= 32750 && st.xU16 <= 32820);
        // (-270 - (-540)) / 1079 ~= 0.25023 -> ~16399
        CHECK(st.yU16 >= 16350 && st.yU16 <= 16450);

        auto outsidePrimary = computeCursorStateForBounds(100, 100, true, false, -1920, -540, 0, 540);
        CHECK(!outsidePrimary.insideDisplay);
    }

    // 3. Mixed DPI secondary display [1920, 0, 4480, 1440]
    {
        auto st = computeCursorStateForBounds(3200, 720, true, true, 1920, 0, 4480, 1440, 10, 12, true, 77);
        CHECK(st.insideDisplay);
        CHECK(st.embeddedInVideo);
        CHECK(st.xU16 >= 32700 && st.xU16 <= 32850);
        CHECK(st.yU16 >= 32700 && st.yU16 <= 32850);
    }

    // 4. Encode / decode round-trip
    {
        CursorState orig = computeCursorStateForBounds(1234, 567, true, false, 0, 0, 1920, 1080, 9, 15, true, 0xBEEFu);
        uint8_t pkt[kCursorStatePacketSize]{};
        const size_t n = encodeCursorState(orig, pkt);
        CHECK(n == 12u);
        CHECK(pkt[0] == 0x17u);

        CursorState decoded{};
        CHECK(decodeCursorState(pkt, n, decoded));
        CHECK(decoded.samePayload(orig));
        CHECK(decoded.seq == 0xBEEFu);

        // Reject truncated or wrong-opcode packets
        CHECK(!decodeCursorState(pkt, 5, decoded));
        pkt[0] = 0x11u;
        CHECK(!decodeCursorState(pkt, n, decoded));
    }

    // 5. Publish tracker deduplication & heartbeat
    {
        CursorPublishTracker tracker;
        auto a = computeCursorStateForBounds(500, 500, true, false, 0, 0, 1920, 1080);
        CHECK(tracker.shouldPublish(a, 1000));
        auto s1 = tracker.commit(a, 1000);
        CHECK(s1.seq == 1);

        // Unchanged inside heartbeat window -> skip
        CHECK(!tracker.shouldPublish(a, 1500));
        // Unchanged past 2000ms heartbeat -> publish
        CHECK(tracker.shouldPublish(a, 3100));
        auto s2 = tracker.commit(a, 3100);
        CHECK(s2.seq == 2);

        // Position change -> immediate publish
        auto b = computeCursorStateForBounds(505, 500, true, false, 0, 0, 1920, 1080);
        CHECK(tracker.shouldPublish(b, 3108));
        auto s3 = tracker.commit(b, 3108);
        CHECK(s3.seq == 3);

        // Moving outside display -> immediate publish, no heartbeat spam while outside
        auto out = computeCursorStateForBounds(2500, 500, true, false, 0, 0, 1920, 1080);
        CHECK(tracker.shouldPublish(out, 3116));
        tracker.commit(out, 3116);
        CHECK(!tracker.shouldPublish(out, 10000));

        // Reset forces next publish
        tracker.reset();
        CHECK(tracker.shouldPublish(out, 10010));
    }

    // 6. Hidden cursor state
    {
        auto hidden = computeCursorStateForBounds(400, 400, false, false, 0, 0, 1920, 1080);
        CHECK(!hidden.visible);
        CHECK(hidden.insideDisplay);
    }

    std::printf("test_cursor_protocol: %d checks PASSED\n", g_checks);
    return 0;
}
