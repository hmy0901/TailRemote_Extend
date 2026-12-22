#include "MultiStreamManager.h"
#include <algorithm>
#include <chrono>

namespace tv::viewer {
namespace {

uint64_t monotonicUs() noexcept {
    LARGE_INTEGER f{}, c{};
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    if (f.QuadPart <= 0) return 0;
    return static_cast<uint64_t>(
        (static_cast<long double>(c.QuadPart) * 1000000.0L) / static_cast<long double>(f.QuadPart));
}

} // namespace

MultiStreamManager::~MultiStreamManager() {
    disconnect();
}

void MultiStreamManager::onVideoCb(void* ud, tailrtc_video_codec_t /*codec*/, const uint8_t* data, size_t len,
                                   uint32_t ts, int isKf, uint64_t arrivalUs) {
    auto* se = static_cast<StreamEntry*>(ud);
    if (!se || !se->decoder) return;
    se->decoder->decodeAccessUnit(data, len, ts, isKf != 0, arrivalUs);
}

void MultiStreamManager::onAudioCb(void* ud, const uint8_t* opus, size_t len, uint32_t ts48k) {
    auto* se = static_cast<StreamEntry*>(ud);
    if (!se || !se->owner || !se->owner->audio_) return;
    se->owner->audio_->pushOpusPacket(opus, len, ts48k);
}

void MultiStreamManager::onDcMsgCb(void* ud, const char* /*label*/, const uint8_t* data, size_t len, int isBin) {
    auto* se = static_cast<StreamEntry*>(ud);
    if (!se || !se->owner || !data || len == 0 || !isBin) return;
    auto* mgr = se->owner;
    const uint8_t op = data[0];
    if (op == tv::cursor::kBinCursorState) {
        tv::cursor::CursorState st{};
        if (tv::cursor::decodeCursorState(data, len, st)) {
            std::lock_guard lock(mgr->mutex_);
            if (st.insideDisplay || mgr->cursor_.displayId == se->displayId || !mgr->cursor_.valid) {
                mgr->cursor_.valid = true;
                mgr->cursor_.displayId = se->displayId;
                mgr->cursor_.visible = st.visible;
                mgr->cursor_.insideDisplay = st.insideDisplay;
                mgr->cursor_.embeddedInVideo = st.embeddedInVideo;
                mgr->cursor_.u = static_cast<double>(st.xU16) / 65535.0;
                mgr->cursor_.v = static_cast<double>(st.yU16) / 65535.0;
                mgr->cursor_.hotX = st.hotX;
                mgr->cursor_.hotY = st.hotY;
                mgr->cursor_.updatedAtMs = GetTickCount64();
            }
        }
    } else if (op == 0x10u && len >= 2) {
        std::lock_guard lock(mgr->mutex_);
        if (mgr->cursor_.displayId == se->displayId) {
            mgr->cursor_.embeddedInVideo = (data[1] != 0);
        }
    } else if (op == 0x11u && len >= 2) {
        const size_t slen = std::min<size_t>(data[1], len - 2);
        std::string shape(reinterpret_cast<const char*>(data + 2), slen);
        std::lock_guard lock(mgr->mutex_);
        if (mgr->cursor_.displayId == se->displayId || !mgr->cursor_.valid) {
            mgr->cursor_.shape = std::move(shape);
        }
    } else if (op == tv::cursor::kBinLatencyPing) {
        uint64_t clientTs = 0, hostTs = 0;
        if (tv::cursor::decodeLatencyPong(data, len, clientTs, hostTs)) {
            const uint64_t now = monotonicUs();
            if (now >= clientTs) {
                const double rtt = static_cast<double>(now - clientTs) / 1000.0;
                std::lock_guard lock(mgr->mutex_);
                se->pingRttMs = (se->pingRttMs <= 0.0) ? rtt : (se->pingRttMs * 0.65 + rtt * 0.35);
            }
        }
    }
}

HostStatus MultiStreamManager::connectHost(const ParsedUrl& parsed, ViewerConfig& cfg,
                                           bool& outNeedPasscode, std::string& errOut) {
    outNeedPasscode = false;
    host_.setEndpoint(parsed);
    if (cfg.clientId.empty()) {
        cfg.clientId = "win-native-" + std::to_string(GetTickCount64());
    }
    clientId_ = cfg.clientId;
    currentFps_ = cfg.preferredFps;
    currentProfile_ = cfg.perfProfile;

    auto st = host_.fetchStatus();
    if (st.authRequired) {
        outNeedPasscode = true;
        errOut = "Passcode required";
        return st;
    }
    if (!st.ok) {
        errOut = st.error;
        return st;
    }
    hostName_ = st.hostName;
    displays_ = st.displays;
    return st;
}

bool MultiStreamManager::submitPasscode(const std::string& passcode, HostStatus& outStatus, std::string& errOut) {
    if (!host_.authenticateDirect(passcode, errOut)) return false;
    outStatus = host_.fetchStatus();
    if (!outStatus.ok) {
        errOut = outStatus.error;
        return false;
    }
    hostName_ = outStatus.hostName;
    displays_ = outStatus.displays;
    return true;
}

bool MultiStreamManager::startStreamsForDisplays(const std::vector<tv::layout::DisplayInfo>& displays,
                                                 const std::vector<size_t>& activeIndices,
                                                 const ViewerConfig& cfg,
                                                 std::string& errOut) {
    disconnect();
    displays_ = displays;
    clientId_ = cfg.clientId.empty() ? ("win-native-" + std::to_string(GetTickCount64())) : cfg.clientId;
    currentFps_ = cfg.preferredFps;
    currentProfile_ = cfg.perfProfile;

    bool anyStarted = false;
    for (size_t i = 0; i < activeIndices.size(); ++i) {
        const auto& d = displays_[activeIndices[i]];
        auto se = std::make_unique<StreamEntry>();
        se->displayId = d.id;
        se->owner = this;
        se->isAudioOwner = (i == 0);

        tailrtc_client_config_t ccfg{};
        ccfg.user_data = se.get();
        ccfg.on_video_frame = &MultiStreamManager::onVideoCb;
        ccfg.on_audio_packet = se->isAudioOwner ? &MultiStreamManager::onAudioCb : nullptr;
        ccfg.on_datachannel_message = &MultiStreamManager::onDcMsgCb;
        ccfg.prefer_h265 = cfg.preferH265 ? 1 : 0;
        ccfg.enable_audio = se->isAudioOwner ? 1 : 0;
        ccfg.tailscale_only = host_.isHttps() && !isPrivateLanIpv4(host_.endpoint().host) ? 1 : 0;

        se->rtc = tailrtc_client_create(&ccfg);
        if (!se->rtc) {
            errOut = "Failed to initialize TailRTC client";
            continue;
        }
        char offerBuf[16384]{};
        if (tailrtc_client_create_offer(se->rtc, "0.0.0.0", offerBuf, sizeof(offerBuf)) != 0) {
            tailrtc_client_destroy(se->rtc);
            se->rtc = nullptr;
            errOut = "Failed to generate SDP offer";
            continue;
        }
        const auto offRes = host_.sendOffer(offerBuf, d.id, clientId_, cfg.preferredFps,
                                            cfg.perfProfile, se->isAudioOwner, cfg.preferH265, true,
                                            activeIndices.size() > 1 ? 25 : 40);
        if (!offRes.ok) {
            tailrtc_client_destroy(se->rtc);
            se->rtc = nullptr;
            errOut = offRes.error;
            continue;
        }
        se->sessionId = offRes.sessionId;
        const bool isHevc = (offRes.answerSdp.find("H265/90000") != std::string::npos ||
                             offRes.answerSdp.find("HEVC/90000") != std::string::npos);
        se->decoder = std::make_unique<VideoDecoder>();
        se->decoder->init(d3dDevice_, isHevc);

        if (tailrtc_client_set_answer(se->rtc, offRes.answerSdp.c_str()) != 0) {
            host_.closeSession(se->sessionId);
            tailrtc_client_destroy(se->rtc);
            se->rtc = nullptr;
            errOut = "Failed to apply SDP answer";
            continue;
        }
        {
            std::lock_guard lock(mutex_);
            streams_[d.id] = std::move(se);
        }
        anyStarted = true;
    }

    if (anyStarted) {
        connected_.store(true, std::memory_order_release);
        startTelemetryThread();
    }
    return anyStarted;
}

bool MultiStreamManager::syncVisibleDisplays(const std::vector<tv::layout::DisplayInfo>& displays,
                                             const std::vector<size_t>& visibleIndices,
                                             const ViewerConfig& cfg) {
    displays_ = displays;
    std::vector<std::string> visibleIds;
    for (size_t idx : visibleIndices) {
        if (idx < displays_.size()) visibleIds.push_back(displays_[idx].id);
    }

    auto isVisible = [&](const std::string& id) {
        return std::find(visibleIds.begin(), visibleIds.end(), id) != visibleIds.end();
    };

    // Pause hidden streams & resume visible existing streams (never destroying VDD!).
    std::vector<std::string> needCreate;
    {
        std::lock_guard lock(mutex_);
        for (auto& [id, se] : streams_) {
            const bool wantVis = isVisible(id);
            if (wantVis && se->paused) {
                se->paused = false;
                host_.updateStream(se->sessionId, cfg.preferredFps, cfg.perfProfile, false, false);
                if (se->rtc) tailrtc_client_request_keyframe(se->rtc);
            } else if (!wantVis && !se->paused) {
                se->paused = true;
                host_.updateStream(se->sessionId, cfg.preferredFps, cfg.perfProfile, true, false);
            }
        }
        for (const auto& vid : visibleIds) {
            if (streams_.find(vid) == streams_.end()) needCreate.push_back(vid);
        }
    }

    for (const auto& vid : needCreate) {
        auto se = std::make_unique<StreamEntry>();
        se->displayId = vid;
        se->owner = this;
        se->isAudioOwner = false;
        tailrtc_client_config_t ccfg{};
        ccfg.user_data = se.get();
        ccfg.on_video_frame = &MultiStreamManager::onVideoCb;
        ccfg.on_datachannel_message = &MultiStreamManager::onDcMsgCb;
        ccfg.prefer_h265 = cfg.preferH265 ? 1 : 0;
        ccfg.enable_audio = 0;
        ccfg.tailscale_only = host_.isHttps() && !isPrivateLanIpv4(host_.endpoint().host) ? 1 : 0;
        se->rtc = tailrtc_client_create(&ccfg);
        if (!se->rtc) continue;
        char offerBuf[16384]{};
        if (tailrtc_client_create_offer(se->rtc, "0.0.0.0", offerBuf, sizeof(offerBuf)) != 0) {
            tailrtc_client_destroy(se->rtc);
            continue;
        }
        const auto offRes = host_.sendOffer(offerBuf, vid, clientId_, cfg.preferredFps,
                                            cfg.perfProfile, false, cfg.preferH265, true, 25);
        if (!offRes.ok) {
            tailrtc_client_destroy(se->rtc);
            continue;
        }
        se->sessionId = offRes.sessionId;
        const bool isHevc = (offRes.answerSdp.find("H265/90000") != std::string::npos);
        se->decoder = std::make_unique<VideoDecoder>();
        se->decoder->init(d3dDevice_, isHevc);
        if (tailrtc_client_set_answer(se->rtc, offRes.answerSdp.c_str()) == 0) {
            std::lock_guard lock(mutex_);
            streams_[vid] = std::move(se);
        } else {
            host_.closeSession(se->sessionId);
            tailrtc_client_destroy(se->rtc);
        }
    }
    return true;
}

bool MultiStreamManager::addVirtualDisplay(const ViewerConfig& cfg, tv::layout::DisplayInfo& outInfo, std::string& errOut) {
    const auto res = host_.createOrReuseVirtualDisplay(cfg.clientId, 1920, 1080, false, true);
    if (!res.ok) {
        errOut = res.error;
        return false;
    }
    const auto st = host_.fetchStatus();
    if (!st.ok) {
        errOut = st.error;
        return false;
    }
    displays_ = st.displays;
    for (const auto& d : displays_) {
        if (d.id == res.displayId) {
            outInfo = d;
            return true;
        }
    }
    return false;
}

void MultiStreamManager::applyStreamSettings(int fps, const std::string& profile) {
    currentFps_ = fps;
    currentProfile_ = profile;
    std::lock_guard lock(mutex_);
    for (auto& [id, se] : streams_) {
        host_.updateStream(se->sessionId, fps, profile, se->paused, false);
    }
}

void MultiStreamManager::sendBinary(const std::string& displayId, const char* channel, const std::vector<uint8_t>& data) {
    std::lock_guard lock(mutex_);
    auto it = streams_.find(displayId);
    if (it == streams_.end() || !it->second->rtc) return;
    tailrtc_client_send_dc_binary(it->second->rtc, channel, data.data(), data.size());
}

void MultiStreamManager::sendText(const std::string& displayId, const std::string& text) {
    std::lock_guard lock(mutex_);
    auto it = streams_.find(displayId);
    if (it == streams_.end() || !it->second->rtc) return;
    tailrtc_client_send_dc_text(it->second->rtc, "input", text.data(), text.size());
}

void MultiStreamManager::sendBinaryAll(const char* channel, const std::vector<uint8_t>& data) {
    std::lock_guard lock(mutex_);
    for (auto& [id, se] : streams_) {
        if (se->rtc) tailrtc_client_send_dc_binary(se->rtc, channel, data.data(), data.size());
    }
}

void MultiStreamManager::sendTextAll(const std::string& text) {
    std::lock_guard lock(mutex_);
    for (auto& [id, se] : streams_) {
        if (se->rtc) tailrtc_client_send_dc_text(se->rtc, "input", text.data(), text.size());
    }
}

void MultiStreamManager::releaseAllInputs() {
    sendTextAll("release-inputs");
}

void MultiStreamManager::disconnect() {
    stopTelemetryThread();
    connected_.store(false, std::memory_order_release);
    std::unordered_map<std::string, std::unique_ptr<StreamEntry>> local;
    {
        std::lock_guard lock(mutex_);
        local.swap(streams_);
        cursor_ = {};
    }
    for (auto& [id, se] : local) {
        if (se->rtc) {
            const char* rel = "release-inputs";
            tailrtc_client_send_dc_text(se->rtc, "input", rel, 14);
            tailrtc_client_destroy(se->rtc);
            se->rtc = nullptr;
        }
        host_.closeSession(se->sessionId);
        se->decoder.reset();
    }
}

bool MultiStreamManager::getLatestFrame(const std::string& displayId, DecodedFrame& outFrame) {
    std::lock_guard lock(mutex_);
    auto it = streams_.find(displayId);
    if (it == streams_.end() || !it->second->decoder) return false;
    return it->second->decoder->latestFrame(outFrame);
}

RemoteCursorSnapshot MultiStreamManager::cursorSnapshot() const {
    std::lock_guard lock(mutex_);
    return cursor_;
}

void MultiStreamManager::startTelemetryThread() {
    stopTelemetryThread();
    stopTelemetry_.store(false, std::memory_order_release);
    telemetryThread_ = std::thread([this]() {
        while (!stopTelemetry_.load(std::memory_order_acquire)) {
            std::vector<std::pair<std::string, std::string>> sessionPairs;
            {
                std::lock_guard lock(mutex_);
                for (auto& [id, se] : streams_) {
                    sessionPairs.push_back({id, se->sessionId});
                    if (se->rtc) {
                        uint8_t ping[tv::cursor::kLatencyPingRequestSize]{};
                        tv::cursor::encodeLatencyPing(monotonicUs(), ping);
                        tailrtc_client_send_dc_binary(se->rtc, "input", ping, sizeof(ping));
                    }
                }
            }
            for (const auto& [id, sid] : sessionPairs) {
                if (stopTelemetry_.load(std::memory_order_acquire)) break;
                const auto rs = host_.fetchSessionStats(sid);
                if (rs.ok) {
                    std::lock_guard lock(mutex_);
                    auto it = streams_.find(id);
                    if (it != streams_.end()) it->second->remoteStats = rs;
                }
            }
            for (int i = 0; i < 10 && !stopTelemetry_.load(std::memory_order_acquire); ++i) {
                Sleep(100);
            }
        }
    });
}

void MultiStreamManager::stopTelemetryThread() {
    stopTelemetry_.store(true, std::memory_order_release);
    if (telemetryThread_.joinable()) telemetryThread_.join();
}

StreamDiagnostics MultiStreamManager::diagnostics(double renderFps) const {
    StreamDiagnostics d{};
    d.connected = connected_.load(std::memory_order_acquire);
    d.hostName = hostName_;
    d.renderFps = renderFps;
    d.networkPath = isPrivateLanIpv4(host_.endpoint().host) ? "LAN Direct" : "Tailscale";

    std::lock_guard lock(mutex_);
    d.streamCount = static_cast<int>(streams_.size());
    double sumCapFps = 0, sumEncFps = 0, sumDecFps = 0, sumBitrate = 0;
    double bestRtt = 0, sumCapMs = 0, sumEncMs = 0, sumDecMs = 0;
    int active = 0;
    for (const auto& [id, se] : streams_) {
        if (!se->paused) {
            ++active;
            sumCapFps += se->remoteStats.captureFpsActual;
            sumEncFps += se->remoteStats.encodeFpsActual;
            sumBitrate += static_cast<double>(se->remoteStats.targetBitrate) / 1000000.0;
            sumCapMs += se->remoteStats.avgCaptureMs;
            sumEncMs += se->remoteStats.avgEncodeMs;
            d.staleDrops += se->remoteStats.framesDroppedStale;
            if (se->remoteStats.hostRamMb > d.hostRamMb) d.hostRamMb = se->remoteStats.hostRamMb;
            if (se->remoteStats.hostVramMb > d.hostVramMb) d.hostVramMb = se->remoteStats.hostVramMb;
            if (!se->remoteStats.networkPath.empty()) d.networkPath = se->remoteStats.networkPath;

            if (se->decoder) {
                const auto ds = se->decoder->stats();
                sumDecFps += ds.decodedFps;
                sumDecMs += ds.avgDecodeMs;
                d.decoderImpl = ds.implName;
                d.decoderHw = ds.isHardware;
                d.videoCodec = se->decoder->isHevc() ? "H.265" : "H.264";
            }
            if (se->rtc) {
                tailrtc_client_stats_t cst{};
                tailrtc_client_get_stats(se->rtc, &cst);
                d.packetsLost += cst.packets_lost;
                d.nacksSent += cst.nacks_sent;
                d.plisSent += cst.plis_sent;
                const double rttCandidate = (se->pingRttMs > 0.0) ? se->pingRttMs : cst.rtt_ms;
                if (rttCandidate > 0.0 && (bestRtt <= 0.0 || rttCandidate < bestRtt)) bestRtt = rttCandidate;
            }
        }
    }
    d.activeStreams = active;
    if (active > 0) {
        d.captureFps = sumCapFps / active;
        d.encodeFps = sumEncFps / active;
        d.decodeFps = sumDecFps / active;
        d.bitrateMbps = sumBitrate;
        d.hostCaptureMs = sumCapMs / active;
        d.hostEncodeMs = sumEncMs / active;
        d.clientDecodeMs = sumDecMs / active;
        d.rttMs = bestRtt;
        // Honest pipeline estimate: Host capture + Host encode + RTT/2 + Client decode + ~4ms scanout
        d.estE2eMs = d.hostCaptureMs + d.hostEncodeMs + (d.rttMs * 0.5) + d.clientDecodeMs + 4.0;
    }
    return d;
}

} // namespace tv::viewer
