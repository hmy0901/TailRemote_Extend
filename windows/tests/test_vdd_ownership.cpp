#include "../host/VirtualDisplayOwnership.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace tv::vdd;

static int g_checks = 0;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        ++g_checks;                                                                      \
        if (!(cond)) {                                                                   \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);         \
            std::exit(1);                                                                \
        }                                                                                \
    } while (0)

namespace {

void testExternalProtection() {
    VirtualDisplayOwnershipManager mgr;
    mgr.registerPreExistingOutputs({"\\\\.\\DISPLAY2"});
    CHECK(mgr.isExternal("\\\\.\\DISPLAY2"));
    CHECK(mgr.isExternal("\\\\.\\display2"));

    // Neither remote client nor local host may remove an external virtual display.
    auto decRemote = mgr.authorizeRemoval("\\\\.\\DISPLAY2", "client-a", false);
    CHECK(!decRemote.allowed);
    CHECK(decRemote.errorCode == "vdd-external-not-owned");

    auto decLocal = mgr.authorizeRemoval("\\\\.\\DISPLAY2", "", true);
    CHECK(!decLocal.allowed);
    CHECK(decLocal.errorCode == "vdd-external-not-owned");
}

void testCreateReuseAndOwnership() {
    VirtualDisplayOwnershipManager mgr;

    // First client claims a virtual display when none are attached.
    auto claim1 = mgr.planClaim("client-a", {}, 1000);
    CHECK(claim1.ok);
    CHECK(!claim1.reused);
    CHECK(claim1.needsCreate);
    CHECK(claim1.slotIndex == 0);
    CHECK(claim1.targetMonitorCount == 1);

    mgr.commitOwned({"\\\\.\\DISPLAY2", "disp-2", "client-a", claim1.slotIndex, 1920, 1080, true, 1000, 1000});

    // Same client reconnecting must reuse its existing virtual display without creating a new one.
    auto claimReconnect = mgr.planClaim("client-a", {"\\\\.\\DISPLAY2"}, 2000);
    CHECK(claimReconnect.ok);
    CHECK(claimReconnect.reused);
    CHECK(!claimReconnect.needsCreate);
    CHECK(claimReconnect.existingDeviceName == "\\\\.\\DISPLAY2");
    CHECK(claimReconnect.existingDisplayId == "disp-2");

    // Different client cannot remove client-a's virtual display.
    auto denyOther = mgr.authorizeRemoval("\\\\.\\DISPLAY2", "client-b", false);
    CHECK(!denyOther.allowed);
    CHECK(denyOther.errorCode == "vdd-owned-by-other-client");

    // Same client IS allowed to remove its own virtual display.
    auto allowOwner = mgr.authorizeRemoval("\\\\.\\DISPLAY2", "client-a", false);
    CHECK(allowOwner.allowed);

    // Local host UI IS allowed to remove any TailRemote_Extend-owned virtual display.
    auto allowLocal = mgr.authorizeRemoval("\\\\.\\DISPLAY2", "", true);
    CHECK(allowLocal.allowed);
}

void testMultiDeviceCapacityAndLimits() {
    VirtualDisplayOwnershipManager mgr(4);
    mgr.registerPreExistingOutputs({"\\\\.\\DISPLAY2"});

    // 1 pre-existing external + 3 managed slots = 4 total (max).
    std::vector<std::string> attached = {"\\\\.\\DISPLAY2"};

    for (int i = 0; i < 3; ++i) {
        std::string cid = "device-" + std::to_string(i + 1);
        auto claim = mgr.planClaim(cid, attached, 1000 + static_cast<uint64_t>(i));
        CHECK(claim.ok);
        CHECK(claim.needsCreate);
        CHECK(claim.targetMonitorCount == i + 2);
        std::string dev = "\\\\.\\DISPLAY" + std::to_string(i + 3);
        mgr.commitOwned({dev, "disp-" + std::to_string(i + 3), cid, claim.slotIndex, 1920, 1080, true, 1000, 1000});
        attached.push_back(dev);
    }

    // 5th virtual display must be explicitly rejected with vdd-limit-reached.
    auto overflow = mgr.planClaim("device-4", attached, 5000);
    CHECK(!overflow.ok);
    CHECK(overflow.errorCode == "vdd-limit-reached");

    // Existing client can still reconnect and reuse its slot even at capacity.
    auto reuseAtCap = mgr.planClaim("device-2", attached, 6000);
    CHECK(reuseAtCap.ok);
    CHECK(reuseAtCap.reused);
    CHECK(reuseAtCap.existingDeviceName == "\\\\.\\DISPLAY4");

    // Removing device-2 frees one slot without touching external or sibling devices.
    CHECK(mgr.authorizeRemoval("\\\\.\\DISPLAY4", "device-2", false).allowed);
    mgr.forgetOwned("\\\\.\\DISPLAY4");
    attached = {"\\\\.\\DISPLAY2", "\\\\.\\DISPLAY3", "\\\\.\\DISPLAY5"};
    mgr.syncAttachedOutputs(attached);
    CHECK(mgr.isExternal("\\\\.\\DISPLAY2"));
    CHECK(mgr.findByOwner("device-1").has_value());
    CHECK(!mgr.findByOwner("device-2").has_value());
    CHECK(mgr.findByOwner("device-3").has_value());

    // Now device-4 can claim the freed slot.
    auto claimAfterFree = mgr.planClaim("device-4", attached, 7000);
    CHECK(claimAfterFree.ok);
    CHECK(claimAfterFree.needsCreate);
}

} // namespace

int main() {
    testExternalProtection();
    testCreateReuseAndOwnership();
    testMultiDeviceCapacityAndLimits();
    std::printf("test_vdd_ownership: %d checks passed\n", g_checks);
    return 0;
}
