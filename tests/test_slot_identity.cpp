// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/reducer/SlotIdentity.h"

#include <catch2/catch_test_macros.hpp>

using namespace dish::reducer;

TEST_CASE("resolveLiveSlotId preserves controller identity across Standard <-> Direct swap",
          "[slotidentity][d82]") {
    const std::string directId = directSlotId(DirectPadKey{0x054C, 0x0CE6, kNoReceiverSlot, 0});

    SECTION("Standard -> Direct migrates open SDL slot to Direct synthetic twin") {
        const SlotIdentityEntry sdlKnown{
            "sdl:3", 0x054C, 0x0CE6, /*usbDirect=*/false, /*bluetooth=*/false, true, 0, "conn-1"};
        const std::vector<SlotIdentityEntry> live{
            {directId, 0x054C, 0x0CE6, /*usbDirect=*/true, /*bluetooth=*/false, true, 0, "conn-1"},
        };
        CHECK(resolveLiveSlotId("sdl:3", live, sdlKnown) == directId);
        CHECK(resolveLiveSlotId("sdl:3", live, sdlKnown, /*requireBindable=*/true) == directId);
    }

    SECTION("Direct -> Standard migrates Direct synthetic slot back to re-enumerated SDL slot") {
        const std::vector<SlotIdentityEntry> live{
            {"sdl:7", 0x054C, 0x0CE6, /*usbDirect=*/false, /*bluetooth=*/false, true, 0, ""},
        };
        // No cached entry needed because parseDirectSlotId recovers (vid, pid, unit).
        CHECK(resolveLiveSlotId(directId, live) == "sdl:7");
        CHECK(resolveLiveSlotId(directId, live, std::nullopt, /*requireBindable=*/true) == "sdl:7");
    }

    SECTION("Direct -> Standard stays resolved even for unbound slots when unit 0 matches") {
        const SlotIdentityEntry sdlKnown{
            "sdl:3", 0x054C, 0x0CE6, /*usbDirect=*/false, /*bluetooth=*/false, true, 0, ""};
        const std::vector<SlotIdentityEntry> live{
            {directId, 0x054C, 0x0CE6, /*usbDirect=*/true, /*bluetooth=*/false, true, 0, ""},
        };
        CHECK(resolveLiveSlotId("sdl:3", live, sdlKnown) == directId);
    }
}

TEST_CASE("resolveLiveSlotId keeps distinct twin identity for two identical pads",
          "[slotidentity][d82]") {
    const std::string unit0Direct = directSlotId(DirectPadKey{0x054C, 0x0CE6, kNoReceiverSlot, 0});
    const std::string unit1Direct = directSlotId(DirectPadKey{0x054C, 0x0CE6, kNoReceiverSlot, 1});

    const std::vector<SlotIdentityEntry> liveStandard{
        {"sdl:10", 0x054C, 0x0CE6, false, false, true, 0, "conn-a"},
        {"sdl:11", 0x054C, 0x0CE6, false, false, true, 1, ""},
    };

    CHECK(resolveLiveSlotId(unit0Direct, liveStandard) == "sdl:10");
    CHECK(resolveLiveSlotId(unit1Direct, liveStandard) == "sdl:11");

    // Bound slot never stolen when an unbound twin disappears.
    const std::vector<SlotIdentityEntry> liveOnlyBound{
        {"sdl:10", 0x054C, 0x0CE6, false, false, true, 0, "conn-a"},
    };
    CHECK(resolveLiveSlotId(unit1Direct, liveOnlyBound).empty());

    // Unplugging Pad 1 of two identical UNBOUND pads never hijacks surviving Pad 0
    // (same transport OR cross-transport OR pre-existing candidate).
    const SlotIdentityEntry pad1SdlKnown{"sdl:11", 0x054C, 0x0CE6, /*usbDirect=*/false,
                                         false,    true,   1,      ""};
    const std::vector<SlotIdentityEntry> pad0StandardSurvives{
        {"sdl:10", 0x054C, 0x0CE6, /*usbDirect=*/false, false, true, 0, "",
         /*existedPriorTick=*/true},
    };
    CHECK(resolveLiveSlotId("sdl:11", pad0StandardSurvives, pad1SdlKnown).empty());
    CHECK(resolveLiveSlotId(unit1Direct, pad0StandardSurvives).empty());

    const std::vector<SlotIdentityEntry> pad0DirectSurvives{
        {unit0Direct, 0x054C, 0x0CE6, /*usbDirect=*/true, false, true, 0, "",
         /*existedPriorTick=*/true},
    };
    CHECK(resolveLiveSlotId(unit1Direct, pad0DirectSurvives).empty());
    CHECK(resolveLiveSlotId("sdl:11", pad0DirectSurvives, pad1SdlKnown).empty());

    // Even at unit 0, a pre-existing twin already live before departure is never hijacked.
    const SlotIdentityEntry pad0SdlKnown{"sdl:10", 0x054C, 0x0CE6, /*usbDirect=*/false,
                                         false,    true,   0,      ""};
    CHECK(resolveLiveSlotId("sdl:10", pad0DirectSurvives, pad0SdlKnown).empty());
}

