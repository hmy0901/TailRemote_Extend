#pragma once

#include "ViewerConfig.h"
#include "../../shared/WorkspaceLayout.h"
#include <string>
#include <vector>

namespace tv::viewer {

struct HostStatus {
    bool ok = false;
    bool authRequired = false;
    int httpStatus = 0;
    std::string error;
    std::string hostName;
    std::string version;
    bool virtualDisplayDriverInstalled = false;
    bool hevcSupported = false;
    int maxVirtualDisplays = 4;
    std::vector<tv::layout::DisplayInfo> displays;
};

struct OfferResult {
    bool ok = false;
    int httpStatus = 0;
    std::string error;
    std::string sessionId;
    std::string answerSdp;
};

struct RemoteSessionStats {
    bool ok = false;
    double captureFpsActual = 0.0;
    double encodeFpsActual = 0.0;
    double tailrtcRttMs = 0.0;
    double avgCaptureMs = 0.0;
    double avgEncodeMs = 0.0;
    double hostRamMb = 0.0;
    double hostVramMb = 0.0;
    int targetBitrate = 0;
    int framesDroppedStale = 0;
    std::string encoderImplementation;
    std::string captureMode;
    std::string networkPath;
    bool powerEfficientEncoder = false;
};

struct VirtualDisplayResult {
    bool ok = false;
    int httpStatus = 0;
    std::string error;
    std::string errorCode;
    std::string displayId;
    bool created = false;
    bool reused = false;
};

class HostClient {
public:
    HostClient() = default;

    void setEndpoint(const ParsedUrl& parsed);
    void setDirectCookie(const std::string& cookie) { cookie_ = cookie; }
    std::string originHeader() const;
    std::string baseUrl() const;
    bool isHttps() const noexcept { return parsed_.isHttps; }
    const ParsedUrl& endpoint() const noexcept { return parsed_; }

    HostStatus fetchStatus();
    bool authenticateDirect(const std::string& passcode, std::string& errOut);
    VirtualDisplayResult createOrReuseVirtualDisplay(const std::string& clientId, int width, int height,
                                                     bool hiDpi = false, bool keepOnDisconnect = true);
    bool removeVirtualDisplay(const std::string& displayId, const std::string& clientId, std::string& errOut);
    OfferResult sendOffer(const std::string& offerSdp, const std::string& displayId,
                          const std::string& clientId, int fps, const std::string& profile,
                          bool audio, bool preferH265, bool multiDevice = true, int maxBitrateMbps = 40);
    bool updateStream(const std::string& sessionId, int fps, const std::string& profile,
                      bool paused, bool showCursor = false, std::string* errOut = nullptr);
    bool switchDisplay(const std::string& sessionId, const std::string& displayId, std::string* errOut = nullptr);
    RemoteSessionStats fetchSessionStats(const std::string& sessionId);
    bool closeSession(const std::string& sessionId);
    bool getClipboard(std::string& textOut);
    bool setClipboard(const std::string& text);

private:
    struct HttpReply {
        bool ok = false;
        int status = 0;
        std::string body;
        std::string setCookie;
        std::string error;
    };

    HttpReply request(const wchar_t* method, const std::string& path,
                      const std::string& jsonBody = "", bool includeOrigin = false);

    ParsedUrl parsed_{};
    std::string cookie_;
};

} // namespace tv::viewer
