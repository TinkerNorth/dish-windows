// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/SlotIdentityTracker.h"

#include <catch2/catch_test_macros.hpp>

using dish::composer::SlotIdentityTracker;
using dish::reducer::SlotIdentityEntry;

namespace {

SlotIdentityEntry makeEntry(const std::string& id, bool usbDirect, int vid = 0x054C,
                            int pid = 0x0CE6, int unitKey = 1, bool bindable = true,
                            const std::string& boundConn = {}) {
    SlotIdentityEntry e;
    e.id = id;
    e.vendorId = vid;
    e.productId = pid;
    e.unitKey = unitKey;
    e.usbDirect = usbDirect;
    e.bluetooth = false;
    e.bindable = bindable;
    e.boundConnectionId = boundConn;
    return e;
}

} // namespace

TEST_CASE("SlotIdentityTracker tracks twin migrations, redirect chains, and genuine unplugs",
          "[composer][slot_identity]") {
    SlotIdentityTracker tracker;

    // 1. Initial Standard SDL slot appears.
    const auto sdlA = makeEntry("sdl-1", /*usbDirect=*/false);
    CHECK(tracker.sync({sdlA}).empty());
    REQUIRE(tracker.findKnown("sdl-1").has_value());
    CHECK(tracker.resolveLiveSlotId(QStringLiteral("sdl-1"), {sdlA}, std::nullopt, false, false) ==
          QStringLiteral("sdl-1"));

    // 2. Pad claims USB Direct: sdl-1 retires and usb-1 appears -> migration reported & redirect
    //    resolves old id to usb-1.
    const auto usb1 = makeEntry("usb-1", /*usbDirect=*/true);
    const auto mig1 = tracker.sync({usb1});
    REQUIRE(mig1.size() == 1U);
    CHECK(mig1[0].fromId == "sdl-1");
    CHECK(mig1[0].toId == "usb-1");
    CHECK(mig1[0].wasUnbound);
    CHECK(tracker.resolveLiveSlotId(QStringLiteral("sdl-1"), {usb1}, std::nullopt, true, true) ==
          QStringLiteral("usb-1"));

    // 3. Pad reverts to a new SDL id sdl-2 -> multi-hop redirect updates sdl-1 -> sdl-2 too.
    const auto sdl2 = makeEntry("sdl-2", /*usbDirect=*/false);
    const auto mig2 = tracker.sync({sdl2});
    REQUIRE(mig2.size() == 1U);
    CHECK(mig2[0].fromId == "usb-1");
    CHECK(mig2[0].toId == "sdl-2");
    CHECK(tracker.resolveLiveSlotId(QStringLiteral("sdl-1"), {sdl2}, std::nullopt, false, false) ==
          QStringLiteral("sdl-2"));
    CHECK(tracker.resolveLiveSlotId(QStringLiteral("usb-1"), {sdl2}, std::nullopt, false, false) ==
          QStringLiteral("sdl-2"));

    // 4. requireBindable rejects unbindable redirected twin.
    auto unbindableSdl2 = sdl2;
    unbindableSdl2.bindable = false;
    CHECK(
        tracker
            .resolveLiveSlotId(QStringLiteral("sdl-1"), {unbindableSdl2}, std::nullopt, true, false)
            .isEmpty());

    // 5. Genuine unplug drops known entry and redirect chain.
    CHECK(tracker.sync({}).empty());
    CHECK_FALSE(tracker.findKnown("sdl-2").has_value());
    CHECK(tracker.resolveLiveSlotId(QStringLiteral("sdl-1"), {}, std::nullopt, false, false)
              .isEmpty());
}
