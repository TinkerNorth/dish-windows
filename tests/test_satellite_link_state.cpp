// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// What a satellite's link is called, for every session, every standing and
// whether the last scan saw it.

#include "core/reducer/SatelliteLinkState.h"

#include <catch2/catch_test_macros.hpp>

using dish::reducer::satelliteLinkState;
using dish::reducer::SatelliteTrust;
using dish::reducer::SessionPresence;
using dish::reducer::UiLinkState;

TEST_CASE("satellite link: with no session it is the trust, then whether it was seen",
          "[linkstate]") {
    struct Row {
        SatelliteTrust trust;
        bool isSeen;
        UiLinkState expected;
    };
    const Row rows[] = {
        // No key, and nobody refused one: a PC this device is not paired with.
        {SatelliteTrust::NotPaired, true, UiLinkState::Found},
        {SatelliteTrust::NotPaired, false, UiLinkState::Saved},
        {SatelliteTrust::Paired, true, UiLinkState::Ready},
        {SatelliteTrust::Paired, false, UiLinkState::Saved},
        // It forgot this device, whether or not it answers now.
        {SatelliteTrust::Refused, true, UiLinkState::Stale},
        {SatelliteTrust::Refused, false, UiLinkState::Stale},
    };
    for (const Row& row : rows) {
        CAPTURE(static_cast<int>(row.trust), row.isSeen);
        CHECK(satelliteLinkState(SessionPresence::Idle, row.trust, row.isSeen) == row.expected);
    }
}

TEST_CASE("satellite link: a session that is up or coming up outranks the rest", "[linkstate]") {
    for (const auto trust :
         {SatelliteTrust::NotPaired, SatelliteTrust::Paired, SatelliteTrust::Refused}) {
        for (const bool isSeen : {false, true}) {
            CAPTURE(static_cast<int>(trust), isSeen);
            CHECK(satelliteLinkState(SessionPresence::Linking, trust, isSeen) ==
                  UiLinkState::Connecting);
            CHECK(satelliteLinkState(SessionPresence::Live, trust, isSeen) ==
                  UiLinkState::Connected);
            CHECK(satelliteLinkState(SessionPresence::Faltering, trust, isSeen) ==
                  UiLinkState::Unstable);
        }
    }
}
