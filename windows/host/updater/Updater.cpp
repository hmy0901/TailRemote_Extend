#include "Updater.h"
#include "UpdaterInternal.h"
#include "HttpClient.h"
#include "I18n.h"
#include "WinFs.h"
#include <windows.h>
#include "Json.h"
#include <algorithm>
#include <cctype>
#include <condition_variable>
#include <cstdio>
#include <cwchar>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace tv::updater {
namespace detail {

std::wstring selfExecutablePath() {
    wchar_t buf[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return n ? std::wstring(buf, buf + n) : std::wstring();
}

std::wstring selfExecutableDir() {
    return fs::parentPath(selfExecutablePath());
}

std::string toLowerAscii(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool isValidSha256Hex(const std::string& s) {
    if (s.size() != 64) return false;
    for (unsigned char c : s) {
        if (!std::isxdigit(c)) return false;
    }
    return true;
}

bool pathsEquivalent(const std::wstring& a, const std::wstring& b) {
    if (a.empty() || b.empty()) return false;
    if (fs::equivalent(a, b)) return true;
    auto na = fs::stripTrailingSeparators(fs::normalize(a));
    auto nb = fs::stripTrailingSeparators(fs::normalize(b));
    return _wcsicmp(na.c_str(), nb.c_str()) == 0;
}

} // namespace detail

namespace {

bool httpGetToString(const std::wstring& url, std::string& body, std::string& error,
                     int connectTimeoutMs = 10000, int recvTimeoutMs = 15000) {
    return tv::http::getString(url, body, error, L"TailRemote_Extend-Updater/1.0",
                               L"Accept: application/vnd.github+json, application/json\r\nCache-Control: no-cache\r\n",
                               4 * 1024 * 1024, connectTimeoutMs, recvTimeoutMs);
}

std::wstring regReadString(HKEY root, const wchar_t* subkey, const wchar_t* valueName) {
    DWORD size = 0;
    if (RegGetValueW(root, subkey, valueName, RRF_RT_REG_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS || size == 0)
        return {};
    std::wstring out(size / sizeof(wchar_t), L'\0');
    if (RegGetValueW(root, subkey, valueName, RRF_RT_REG_SZ, nullptr, out.data(), &size) != ERROR_SUCCESS)
        return {};
    while (!out.empty() && out.back() == L'\0') out.pop_back();
    return out;
}

std::string archKeyBase() {
    return "windows-x64";
}

} // namespace

std::string currentVersion() {
#ifdef TAILREMOTE_FULL_VERSION
    {
        std::string_view compiled(TAILREMOTE_FULL_VERSION);
        if (!compiled.empty() && policy::parseSemVer(compiled).valid) {
            return std::string(compiled);
        }
    }
#endif
    auto self = detail::selfExecutablePath();
    if (!self.empty()) {
        DWORD handle = 0;
        DWORD size = GetFileVersionInfoSizeW(self.c_str(), &handle);
        if (size > 0) {
            std::vector<uint8_t> buf(size);
            if (GetFileVersionInfoW(self.c_str(), 0, size, buf.data())) {
                VS_FIXEDFILEINFO* fi = nullptr;
                UINT len = 0;
                if (VerQueryValueW(buf.data(), L"\\", reinterpret_cast<void**>(&fi), &len) && fi) {
                    int major = HIWORD(fi->dwFileVersionMS);
                    int minor = LOWORD(fi->dwFileVersionMS);
                    int patch = HIWORD(fi->dwFileVersionLS);
                    return std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(patch);
                }
            }
        }
    }
    return "0.1.0-beta.1";
}

bool isNewerVersion(const std::string& remote, const std::string& current) {
    return policy::isNewerSemVer(remote, current);
}

bool isInstalledBuild() {
    auto dir = detail::selfExecutableDir();
    if (dir.empty()) return false;
    if (fs::exists(fs::join(dir, L"Uninstall.exe"))) return true;
    for (HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) {
        auto loc = regReadString(root, L"Software\\TailRemote", L"InstallLocation");
        if (!loc.empty() && detail::pathsEquivalent(loc, dir)) return true;
        auto uninst = regReadString(root, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\TailRemote", L"InstallLocation");
        if (!uninst.empty() && detail::pathsEquivalent(uninst, dir)) return true;
    }
    return false;
}

CheckResult checkForUpdates(const std::string& resolvedLang, bool manual,
                            const std::string& skippedVersion,
                            const std::wstring& manifestUrlOverride,
                            const std::string& channelName) {
    CheckResult res;
    res.currentVersion = currentVersion();
    const auto channel = policy::parseChannel(channelName, policy::UpdateChannel::Stable);

    std::string body, err;
    const std::wstring url = manifestUrlOverride.empty() ? std::wstring(policy::kReleasesApiUrlW) : manifestUrlOverride;
    if (!httpGetToString(url, body, err)) {
        res.error = err.empty() ? "Could not reach GitHub Releases." : err;
        return res;
    }

    auto trimWS = [](std::string s) {
        const auto first = s.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) return std::string{};
        return s.substr(first, s.find_last_not_of(" \t\r\n") - first + 1);
    };

    auto doc = JsonDoc::parse(body);
    auto root = doc.root();

    std::string manifestRaw;
    std::string manifestSigB64;
    std::string releaseHtmlUrl = policy::kReleasesPageUrl;
    std::string releaseBodyNotes;
    bool releasePrerelease = false;

    if (root.isArray()) {
        std::vector<policy::ReleaseCandidate> candidates;
        root.forEachArray([&](JsonVal item) {
            if (!item.isObject()) return;
            policy::ReleaseCandidate rc;
            rc.tag = trimWS(item.str("tag_name"));
            rc.version = rc.tag;
            rc.notes = item.str("body");
            rc.htmlUrl = item.str("html_url");
            rc.draft = item.boolean("draft", false);
            rc.prerelease = item.boolean("prerelease", false);
            if (auto assets = item["assets"]; assets.isArray()) {
                assets.forEachArray([&](JsonVal a) {
                    if (!a.isObject()) return;
                    const std::string name = a.str("name");
                    const std::string dl = a.str("browser_download_url");
                    if (!policy::isApprovedReleaseAssetUrl(dl)) return;
                    if (name == "update-manifest.json") rc.manifestUrl = dl;
                    else if (name == "update-manifest.json.sig") rc.manifestSigUrl = dl;
                });
            }
            candidates.push_back(std::move(rc));
        });

        auto selected = policy::selectBestRelease(candidates, res.currentVersion, channel);
        if (!selected) {
            res.ok = true;
            return res;
        }
        if (selected->manifestUrl.empty() || selected->manifestSigUrl.empty()) {
            res.error = "Release is missing signed update manifest.";
            return res;
        }
        if (!httpGetToString(i18n::toWide(selected->manifestUrl), manifestRaw, err) || manifestRaw.empty()) {
            res.error = err.empty() ? "Could not download update manifest." : err;
            return res;
        }
        if (!httpGetToString(i18n::toWide(selected->manifestSigUrl), manifestSigB64, err) || manifestSigB64.empty()) {
            res.error = err.empty() ? "Could not download update manifest signature." : err;
            return res;
        }
        if (!selected->htmlUrl.empty()) releaseHtmlUrl = selected->htmlUrl;
        releaseBodyNotes = selected->notes;
        releasePrerelease = selected->prerelease;
    } else if (root.isObject()) {
        // Direct signed manifest override (primarily for local/CI verification)
        manifestRaw = body;
        manifestSigB64 = trimWS(root.str("signature"));
        releasePrerelease = root.boolean("prerelease", false);
        if (!root.str("releaseUrl").empty()) releaseHtmlUrl = root.str("releaseUrl");
    } else {
        res.error = "Invalid GitHub Releases response.";
        return res;
    }

    // Cryptographically verify detached ECDSA P-256 signature with compiled-in public key.
    if (!verifyReleaseManifestSignature(manifestRaw, manifestSigB64)) {
        res.error = "Update signature verification failed.";
        return res;
    }

    auto mDoc = JsonDoc::parse(manifestRaw);
    auto j = mDoc.root();
    if (!j.isObject()) {
        res.error = "Invalid update manifest.";
        return res;
    }

    auto platforms = j["platforms"];
    if (!platforms.isObject()) {
        res.error = "Manifest missing platforms section.";
        return res;
    }

    const std::string topVer = trimWS(j.str("version"));
    const bool manifestPre = releasePrerelease || j.boolean("prerelease", false) ||
                             policy::parseSemVer(topVer).isPrerelease();
    if (channel == policy::UpdateChannel::Stable && manifestPre) {
        res.ok = true;
        return res;
    }

    const std::string baseKey = archKeyBase();
    const std::string setupKey = baseKey + "-setup";
    const bool installed = isInstalledBuild();

    JsonVal plat;
    bool chosenSetup = false;
    if (installed && platforms[setupKey].isObject()) {
        plat = platforms[setupKey];
        chosenSetup = true;
    } else if (platforms[baseKey].isObject()) {
        plat = platforms[baseKey];
        chosenSetup = false;
    } else if (platforms[setupKey].isObject()) {
        plat = platforms[setupKey];
        chosenSetup = true;
    } else {
        if (topVer.empty()) {
            res.error = "Invalid update manifest.";
            return res;
        }
        res.ok = true;
        return res;
    }

    std::string remoteVer = trimWS(plat.str("version"));
    if (remoteVer.empty()) remoteVer = topVer;
    if (remoteVer.empty()) {
        res.error = "Invalid update manifest.";
        return res;
    }

    res.ok = true;
    if (!policy::isNewerSemVer(remoteVer, res.currentVersion)) {
        return res;
    }
    if (!manual && !skippedVersion.empty() && remoteVer == skippedVersion) {
        return res;
    }

    std::vector<std::string> urls;
    plat["urls"].forEachArray([&](JsonVal u) {
        if (u.isString()) {
            auto s = u.str();
            if (policy::isApprovedReleaseAssetUrl(s)) urls.push_back(std::move(s));
        }
    });
    std::string sha = plat.str("sha256");
    if (urls.empty() || !detail::isValidSha256Hex(sha)) {
        res.ok = false;
        res.error = "Manifest platform entry is incomplete or uses an unapproved URL.";
        return res;
    }

    std::string notes;
    if (auto i18nNotes = j["notesI18n"]; i18nNotes.isObject()) {
        if (auto localized = i18nNotes[resolvedLang]; localized.isString())
            notes = localized.str();
    }
    if (notes.empty()) notes = j.str("notes");
    if (notes.empty()) notes = releaseBodyNotes;

    res.updateAvailable = true;
    res.info.version = std::move(remoteVer);
    res.info.notes = std::move(notes);
    res.info.releaseUrl = !j.str("releaseUrl").empty() ? j.str("releaseUrl") : releaseHtmlUrl;
    res.info.urls = std::move(urls);
    res.info.sha256 = detail::toLowerAscii(std::move(sha));
    res.info.manifestRaw = std::move(manifestRaw);
    res.info.manifestSigB64 = std::move(manifestSigB64);
    res.info.isSetup = chosenSetup;
    res.info.prerelease = manifestPre;
    res.info.signatureVerified = true;
    return res;
}

struct RemoteManager::Impl {
    mutable std::mutex mutex;
    std::condition_variable callbackCv;
    StateCallback onStateChanged;
    int activeCallbacks = 0;
    RemoteSnapshot state;
    std::optional<UpdateInfo> lastAvailable;
    bool checking = false;
    ULONGLONG lastCheckedAtMs = 0;

    Impl() {
        state.current = currentVersion();
    }

    void notify(const RemoteSnapshot& snap) {
        StateCallback cb;
        {
            std::lock_guard lock(mutex);
            if (!onStateChanged) return;
            cb = onStateChanged;
            ++activeCallbacks;
        }
        auto& active = activeNotifyStack();
        active.push_back(this);
        struct Guard {
            Impl* self;
            ~Guard() {
                auto& s = activeNotifyStack();
                for (auto it = s.rbegin(); it != s.rend(); ++it) {
                    if (*it == self) {
                        s.erase(std::next(it).base());
                        break;
                    }
                }
                std::lock_guard lock(self->mutex);
                --self->activeCallbacks;
                self->callbackCv.notify_all();
            }
        } guard{this};
        cb(snap);
    }

    static std::vector<const Impl*>& activeNotifyStack() {
        thread_local std::vector<const Impl*> stack;
        return stack;
    }
};

RemoteManager::RemoteManager() : impl_(std::make_shared<Impl>()) {}
RemoteManager::~RemoteManager() {
    if (impl_) setOnStateChanged(nullptr);
}

void RemoteManager::setOnStateChanged(StateCallback cb) {
    std::unique_lock lock(impl_->mutex);
    impl_->onStateChanged = std::move(cb);
    if (!impl_->onStateChanged) {
        for (const Impl* p : Impl::activeNotifyStack()) {
            if (p == impl_.get()) return;
        }
        impl_->callbackCv.wait(lock, [&] { return impl_->activeCallbacks == 0; });
    }
}

RemoteSnapshot RemoteManager::snapshot() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->state;
}

void RemoteManager::setChannelConfig(const std::string& channel, bool autoDownload) {
    RemoteSnapshot snap;
    {
        std::lock_guard lock(impl_->mutex);
        impl_->state.channel = policy::channelToString(policy::parseChannel(channel, policy::UpdateChannel::Stable));
        impl_->state.autoDownload = autoDownload;
        snap = impl_->state;
    }
    impl_->notify(snap);
}

void RemoteManager::checkIfStale(const std::string& resolvedLang, const std::string& skippedVersion,
                                 uint64_t minIntervalMs, const std::string& channelOverride) {
    {
        std::lock_guard lock(impl_->mutex);
        const ULONGLONG now = GetTickCount64();
        if (impl_->lastCheckedAtMs != 0 && (now - impl_->lastCheckedAtMs) < minIntervalMs) {
            return;
        }
    }
    checkAsync(resolvedLang, skippedVersion, channelOverride);
}

void RemoteManager::checkAsync(const std::string& resolvedLang, const std::string& skippedVersion,
                               const std::string& channelOverride) {
    std::string activeChannel;
    {
        std::lock_guard lock(impl_->mutex);
        if (impl_->checking ||
            impl_->state.phase == RemotePhase::Downloading ||
            impl_->state.phase == RemotePhase::Verifying ||
            impl_->state.phase == RemotePhase::Installing) {
            return;
        }
        impl_->checking = true;
        impl_->lastCheckedAtMs = GetTickCount64();
        activeChannel = channelOverride.empty() ? impl_->state.channel : channelOverride;
    }
    std::weak_ptr<Impl> weak = impl_;
    std::thread([weak, resolvedLang, skippedVersion, activeChannel] {
        auto res = checkForUpdates(resolvedLang, false, skippedVersion, L"", activeChannel);
        auto impl = weak.lock();
        if (!impl) return;
        RemoteSnapshot snap;
        bool changed = false;
        {
            std::lock_guard lock(impl->mutex);
            impl->checking = false;
            if (impl->state.phase == RemotePhase::Downloading ||
                impl->state.phase == RemotePhase::Verifying ||
                impl->state.phase == RemotePhase::Installing) {
                return;
            }
            if (res.ok && res.updateAvailable) {
                const bool same = impl->state.phase == RemotePhase::Available &&
                                  impl->state.available == res.info.version &&
                                  impl->state.notes == res.info.notes;
                impl->lastAvailable = res.info;
                impl->state.current = res.currentVersion;
                impl->state.available = res.info.version;
                impl->state.notes = res.info.notes;
                impl->state.releaseUrl = res.info.releaseUrl;
                impl->state.prerelease = res.info.prerelease;
                impl->state.signatureVerified = res.info.signatureVerified;
                impl->state.phase = RemotePhase::Available;
                impl->state.progress = 0.0;
                impl->state.error.clear();
                changed = !same;
            } else if (res.ok && !res.updateAvailable && impl->state.phase != RemotePhase::Idle) {
                impl->lastAvailable.reset();
                impl->state.available.clear();
                impl->state.notes.clear();
                impl->state.releaseUrl.clear();
                impl->state.prerelease = false;
                impl->state.signatureVerified = false;
                impl->state.phase = RemotePhase::Idle;
                impl->state.progress = 0.0;
                impl->state.error.clear();
                changed = true;
            }
            snap = impl->state;
        }
        if (changed) impl->notify(snap);
    }).detach();
}

CheckResult RemoteManager::checkNow(const std::string& resolvedLang, bool manual,
                                    const std::string& skippedVersion,
                                    const std::string& channelOverride) {
    std::string activeChannel;
    {
        std::lock_guard lock(impl_->mutex);
        impl_->lastCheckedAtMs = GetTickCount64();
        activeChannel = channelOverride.empty() ? impl_->state.channel : channelOverride;
    }
    auto res = checkForUpdates(resolvedLang, manual, skippedVersion, L"", activeChannel);
    RemoteSnapshot snap;
    bool changed = false;
    {
        std::lock_guard lock(impl_->mutex);
        if (impl_->state.phase != RemotePhase::Downloading &&
            impl_->state.phase != RemotePhase::Verifying &&
            impl_->state.phase != RemotePhase::Installing) {
            if (res.ok && res.updateAvailable) {
                const bool same = impl_->state.phase == RemotePhase::Available &&
                                  impl_->state.available == res.info.version &&
                                  impl_->state.notes == res.info.notes;
                impl_->lastAvailable = res.info;
                impl_->state.current = res.currentVersion;
                impl_->state.available = res.info.version;
                impl_->state.notes = res.info.notes;
                impl_->state.releaseUrl = res.info.releaseUrl;
                impl_->state.prerelease = res.info.prerelease;
                impl_->state.signatureVerified = res.info.signatureVerified;
                impl_->state.phase = RemotePhase::Available;
                impl_->state.progress = 0.0;
                impl_->state.error.clear();
                changed = !same;
            } else if (res.ok && !res.updateAvailable && impl_->state.phase != RemotePhase::Idle) {
                impl_->lastAvailable.reset();
                impl_->state.available.clear();
                impl_->state.notes.clear();
                impl_->state.releaseUrl.clear();
                impl_->state.prerelease = false;
                impl_->state.signatureVerified = false;
                impl_->state.phase = RemotePhase::Idle;
                impl_->state.progress = 0.0;
                impl_->state.error.clear();
                changed = true;
            }
        }
        snap = impl_->state;
    }
    if (changed) impl_->notify(snap);
    return res;
}

bool RemoteManager::installAvailable(bool relaunchPanel,
                                     unsigned long panelPid,
                                     const std::string& manualRefreshLang) {
    bool needsManualRefresh = false;
    {
        std::lock_guard lock(impl_->mutex);
        if (impl_->state.phase == RemotePhase::Downloading ||
            impl_->state.phase == RemotePhase::Verifying ||
            impl_->state.phase == RemotePhase::Installing) {
            return true;
        }
        if (!impl_->lastAvailable && !manualRefreshLang.empty()) {
            needsManualRefresh = true;
        }
    }
    if (needsManualRefresh) {
        std::string ch;
        {
            std::lock_guard lock(impl_->mutex);
            ch = impl_->state.channel;
        }
        auto check = checkForUpdates(manualRefreshLang, true, "", L"", ch);
        if (check.ok && check.updateAvailable) {
            std::lock_guard lock(impl_->mutex);
            if (impl_->state.phase == RemotePhase::Idle || impl_->state.phase == RemotePhase::Error) {
                impl_->lastAvailable = check.info;
                impl_->state.current = check.currentVersion;
                impl_->state.available = check.info.version;
                impl_->state.notes = check.info.notes;
                impl_->state.phase = RemotePhase::Available;
                impl_->state.progress = 0.0;
                impl_->state.error.clear();
            }
        }
    }

    UpdateInfo release;
    RemoteSnapshot snap;
    {
        std::lock_guard lock(impl_->mutex);
        if (impl_->state.phase == RemotePhase::Downloading ||
            impl_->state.phase == RemotePhase::Verifying ||
            impl_->state.phase == RemotePhase::Installing) {
            return true;
        }
        if ((impl_->state.phase != RemotePhase::Available && impl_->state.phase != RemotePhase::Error) ||
            !impl_->lastAvailable) {
            return false;
        }
        release = *impl_->lastAvailable;
        impl_->state.available = release.version;
        impl_->state.notes = release.notes;
        impl_->state.phase = RemotePhase::Downloading;
        impl_->state.progress = 0.0;
        impl_->state.error.clear();
        snap = impl_->state;
    }
    impl_->notify(snap);

    std::weak_ptr<Impl> weak = impl_;
    std::thread([weak, release, relaunchPanel, panelPid] {
        auto emitPhase = [&](RemotePhase phase, double progress, const std::string& err) {
            auto impl = weak.lock();
            if (!impl) return;
            RemoteSnapshot s;
            {
                std::lock_guard lock(impl->mutex);
                impl->state.phase = phase;
                impl->state.progress = progress;
                impl->state.error = err;
                s = impl->state;
            }
            impl->notify(s);
        };

        auto res = downloadAndApplyUpdate(
            release,
            relaunchPanel,
            panelPid,
            [&](ApplyStage stage) {
                if (stage == ApplyStage::Downloading) {
                    emitPhase(RemotePhase::Downloading, 0.0, {});
                } else if (stage == ApplyStage::Verifying) {
                    emitPhase(RemotePhase::Verifying, 1.0, {});
                } else if (stage == ApplyStage::Installing) {
                    emitPhase(RemotePhase::Installing, 1.0, {});
                    // Flush state before restart.
                    Sleep(150);
                }
            },
            [&](double progress) {
                auto impl = weak.lock();
                if (!impl) return;
                RemoteSnapshot s;
                {
                    std::lock_guard lock(impl->mutex);
                    if (impl->state.phase != RemotePhase::Downloading) return;
                    impl->state.progress = std::clamp(progress, 0.0, 1.0);
                    s = impl->state;
                }
                impl->notify(s);
            });

        if (!res.ok) {
            emitPhase(RemotePhase::Error, 0.0, res.error.empty() ? "Update failed." : res.error);
        }
    }).detach();
    return true;
}

} // namespace tv::updater
