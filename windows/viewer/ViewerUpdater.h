#pragma once

#include "../../shared/UpdatePolicy.h"
#include <string>

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <vector>
#endif

namespace tv::viewer {

struct ViewerUpdateStatus {
    bool checked = false;
    bool updateAvailable = false;
    bool verified = false;
    std::string currentVersion;
    std::string availableVersion;
    std::string channel = "beta";
    std::string downloadUrl;
    std::string expectedSha256;
    std::string releaseUrl;
    std::string error;
};

#ifdef _WIN32
inline std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

inline bool fetchHttpsText(const std::string& url, std::string& bodyOut, std::string& errOut) {
    bodyOut.clear();
    if (!tv::updater::policy::isApprovedReleaseAssetUrl(url)) {
        errOut = "Blocked untrusted update URL";
        return false;
    }
    std::wstring wurl = utf8ToWide(url);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256]{};
    wchar_t path[2048]{};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc)) {
        errOut = "Invalid update URL";
        return false;
    }
    HINTERNET session = WinHttpOpen(L"TailRemote_Extend-Viewer/0.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
    if (!session) { errOut = "WinHttpOpen failed"; return false; }
    HINTERNET conn = WinHttpConnect(session, host, uc.nPort ? uc.nPort : INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!conn) { WinHttpCloseHandle(session); errOut = "WinHttpConnect failed"; return false; }
    HINTERNET req = WinHttpOpenRequest(conn, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                                       WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!req) { WinHttpCloseHandle(conn); WinHttpCloseHandle(session); errOut = "WinHttpOpenRequest failed"; return false; }
    bool ok = WinHttpSendRequest(req, L"Accept: application/vnd.github+json\r\n", static_cast<DWORD>(-1),
                                 WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
              WinHttpReceiveResponse(req, nullptr);
    if (ok) {
        DWORD status = 0, len = sizeof(status);
        if (!WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 nullptr, &status, &len, nullptr) || status != 200) {
            errOut = "HTTP error checking updates";
            ok = false;
        }
    } else {
        errOut = "Network error checking updates";
    }
    if (ok) {
        char buf[8192];
        DWORD read = 0;
        while (WinHttpReadData(req, buf, sizeof(buf), &read) && read > 0) {
            bodyOut.append(buf, read);
            if (bodyOut.size() > 2u * 1024u * 1024u) { ok = false; errOut = "Manifest too large"; break; }
        }
    }
    WinHttpCloseHandle(req);
    WinHttpCloseHandle(conn);
    WinHttpCloseHandle(session);
    return ok;
}
#endif

} // namespace tv::viewer