TEST_CASE("resolveLiveSlotId isolates Bluetooth slots and receiver child slots",
          "[slotidentity][d82]") {
    const std::string wiredDirect = directSlotId(DirectPadKey{0x054C, 0x0CE6, kNoReceiverSlot, 0});
    const std::vector<SlotIdentityEntry> liveBoth{
        {wiredDirect, 0x054C, 0x0CE6, true, false, true, 0, ""},
        {"sdl:5", 0x054C, 0x0CE6, false, /*bluetooth=*/true, true, 0, ""},
    };
    // Live Bluetooth pad stays pinned to itself even when preferDirectTwin is true.
    CHECK(resolveLiveSlotId("sdl:5", liveBoth, std::nullopt, true, true) == "sdl:5");

    // Disconnected Bluetooth pad must NOT fall onto wired twin.
    const SlotIdentityEntry btKnown{"sdl:5", 0x054C, 0x0CE6, false, /*bluetooth=*/true,
                                    true,    0,      ""};
    const std::vector<SlotIdentityEntry> liveWiredOnly{
        {wiredDirect, 0x054C, 0x0CE6, true, false, true, 0, ""},
    };
    CHECK(resolveLiveSlotId("sdl:5", liveWiredOnly, btKnown).empty());

    // Departed receiver slot must NEVER jump to a sibling slot under the same dongle.
    const std::string rx0 = directSlotId(DirectPadKey{0x28DE, 0x1142, 0, 0});
    const std::string rx1 = directSlotId(DirectPadKey{0x28DE, 0x1142, 1, 0});
    const std::vector<SlotIdentityEntry> liveSibling{
        {rx1, 0x28DE, 0x1142, true, false, true, 0, ""},
    };
    CHECK(resolveLiveSlotId(rx0, liveSibling).empty());
    CHECK(resolveLiveSlotId(rx1, liveSibling) == rx1);
}

TEST_CASE("preselectUnboundDestination picks sole paired ready PC across transports",
          "[slotidentity][d82]") {
    SECTION("One paired ready Satellite pre-selects it (ignores offline hosts)") {
        const auto res = preselectUnboundDestination(
            false, {
                       {"sat-live", DestinationKind::Satellite, true, true},
                       {"sat-offline", DestinationKind::Satellite, true, false},
                   });
        REQUIRE(res.autoSelected);
        CHECK(res.hostId == "sat-live");
        CHECK(res.hostKind == DestinationKind::Satellite);
    }

    SECTION("One paired ready Moonlight host pre-selects it") {
        const auto res = preselectUnboundDestination(
            false, {
                       {"moon-1", DestinationKind::Moonlight, true, true},
                       {"moon-unpaired", DestinationKind::Moonlight, false, false},
                   });
        REQUIRE(res.autoSelected);
        CHECK(res.hostId == "moon-1");
        CHECK(res.hostKind == DestinationKind::Moonlight);
    }

    SECTION("Multiple paired ready PCs leaves destination unselected") {
        const auto res = preselectUnboundDestination(
            false, {
                       {"sat-live", DestinationKind::Satellite, true, true},
                       {"moon-1", DestinationKind::Moonlight, true, true},
                   });
        CHECK_FALSE(res.autoSelected);
        CHECK(res.hostId.empty());
    }

    SECTION("Already-bound controller is never auto-reselected") {
        const auto res = preselectUnboundDestination(
            true, {
                      {"sat-live", DestinationKind::Satellite, true, true},
                  });
        CHECK_FALSE(res.autoSelected);
    }
}
