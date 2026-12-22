#pragma once

#include "../../shared/UpdatePolicy.h"
#include <string>
#ifdef _WIN32
#include <windows.h>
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
    std::string notes;
    std::string error;
};

#ifdef _WIN32
inline std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

ViewerUpdateStatus checkForViewerUpdates(const std::string& currentVersion, const std::string& channel);
bool verifyEcdsaP256Signature(const std::string& payload, const std::string& sigBase64);
bool downloadAndVerifySha256(const std::string& url, const std::string& expectedHex,
                             const std::wstring& destPath, std::string& errOut);
bool applyStagedViewerZip(const std::wstring& zipPath, std::string& errOut);
#endif

} // namespace tv::viewer
