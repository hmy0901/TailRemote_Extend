#include "ViewerUpdater.h"
#include "ViewerConfig.h"
#include "../host/json/Json.h"
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <shellapi.h>
#include <algorithm>
#include <cstdio>
#include <vector>

namespace tv::viewer {
namespace {

bool fetchHttpsBytes(const std::string& url, std::vector<uint8_t>& out, std::string& errOut,
                     const std::wstring* writeToFile = nullptr) {
    out.clear();
    std::string curUrl = url;
    for (int hop = 0; hop < 5; ++hop) {
        if (!tv::updater::policy::isApprovedReleaseAssetUrl(curUrl)) {
            errOut = "Blocked untrusted update URL";
            return false;
        }
        const std::wstring wurl = utf8ToWide(curUrl);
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
        HINTERNET ses = WinHttpOpen(L"TailRemote_Extend-NativeViewer/0.2",
                                    WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
        if (!ses) { errOut = "WinHttpOpen failed"; return false; }
        DWORD redirPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        WinHttpSetOption(ses, WINHTTP_OPTION_REDIRECT_POLICY, &redirPolicy, sizeof(redirPolicy));
        HINTERNET conn = WinHttpConnect(ses, host, uc.nPort ? uc.nPort : INTERNET_DEFAULT_HTTPS_PORT, 0);
        if (!conn) { WinHttpCloseHandle(ses); errOut = "WinHttpConnect failed"; return false; }
        HINTERNET req = WinHttpOpenRequest(conn, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                                           WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
        if (!req) { WinHttpCloseHandle(conn); WinHttpCloseHandle(ses); errOut = "WinHttpOpenRequest failed"; return false; }
        const BOOL ok = WinHttpSendRequest(req, L"Accept: application/vnd.github+json, application/octet-stream\r\n",
                                           static_cast<DWORD>(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                        WinHttpReceiveResponse(req, nullptr);
        if (!ok) {
            WinHttpCloseHandle(req);
            WinHttpCloseHandle(conn);
            WinHttpCloseHandle(ses);
            errOut = "Network error checking updates";
            return false;
        }
        DWORD status = 0, sLen = sizeof(status);
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            nullptr, &status, &sLen, nullptr);
        if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
            DWORD locLen = 0;
            WinHttpQueryHeaders(req, WINHTTP_QUERY_LOCATION, nullptr, nullptr, &locLen, nullptr);
            std::wstring loc(locLen / sizeof(wchar_t) + 1, L'\0');
            if (locLen > 0 && WinHttpQueryHeaders(req, WINHTTP_QUERY_LOCATION, nullptr, loc.data(), &locLen, nullptr)) {
                int n = WideCharToMultiByte(CP_UTF8, 0, loc.c_str(), -1, nullptr, 0, nullptr, nullptr);
                std::string next(n > 1 ? static_cast<size_t>(n - 1) : 0, '\0');
                if (n > 1) WideCharToMultiByte(CP_UTF8, 0, loc.c_str(), -1, next.data(), n, nullptr, nullptr);
                curUrl = std::move(next);
                WinHttpCloseHandle(req); WinHttpCloseHandle(conn); WinHttpCloseHandle(ses);
                continue;
            }
            WinHttpCloseHandle(req); WinHttpCloseHandle(conn); WinHttpCloseHandle(ses);
            errOut = "Invalid redirect";
            return false;
        }
        if (status != 200) {
            WinHttpCloseHandle(req); WinHttpCloseHandle(conn); WinHttpCloseHandle(ses);
            errOut = "HTTP " + std::to_string(status);
            return false;
        }
        HANDLE hFile = INVALID_HANDLE_VALUE;
        if (writeToFile) {
            hFile = CreateFileW(writeToFile->c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hFile == INVALID_HANDLE_VALUE) {
                WinHttpCloseHandle(req); WinHttpCloseHandle(conn); WinHttpCloseHandle(ses);
                errOut = "Could not open destination file";
                return false;
            }
        }
        uint8_t buf[16384];
        DWORD got = 0;
        bool writeOk = true;
        while (WinHttpReadData(req, buf, sizeof(buf), &got) && got > 0) {
            if (hFile != INVALID_HANDLE_VALUE) {
                DWORD wr = 0;
                if (!WriteFile(hFile, buf, got, &wr, nullptr) || wr != got) { writeOk = false; break; }
            } else {
                out.insert(out.end(), buf, buf + got);
                if (out.size() > 4u * 1024u * 1024u) { writeOk = false; break; }
            }
        }
        if (hFile != INVALID_HANDLE_VALUE) CloseHandle(hFile);
        WinHttpCloseHandle(req); WinHttpCloseHandle(conn); WinHttpCloseHandle(ses);
        if (!writeOk) { errOut = "Download write error"; return false; }
        return true;
    }
    errOut = "Too many redirects";
    return false;
}

bool computeSha256(const uint8_t* data, size_t len, uint8_t out32[32]) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return false;
    BCRYPT_HASH_HANDLE hash = nullptr;
    bool ok = false;
    if (BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0) {
        if (BCryptHashData(hash, const_cast<PUCHAR>(data), static_cast<ULONG>(len), 0) == 0 &&
            BCryptFinishHash(hash, out32, 32, 0) == 0) {
            ok = true;
        }
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

std::string computeFileSha256Hex(const std::wstring& path) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return {};
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0 ||
        BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) != 0) {
        if (alg) BCryptCloseAlgorithmProvider(alg, 0);
        CloseHandle(f);
        return {};
    }
    uint8_t buf[32768];
    DWORD got = 0;
    while (ReadFile(f, buf, sizeof(buf), &got, nullptr) && got > 0) {
        BCryptHashData(hash, buf, got, 0);
    }
    uint8_t digest[32]{};
    const bool ok = (BCryptFinishHash(hash, digest, 32, 0) == 0);
    BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(f);
    if (!ok) return {};
    char hex[65]{};
    for (int i = 0; i < 32; ++i) std::snprintf(hex + i * 2, 3, "%02x", digest[i]);
    return std::string(hex, 64);
}

} // namespace

bool verifyEcdsaP256Signature(const std::string& payload, const std::string& sigBase64) {
    const auto rawSig = tv::updater::policy::decodeEcdsaP256SigToRaw64(sigBase64);
    if (!rawSig) return false;
    uint8_t digest[32]{};
    if (!computeSha256(reinterpret_cast<const uint8_t*>(payload.data()), payload.size(), digest)) return false;

    BCRYPT_ALG_HANDLE alg = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0) != 0) return false;

    struct EccKeyBlob {
        BCRYPT_ECCKEY_BLOB hdr;
        uint8_t xy[64];
    } blob{};
    blob.hdr.dwMagic = BCRYPT_ECDSA_PUBLIC_P256_MAGIC;
    blob.hdr.cbKey = 32;
    std::copy(tv::updater::policy::kReleaseSigningPubKeyXY.begin(),
              tv::updater::policy::kReleaseSigningPubKeyXY.end(), blob.xy);

    BCRYPT_KEY_HANDLE key = nullptr;
    bool ok = false;
    if (BCryptImportKeyPair(alg, nullptr, BCRYPT_ECCPUBLIC_BLOB, &key,
                            reinterpret_cast<PUCHAR>(&blob), sizeof(blob), 0) == 0) {
        ok = (BCryptVerifySignature(key, nullptr, digest, 32,
                                    const_cast<PUCHAR>(rawSig->data()), 64, 0) == 0);
        BCryptDestroyKey(key);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

bool downloadAndVerifySha256(const std::string& url, const std::string& expectedHex,
                             const std::wstring& destPath, std::string& errOut) {
    std::vector<uint8_t> dummy;
    if (!fetchHttpsBytes(url, dummy, errOut, &destPath)) return false;
    const std::string actual = computeFileSha256Hex(destPath);
    if (actual.empty() || toLowerAscii(actual) != toLowerAscii(expectedHex)) {
        DeleteFileW(destPath.c_str());
        errOut = "SHA-256 verification failed";
        return false;
    }
    return true;
}

bool applyStagedViewerZip(const std::wstring& zipPath, std::string& errOut) {
    wchar_t exePath[MAX_PATH]{};
    if (!GetModuleFileNameW(nullptr, exePath, MAX_PATH)) {
        errOut = "GetModuleFileNameW failed";
        return false;
    }
    std::wstring exeStr(exePath);
    const size_t slash = exeStr.find_last_of(L"\\/");
    const std::wstring appDir = (slash == std::wstring::npos) ? L"." : exeStr.substr(0, slash);
    const std::wstring cmd =
        L"-NoProfile -ExecutionPolicy Bypass -Command \""
        L"Start-Sleep -Milliseconds 600; "
        L"$dst='" + appDir + L"'; "
        L"$bak='" + appDir + L"\\TailRemoteViewer.exe.bak'; "
        L"$cur='" + exeStr + L"'; "
        L"$tmp=Join-Path $env:TEMP 'trv_update'; "
        L"Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue; "
        L"Expand-Archive -Path '" + zipPath + L"' -DestinationPath $tmp -Force; "
        L"$new=Join-Path $tmp 'TailRemoteViewer.exe'; "
        L"if (Test-Path $new) { Copy-Item $cur $bak -Force; "
        L"try { Copy-Item $new $cur -Force; Start-Process $cur } "
        L"catch { Copy-Item $bak $cur -Force; Start-Process $cur } }\"";
    HINSTANCE res = ShellExecuteW(nullptr, L"open", L"powershell.exe", cmd.c_str(), nullptr, SW_HIDE);
    if (reinterpret_cast<INT_PTR>(res) <= 32) {
        errOut = "Failed to launch update helper";
        return false;
    }
    return true;
}

ViewerUpdateStatus checkForViewerUpdates(const std::string& currentVersion, const std::string& channel) {
    ViewerUpdateStatus st{};
    st.currentVersion = currentVersion;
    st.channel = tv::updater::policy::channelToString(
        tv::updater::policy::parseChannel(channel, tv::updater::policy::UpdateChannel::Beta));

    std::vector<uint8_t> apiBytes;
    const std::string apiUrl = "https://api.github.com/repos/hmy0901/TailRemote_Extend/releases?per_page=20";
    if (!fetchHttpsBytes(apiUrl, apiBytes, st.error)) return st;

    const std::string apiText(apiBytes.begin(), apiBytes.end());
    auto doc = tv::JsonDoc::parse(apiText);
    if (!doc || !doc.root().isArray()) {
        st.error = "Invalid GitHub Releases JSON";
        return st;
    }
    std::vector<tv::updater::policy::ReleaseCandidate> cands;
    doc.root().forEachArray([&](tv::JsonVal item) {
        if (!item.isObject()) return;
        tv::updater::policy::ReleaseCandidate rc{};
        rc.tag = item.str("tag_name");
        rc.version = rc.tag;
        rc.notes = item.str("body");
        rc.htmlUrl = item.str("html_url");
        rc.draft = item.boolean("draft", false);
        rc.prerelease = item.boolean("prerelease", false);
        if (item["assets"].isArray()) {
            item["assets"].forEachArray([&](tv::JsonVal a) {
                const std::string name = a.str("name");
                const std::string dl = a.str("browser_download_url");
                if (!tv::updater::policy::isApprovedReleaseAssetUrl(dl)) return;
                if (name == "update-manifest.json") rc.manifestUrl = dl;
                else if (name == "update-manifest.json.sig") rc.manifestSigUrl = dl;
            });
        }
        cands.push_back(std::move(rc));
    });

    const auto chEnum = tv::updater::policy::parseChannel(st.channel, tv::updater::policy::UpdateChannel::Beta);
    const auto best = tv::updater::policy::selectBestRelease(cands, currentVersion, chEnum);
    st.checked = true;
    if (!best) return st;

    if (best->manifestUrl.empty() || best->manifestSigUrl.empty()) {
        st.error = "Release missing signed update manifest";
        return st;
    }
    std::vector<uint8_t> manBytes, sigBytes;
    if (!fetchHttpsBytes(best->manifestUrl, manBytes, st.error) ||
        !fetchHttpsBytes(best->manifestSigUrl, sigBytes, st.error)) {
        return st;
    }
    const std::string manText(manBytes.begin(), manBytes.end());
    const std::string sigText(sigBytes.begin(), sigBytes.end());
    if (!verifyEcdsaP256Signature(manText, sigText)) {
        st.error = "ECDSA P-256 signature verification failed";
        return st;
    }
    auto manDoc = tv::JsonDoc::parse(manText);
    if (!manDoc || !manDoc.root().isObject() || !manDoc.root()["platforms"].isObject()) {
        st.error = "Corrupted update manifest";
        return st;
    }
    const auto plat = manDoc.root()["platforms"]["windows-viewer-x64"];
    if (!plat.isObject()) return st;
    st.availableVersion = plat.str("version", manDoc.root().str("version"));
    st.expectedSha256 = plat.str("sha256");
    st.releaseUrl = manDoc.root().str("releaseUrl", best->htmlUrl);
    st.notes = manDoc.root().str("notes", best->notes);
    if (plat["urls"].isArray()) {
        plat["urls"].forEachArray([&](tv::JsonVal u) {
            if (st.downloadUrl.empty() && u.isString() && tv::updater::policy::isApprovedReleaseAssetUrl(u.str())) {
                st.downloadUrl = u.str();
            }
        });
    }
    if (!tv::updater::policy::isNewerSemVer(st.availableVersion, currentVersion)) return st;
    st.updateAvailable = !st.downloadUrl.empty() && st.expectedSha256.size() == 64;
    st.verified = st.updateAvailable;
    return st;
}

} // namespace tv::viewer
