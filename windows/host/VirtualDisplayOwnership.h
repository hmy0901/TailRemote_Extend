#pragma once

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace tv::vdd {

// Explicit ownership and lifecycle manager for Virtual Display Driver (MttVDD) outputs.
// Pure C++20 header-only core so identical ownership invariants are verified on both
// Debian (g++) and Windows (MSVC) unit test suites.
constexpr int kMaxManagedVirtualDisplays = 4;

struct VirtualDisplayRecord {
    std::string deviceName;     // e.g. "\\\\.\\DISPLAY2" (UTF-8)
    std::string displayId;      // Stable host display ID exposed in /api/status
    std::string ownerClientId;  // Viewer clientId that created/owns this output
    int slotIndex = 0;          // 0..3 within MttVDD monitor count
    int requestedWidth = 1920;
    int requestedHeight = 1080;
    bool keepOnDisconnect = true;
    uint64_t createdAtMs = 0;
    uint64_t lastUsedAtMs = 0;
};

struct VirtualDisplayClaimResult {
    bool ok = false;
    bool reused = false;
    bool needsCreate = false;
    int targetMonitorCount = 1;
    int slotIndex = 0;
    std::string existingDeviceName;
    std::string existingDisplayId;
    std::string error;
    std::string errorCode;
};

struct VirtualDisplayReleaseDecision {
    bool allowed = false;
    bool alreadyAbsent = false;
    std::string deviceName;
    std::string error;
    std::string errorCode;
};

class VirtualDisplayOwnershipManager {
public:
    explicit VirtualDisplayOwnershipManager(int maxSlots = kMaxManagedVirtualDisplays)
        : maxSlots_(std::clamp(maxSlots, 1, kMaxManagedVirtualDisplays)) {}

    int maxSlots() const { return maxSlots_; }

    // Records virtual display device names that were already attached before TailRemote_Extend
    // created any output, so they are classified as external and never removed.
    void registerPreExistingOutputs(const std::vector<std::string>& attachedVirtualDevices) {
        std::lock_guard lock(mutex_);
        for (const auto& dev : attachedVirtualDevices) {
            if (dev.empty()) continue;
            if (!isOwnedLocked(dev) && !isExternalLocked(dev)) {
                externalDevices_.push_back(dev);
            }
        }
    }

    // Reconciles ownership table against currently attached virtual outputs.
    // Preserves external classification for still-attached external devices and prunes
    // detached entries if they disappeared externally.
    void syncAttachedOutputs(const std::vector<std::string>& attachedVirtualDevices) {
        std::lock_guard lock(mutex_);
        auto isAttached = [&](std::string_view dev) {
            return std::any_of(attachedVirtualDevices.begin(), attachedVirtualDevices.end(),
                               [&](const std::string& item) { return iequals(item, dev); });
        };
        std::erase_if(owned_, [&](const VirtualDisplayRecord& rec) {
            return !rec.deviceName.empty() && !isAttached(rec.deviceName);
        });
        std::erase_if(externalDevices_, [&](const std::string& dev) {
            return !isAttached(dev);
        });
        for (const auto& dev : attachedVirtualDevices) {
            if (!dev.empty() && !isOwnedLocked(dev) && !isExternalLocked(dev)) {
                externalDevices_.push_back(dev);
            }
        }
    }

    // Plans a claim/ensure-extended operation for a client.
    // Reuses an existing owned virtual display for the same clientId when still attached.
    VirtualDisplayClaimResult planClaim(const std::string& clientId,
                                        const std::vector<std::string>& attachedVirtualDevices,
                                        uint64_t nowMs) {
        std::lock_guard lock(mutex_);
        VirtualDisplayClaimResult res;
        const std::string normalizedClient = normalizeClientId(clientId);

        auto isAttached = [&](std::string_view dev) {
            return std::any_of(attachedVirtualDevices.begin(), attachedVirtualDevices.end(),
                               [&](const std::string& item) { return iequals(item, dev); });
        };

        // 1) Reuse existing owned virtual display for the same clientId (reconnect preservation).
        if (!normalizedClient.empty()) {
            for (auto& rec : owned_) {
                if (rec.ownerClientId == normalizedClient && isAttached(rec.deviceName)) {
                    rec.lastUsedAtMs = nowMs;
                    res.ok = true;
                    res.reused = true;
                    res.needsCreate = false;
                    res.slotIndex = rec.slotIndex;
                    res.existingDeviceName = rec.deviceName;
                    res.existingDisplayId = rec.displayId;
                    res.targetMonitorCount = static_cast<int>(attachedVirtualDevices.size());
                    return res;
                }
            }
        } else if (!owned_.empty()) {
            // Anonymous/local panel click reuses the first attached owned display if present.
            for (auto& rec : owned_) {
                if (isAttached(rec.deviceName)) {
                    rec.lastUsedAtMs = nowMs;
                    res.ok = true;
                    res.reused = true;
                    res.needsCreate = false;
                    res.slotIndex = rec.slotIndex;
                    res.existingDeviceName = rec.deviceName;
                    res.existingDisplayId = rec.displayId;
                    res.targetMonitorCount = static_cast<int>(attachedVirtualDevices.size());
                    return res;
                }
            }
        }

        // 2) Need to create/attach a new virtual display slot without touching external or other clients' outputs.
        const int currentAttachedCount = static_cast<int>(attachedVirtualDevices.size());
        if (currentAttachedCount >= maxSlots_ || static_cast<int>(owned_.size()) >= maxSlots_) {
            res.ok = false;
            res.error = "Maximum virtual display limit reached (" + std::to_string(maxSlots_) + ").";
            res.errorCode = "vdd-limit-reached";
            return res;
        }

        int slot = 0;
        while (slot < maxSlots_ && isSlotUsedLocked(slot)) {
            ++slot;
        }
        if (slot >= maxSlots_) {
            res.ok = false;
            res.error = "No virtual display slot available.";
            res.errorCode = "vdd-limit-reached";
            return res;
        }

        res.ok = true;
        res.reused = false;
        res.needsCreate = true;
        res.slotIndex = slot;
        res.targetMonitorCount = std::clamp(currentAttachedCount + 1, 1, maxSlots_);
        return res;
    }

    // Commits ownership of a newly attached virtual display output.
    void commitOwned(const VirtualDisplayRecord& rec) {
        std::lock_guard lock(mutex_);
        std::erase_if(externalDevices_, [&](const std::string& d) { return iequals(d, rec.deviceName); });
        for (auto& existing : owned_) {
            if (iequals(existing.deviceName, rec.deviceName)) {
                existing = rec;
                existing.ownerClientId = normalizeClientId(rec.ownerClientId);
                return;
            }
        }
        VirtualDisplayRecord copy = rec;
        copy.ownerClientId = normalizeClientId(rec.ownerClientId);
        owned_.push_back(std::move(copy));
    }

    // Updates displayId mapping if Windows re-enumerates display identifiers.
    void updateDisplayId(const std::string& deviceName, const std::string& displayId) {
        std::lock_guard lock(mutex_);
        for (auto& rec : owned_) {
            if (iequals(rec.deviceName, deviceName)) {
                rec.displayId = displayId;
                return;
            }
        }
    }

    // Validates whether a requester (clientId or local host admin) is allowed to remove a display.
    // External (non-owned) virtual displays are NEVER removed.
    // Another client's virtual display is NEVER removed unless requesterIsLocalHost == true.
    VirtualDisplayReleaseDecision authorizeRemoval(const std::string& deviceName,
                                                   const std::string& requesterClientId,
                                                   bool requesterIsLocalHost) const {
        std::lock_guard lock(mutex_);
        VirtualDisplayReleaseDecision dec;
        dec.deviceName = deviceName;

        if (isExternalLocked(deviceName)) {
            dec.allowed = false;
            dec.error = "Cannot remove a virtual display not created by TailRemote_Extend.";
            dec.errorCode = "vdd-external-not-owned";
            return dec;
        }

        const auto it = std::find_if(owned_.begin(), owned_.end(),
                                     [&](const VirtualDisplayRecord& rec) { return iequals(rec.deviceName, deviceName); });
        if (it == owned_.end()) {
            dec.allowed = false;
            dec.error = "Cannot remove an unmanaged virtual display.";
            dec.errorCode = "vdd-not-owned";
            return dec;
        }

        const std::string reqClient = normalizeClientId(requesterClientId);
        const bool sameOwner = !it->ownerClientId.empty() && !reqClient.empty() && it->ownerClientId == reqClient;
        const bool unownedSlot = it->ownerClientId.empty();
        if (!requesterIsLocalHost && !sameOwner && !unownedSlot) {
            dec.allowed = false;
            dec.error = "This virtual display is owned by another connected device.";
            dec.errorCode = "vdd-owned-by-other-client";
            return dec;
        }

        dec.allowed = true;
        return dec;
    }

    void forgetOwned(const std::string& deviceName) {
        std::lock_guard lock(mutex_);
        std::erase_if(owned_, [&](const VirtualDisplayRecord& rec) { return iequals(rec.deviceName, deviceName); });
    }

    std::optional<VirtualDisplayRecord> findByDeviceName(const std::string& deviceName) const {
        std::lock_guard lock(mutex_);
        for (const auto& rec : owned_) {
            if (iequals(rec.deviceName, deviceName)) return rec;
        }
        return std::nullopt;
    }

    std::optional<VirtualDisplayRecord> findByDisplayId(const std::string& displayId) const {
        std::lock_guard lock(mutex_);
        for (const auto& rec : owned_) {
            if (!rec.displayId.empty() && rec.displayId == displayId) return rec;
        }
        return std::nullopt;
    }

    std::optional<VirtualDisplayRecord> findByOwner(const std::string& clientId) const {
        std::lock_guard lock(mutex_);
        const std::string norm = normalizeClientId(clientId);
        if (norm.empty()) return std::nullopt;
        for (const auto& rec : owned_) {
            if (rec.ownerClientId == norm) return rec;
        }
        return std::nullopt;
    }

    bool isExternal(const std::string& deviceName) const {
        std::lock_guard lock(mutex_);
        return isExternalLocked(deviceName);
    }

    std::vector<VirtualDisplayRecord> snapshotOwned() const {
        std::lock_guard lock(mutex_);
        return owned_;
    }

private:
    static bool iequals(std::string_view a, std::string_view b) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i) {
            unsigned char ca = static_cast<unsigned char>(a[i]);
            unsigned char cb = static_cast<unsigned char>(b[i]);
            if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca - 'A' + 'a');
            if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb - 'A' + 'a');
            if (ca != cb) return false;
        }
        return true;
    }

    static std::string normalizeClientId(std::string_view raw) {
        size_t first = raw.find_first_not_of(" \t\r\n");
        if (first == std::string_view::npos) return {};
        size_t last = raw.find_last_not_of(" \t\r\n");
        std::string out(raw.substr(first, last - first + 1));
        if (out.size() > 64) out.resize(64);
        return out;
    }

    bool isOwnedLocked(std::string_view dev) const {
        return std::any_of(owned_.begin(), owned_.end(),
                           [&](const VirtualDisplayRecord& rec) { return iequals(rec.deviceName, dev); });
    }

    bool isExternalLocked(std::string_view dev) const {
        return std::any_of(externalDevices_.begin(), externalDevices_.end(),
                           [&](const std::string& item) { return iequals(item, dev); });
    }

    bool isSlotUsedLocked(int slot) const {
        return std::any_of(owned_.begin(), owned_.end(),
                           [&](const VirtualDisplayRecord& rec) { return rec.slotIndex == slot; });
    }

    int maxSlots_ = kMaxManagedVirtualDisplays;
    mutable std::mutex mutex_;
    std::vector<VirtualDisplayRecord> owned_;
    std::vector<std::string> externalDevices_;
};

} // namespace tv::vdd
