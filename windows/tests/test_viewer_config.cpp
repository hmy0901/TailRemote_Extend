#include "../viewer/ViewerConfig.h"
#include "../viewer/ViewerHooks.h"
#include <cstdio>

using namespace tv::viewer;

static int g_checks = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond); return 1; } } while (0)

int main() {
    // 1. Host allowlist (Tailscale MagicDNS, CGNAT, ULA, opt-in LAN HTTPS; blocks HTTP/file/evil)
    {
        auto p1 = parseViewerUrl("https://my-pc.tail1234.ts.net/");
        CHECK(p1.valid && p1.host == "my-pc.tail1234.ts.net" && p1.port == 443);

        auto p2 = parseViewerUrl("https://100.101.102.103:8443/display/DISPLAY1");
        CHECK(p2.valid && p2.host == "100.101.102.103" && p2.port == 8443);

        auto p3 = parseViewerUrl("https://[fd7a:115c:a1e0::1]:443/");
        CHECK(p3.valid);

        auto lanOk = parseViewerUrl("https://192.168.1.25:8443/", true);
        CHECK(lanOk.valid);
        auto lanBlocked = parseViewerUrl("https://192.168.1.25:8443/", false);
        CHECK(!lanBlocked.valid);

        CHECK(!parseViewerUrl("http://my-pc.tail1234.ts.net/").valid);
        CHECK(!parseViewerUrl("file:///C:/Windows/System32/cmd.exe").valid);
        CHECK(!parseViewerUrl("javascript:alert(1)").valid);
        CHECK(!parseViewerUrl("https://evil.example.com/").valid);
        CHECK(!parseViewerUrl("https://user@my-pc.tail1234.ts.net/").valid);

        CHECK(isSameOriginUrl("https://my-pc.tail1234.ts.net/api/status", p1.originKey));
        CHECK(!isSameOriginUrl("https://other.tail1234.ts.net/api/status", p1.originKey));
    }

    // 2. Capture hook state machine (focus loss safety, Alt+Tab/Win forwarding, release hotkey)
    {
        CaptureHookState st{};
        st.releaseHotkey = parseReleaseHotkey("Ctrl+Alt+Pause");
        CHECK(st.releaseHotkey.ctrl && st.releaseHotkey.alt && st.releaseHotkey.vk == 0x13u);

        // Cannot capture without foreground focus
        st.setCapture(true);
        CHECK(!st.captureActive);

        st.onFocusGained();
        st.setCapture(true);
        CHECK(st.captureActive);

        // Win and Alt+Tab forwarded while captured
        CHECK(st.evaluateKey(0x5Bu, true, false, false, false, false) == InterceptAction::ForwardToRemote);
        CHECK(st.evaluateKey(0x09u, true, false, true, false, false) == InterceptAction::ForwardToRemote);
        // Normal typing passes through
        CHECK(st.evaluateKey('A', true, false, false, false, false) == InterceptAction::PassThrough);

        // Release hotkey immediately releases capture
        CHECK(st.evaluateKey(0x13u, true, true, true, false, false) == InterceptAction::ReleaseCapture);
        CHECK(!st.captureActive);

        // Focus loss releases capture safely
        st.setCapture(true);
        CHECK(st.captureActive);
        st.onFocusLost();
        CHECK(!st.captureActive);
        CHECK(st.evaluateKey(0x5Bu, true, false, false, false, false) == InterceptAction::PassThrough);
    }

    // 3. Favorites & history management
    {
        ViewerConfig cfg;
        cfg.addOrTouchHost("https://pc1.tail1.ts.net:443/", "Office PC", true);
        cfg.addOrTouchHost("https://pc2.tail1.ts.net:443/", "Lab PC", false);
        CHECK(cfg.hosts.size() == 2);
        CHECK(cfg.hosts[0].label == "Lab PC");
        CHECK(cfg.toggleFavorite("https://pc2.tail1.ts.net:443/"));
        cfg.addOrTouchHost("https://pc1.tail1.ts.net:443/");
        CHECK(cfg.hosts[0].label == "Office PC" && cfg.hosts[0].favorite);
    }

    std::printf("test_viewer_config: %d checks PASSED\n", g_checks);
    return 0;
}
