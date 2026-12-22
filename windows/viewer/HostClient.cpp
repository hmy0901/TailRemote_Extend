#include "HostClient.h"
#include "../host/json/Json.h"
#include <windows.h>
#include <winhttp.h>
#include <algorithm>
#include <cstdio>

namespace tv::viewer {
namespace {

std::wstring utf8ToW(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string stripIpv6Brackets(std::string h) {
    if (h.size() >= 2 && h.front() == '[' && h.back() == ']') {
        return h.substr(1, h.size() - 2);
    }
    return h;
}

std::string extractCookieToken(const std::string& setCookieHeader) {
    const size_t pos = setCookieHeader.find("tr_direct=");
    if (pos == std::string::npos) return {};
    const size_t start = pos + 10;
    const size_t end = setCookieHeader.find(';', start);
    return setCookieHeader.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

std::string wToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

} // namespace

void HostClient::setEndpoint(const ParsedUrl& parsed) {
    parsed_ = parsed;
    cookie_.clear();
}

std::string HostClient::originHeader() const {
    const bool isDefaultPort = (parsed_.isHttps && parsed_.port == 443) ||
                               (!parsed_.isHttps && parsed_.port == 80);
    if (isDefaultPort) {
        return parsed_.scheme + "://" + parsed_.host;
    }
    return parsed_.scheme + "://" + parsed_.host + ":" + std::to_string(parsed_.port);
}

std::string HostClient::baseUrl() const {
    return originHeader();
}

HostClient::HttpReply HostClient::request(const wchar_t* method, const std::string& path,
                                          const std::string& jsonBody, bool includeOrigin) {
    HttpReply rep{};
    if (!parsed_.valid) {
        rep.error = "Invalid host endpoint";
        return rep;
    }

    HINTERNET session = WinHttpOpen(L"TailRemote_Extend-NativeViewer/0.2",
                                    WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0);
    if (!session) {
        rep.error = "WinHttpOpen failed";
        return rep;
    }
    WinHttpSetTimeouts(session, 5000, 6000, 8000, 12000);

    const std::wstring hostW = utf8ToW(stripIpv6Brackets(parsed_.host));
    HINTERNET conn = WinHttpConnect(session, hostW.c_str(), static_cast<INTERNET_PORT>(parsed_.port), 0);
    if (!conn) {
        WinHttpCloseHandle(session);
        rep.error = "Cannot connect to host";
        return rep;
    }

    const DWORD flags = parsed_.isHttps ? WINHTTP_FLAG_SECURE : 0;
    const std::wstring pathW = utf8ToW(path);
    HINTERNET req = WinHttpOpenRequest(conn, method, pathW.c_str(), nullptr,
                                       WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!req) {
        WinHttpCloseHandle(conn);
        WinHttpCloseHandle(session);
        rep.error = "WinHttpOpenRequest failed";
        return rep;
    }

    // SECURITY: Never set SECURITY_FLAG_IGNORE_* on HTTPS requests.
    std::wstring headers = L"Accept: application/json\r\n";
    if (!jsonBody.empty()) {
        headers += L"Content-Type: application/json\r\n";
    }
    if (includeOrigin) {
        headers += L"Origin: " + utf8ToW(originHeader()) + L"\r\n";
    }
    if (!cookie_.empty()) {
        headers += L"Cookie: tr_direct=" + utf8ToW(cookie_) + L"\r\n";
    }

    const void* bodyPtr = jsonBody.empty() ? WINHTTP_NO_REQUEST_DATA : jsonBody.data();
    const DWORD bodyLen = static_cast<DWORD>(jsonBody.size());
    const BOOL sent = WinHttpSendRequest(req, headers.c_str(), static_cast<DWORD>(headers.size()),
                                         const_cast<void*>(bodyPtr), bodyLen, bodyLen, 0) &&
                      WinHttpReceiveResponse(req, nullptr);
    if (!sent) {
        const DWORD err = GetLastError();
        char buf[64]{};
        std::snprintf(buf, sizeof(buf), "HTTP request failed (err %lu)", static_cast<unsigned long>(err));
        rep.error = buf;
    } else {
        DWORD status = 0, sLen = sizeof(status);
        if (WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                nullptr, &status, &sLen, nullptr)) {
            rep.status = static_cast<int>(status);
        }
        DWORD cookieLen = 0;
        WinHttpQueryHeaders(req, WINHTTP_QUERY_SET_COOKIE, nullptr, nullptr, &cookieLen, nullptr);
        if (GetLastError() == ERROR_INSUFFICIENT_BUFFER && cookieLen > 0) {
            std::wstring cw(cookieLen / sizeof(wchar_t) + 1, L'\0');
            if (WinHttpQueryHeaders(req, WINHTTP_QUERY_SET_COOKIE, nullptr, cw.data(), &cookieLen, nullptr)) {
                rep.setCookie = wToUtf8(cw);
            }
        }
        char buf[8192];
        DWORD read = 0;
        while (WinHttpReadData(req, buf, sizeof(buf), &read) && read > 0) {
            rep.body.append(buf, read);
            if (rep.body.size() > 4u * 1024u * 1024u) break;
        }
        rep.ok = (rep.status >= 200 && rep.status < 300);
    }

    WinHttpCloseHandle(req);
    WinHttpCloseHandle(conn);
    WinHttpCloseHandle(session);
    return rep;
}

HostStatus HostClient::fetchStatus() {
    HostStatus st{};
    const auto rep = request(L"GET", "/api/status");
    st.httpStatus = rep.status;
    if (rep.status == 401) {
        st.authRequired = true;
        st.error = "Authentication required";
        return st;
    }
    if (!rep.ok) {
        st.error = rep.error.empty() ? ("HTTP " + std::to_string(rep.status)) : rep.error;
        return st;
    }
    auto doc = tv::JsonDoc::parse(rep.body);
    if (!doc || !doc.root().isObject()) {
        st.error = "Invalid /api/status JSON";
        return st;
    }
    const auto root = doc.root();
    st.ok = true;
    st.hostName = root.str("name");
    st.version = root.str("version");
    st.virtualDisplayDriverInstalled = root.boolean("virtualDisplayDriverInstalled", false);
    if (root["extendCapabilities"].isObject()) {
        st.maxVirtualDisplays = static_cast<int>(root["extendCapabilities"].i64("maxVirtualDisplays", 4));
    }
    if (root["codecs"].isArray()) {
        root["codecs"].forEachArray([&](tv::JsonVal c) {
            if (c.isString() && (c.str() == "H265" || c.str() == "HEVC")) st.hevcSupported = true;
        });
    }
    if (root["displays"].isArray()) {
        root["displays"].forEachArray([&](tv::JsonVal d) {
            if (!d.isObject()) return;
            tv::layout::DisplayInfo info{};
            info.id = d.str("id");
            info.name = d.str("name", info.id);
            info.x = static_cast<int>(d.i64("x", 0));
            info.y = static_cast<int>(d.i64("y", 0));
            info.pixelWidth = static_cast<int>(d.i64("pixelWidth", d.i64("width", 1920)));
            info.pixelHeight = static_cast<int>(d.i64("pixelHeight", d.i64("height", 1080)));
            info.logicalWidth = static_cast<int>(d.i64("width", info.pixelWidth));
            info.logicalHeight = static_cast<int>(d.i64("height", info.pixelHeight));
            info.dpi = static_cast<int>(d.i64("dpi", 96));
            info.rotation = static_cast<int>(d.i64("rotation", 0));
            info.refreshRate = static_cast<int>(d.i64("refreshRate", 60));
            info.primary = d.boolean("primary", false);
            info.isVirtual = d.boolean("isVirtual", false);
            info.ownedByExtend = d.boolean("ownedByTailRemoteExtend", false);
            st.displays.push_back(std::move(info));
        });
    }
    return st;
}

bool HostClient::authenticateDirect(const std::string& passcode, std::string& errOut) {
    auto doc = tv::MutJsonDoc::object();
    doc.root().set("token", passcode);
    const auto rep = request(L"POST", "/api/auth", doc.dump(), true);
    if (!rep.ok) {
        auto errDoc = tv::JsonDoc::parse(rep.body);
        errOut = (errDoc && errDoc.root().isObject() && !errDoc.root().str("error").empty())
            ? errDoc.root().str("error")
            : ("Authentication failed (HTTP " + std::to_string(rep.status) + ")");
        return false;
    }
    const std::string tok = extractCookieToken(rep.setCookie);
    if (!tok.empty()) cookie_ = tok;
    return true;
}

VirtualDisplayResult HostClient::createOrReuseVirtualDisplay(const std::string& clientId, int width, int height,
                                                             bool hiDpi, bool keepOnDisconnect) {
    VirtualDisplayResult out{};
    auto doc = tv::MutJsonDoc::object();
    doc.root().set("clientId", clientId)
              .set("width", width)
              .set("height", height)
              .set("hiDPI", hiDpi)
              .set("keepOnDisconnect", keepOnDisconnect);
    const auto rep = request(L"POST", "/api/displays", doc.dump(), true);
    out.httpStatus = rep.status;
    auto parsed = tv::JsonDoc::parse(rep.body);
    if (!rep.ok) {
        if (parsed && parsed.root().isObject()) {
            out.error = parsed.root().str("error");
            out.errorCode = parsed.root().str("code");
        }
        if (out.error.empty()) out.error = "HTTP " + std::to_string(rep.status);
        return out;
    }
    if (parsed && parsed.root().isObject()) {
        out.ok = true;
        out.displayId = parsed.root().str("id");
        out.created = parsed.root().boolean("created", false);
        out.reused = parsed.root().boolean("reused", false);
    }
    return out;
}

bool HostClient::removeVirtualDisplay(const std::string& displayId, const std::string& clientId, std::string& errOut) {
    const std::string path = "/api/displays/" + displayId + (clientId.empty() ? "" : ("?clientId=" + clientId));
    const auto rep = request(L"DELETE", path, "", true);
    if (!rep.ok) {
        auto parsed = tv::JsonDoc::parse(rep.body);
        errOut = (parsed && parsed.root().isObject()) ? parsed.root().str("error") : rep.error;
        return false;
    }
    return true;
}

OfferResult HostClient::sendOffer(const std::string& offerSdp, const std::string& displayId,
                                  const std::string& clientId, int fps, const std::string& profile,
                                  bool audio, bool preferH265, bool multiDevice, int maxBitrateMbps) {
    OfferResult out{};
    auto doc = tv::MutJsonDoc::object();
    doc.root().set("sdp", offerSdp)
              .set("displayID", displayId)
              .set("clientId", clientId)
              .set("fps", fps <= 0 ? 60 : fps)
              .set("maxBitrateMbps", std::clamp(maxBitrateMbps, 1, 50))
              .set("profile", profile.empty() ? "low-latency" : profile)
              .set("audio", audio)
              .set("showCursor", false)
              .set("multiDevice", multiDevice)
              .set("preferredCodec", preferH265 ? "H265" : "H264");
    const auto rep = request(L"POST", "/api/offer", doc.dump(), true);
    out.httpStatus = rep.status;
    auto parsed = tv::JsonDoc::parse(rep.body);
    if (!rep.ok) {
        if (parsed && parsed.root().isObject()) out.error = parsed.root().str("error");
        if (out.error.empty()) out.error = rep.error.empty() ? ("HTTP " + std::to_string(rep.status)) : rep.error;
        return out;
    }
    if (!parsed || !parsed.root().isObject()) {
        out.error = "Invalid /api/offer response";
        return out;
    }
    out.sessionId = parsed.root().str("sessionID");
    out.answerSdp = parsed.root().str("sdp");
    out.ok = !out.sessionId.empty() && !out.answerSdp.empty();
    return out;
}

bool HostClient::updateStream(const std::string& sessionId, int fps, const std::string& profile,
                              bool paused, bool showCursor, std::string* errOut) {
    auto doc = tv::MutJsonDoc::object();
    doc.root().set("fps", fps <= 0 ? 60 : fps)
              .set("profile", profile.empty() ? "low-latency" : profile)
              .set("paused", paused)
              .set("showCursor", showCursor);
    const auto rep = request(L"POST", "/api/sessions/" + sessionId + "/stream", doc.dump(), true);
    if (!rep.ok && errOut) *errOut = rep.error.empty() ? ("HTTP " + std::to_string(rep.status)) : rep.error;
    return rep.ok;
}

bool HostClient::switchDisplay(const std::string& sessionId, const std::string& displayId, std::string* errOut) {
    auto doc = tv::MutJsonDoc::object();
    doc.root().set("displayId", displayId);
    const auto rep = request(L"POST", "/api/sessions/" + sessionId + "/display", doc.dump(), true);
    if (!rep.ok && errOut) *errOut = rep.error.empty() ? ("HTTP " + std::to_string(rep.status)) : rep.error;
    return rep.ok;
}

RemoteSessionStats HostClient::fetchSessionStats(const std::string& sessionId) {
    RemoteSessionStats out{};
    const auto rep = request(L"GET", "/api/sessions/" + sessionId + "/stats");
    if (!rep.ok) return out;
    auto doc = tv::JsonDoc::parse(rep.body);
    if (!doc || !doc.root().isObject()) return out;
    const auto r = doc.root();
    out.ok = true;
    out.captureFpsActual = r.num("captureFpsActual", 0.0);
    out.encodeFpsActual = r.num("encodeFpsActual", 0.0);
    out.tailrtcRttMs = r.num("tailrtcRttMs", 0.0);
    const double capFrames = static_cast<double>(r.i64("captureFrames", 0));
    const double encFrames = static_cast<double>(r.i64("framesEncoded", 0));
    if (capFrames > 0.0) out.avgCaptureMs = (r.num("totalCaptureTime", 0.0) / capFrames) * 1000.0;
    if (encFrames > 0.0) out.avgEncodeMs = (r.num("totalEncodeTime", 0.0) / encFrames) * 1000.0;
    out.hostRamMb = r.num("hostProcessRamMB", 0.0);
    out.hostVramMb = r.num("hostGpuVramMB", 0.0);
    out.targetBitrate = static_cast<int>(r.i64("targetBitrate", 0));
    out.framesDroppedStale = static_cast<int>(r.i64("framesDroppedStale", 0));
    out.encoderImplementation = r.str("encoderImplementation");
    out.captureMode = r.str("captureMode");
    out.networkPath = r.str("networkPath");
    out.powerEfficientEncoder = r.boolean("powerEfficientEncoder", false);
    return out;
}

bool HostClient::closeSession(const std::string& sessionId) {
    if (sessionId.empty()) return true;
    const auto rep = request(L"DELETE", "/api/sessions/" + sessionId, "", true);
    return rep.ok;
}

bool HostClient::getClipboard(std::string& textOut) {
    const auto rep = request(L"GET", "/api/clipboard");
    if (!rep.ok) return false;
    auto doc = tv::JsonDoc::parse(rep.body);
    if (!doc || !doc.root().isObject()) return false;
    textOut = doc.root().str("text");
    return true;
}

bool HostClient::setClipboard(const std::string& text) {
    auto doc = tv::MutJsonDoc::object();
    doc.root().set("text", text);
    const auto rep = request(L"POST", "/api/clipboard", doc.dump(), true);
    return rep.ok;
}

} // namespace tv::viewer
