// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure D-49 card context-menu derivation tests: 3-group ordering, <= 5 items,
// hidden-never-dimmed state gating, and destructive actions strictly in Group 3.

#include "core/reducer/CardContextMenu.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>

using dish::reducer::CardMenuGroup;
using dish::reducer::ControllerContextAction;
using dish::reducer::ControllerMenuItem;
using dish::reducer::ControllerMenuState;
using dish::reducer::deriveControllerContextMenu;
using dish::reducer::derivePcContextMenu;
using dish::reducer::kMaxCardContextMenuItems;
using dish::reducer::PcContextAction;
using dish::reducer::PcMenuItem;
using dish::reducer::PcMenuState;

namespace {

template <typename Item> void checkD49Invariants(const std::vector<Item>& items) {
    REQUIRE_FALSE(items.empty());
    CHECK(items.size() <= kMaxCardContextMenuItems);
    CHECK(items.front().group == CardMenuGroup::Primary);
    CHECK_FALSE(items.front().destructive);

    for (std::size_t i = 1; i < items.size(); ++i) {
        CHECK(static_cast<int>(items[i].group) >= static_cast<int>(items[i - 1].group));
    }
    for (const auto& item : items) {
        if (item.destructive) { CHECK(item.group == CardMenuGroup::Destructive); }
    }
}

} // namespace

TEST_CASE("controller context menu: unbound bindable pad offers Open and Bind", "[contextmenu]") {
    ControllerMenuState st;
    st.bound = false;
    st.bindable = true;

    const auto items = deriveControllerContextMenu(st);
    checkD49Invariants(items);
    REQUIRE(items.size() == 2U);
    CHECK(items[0].action == ControllerContextAction::Open);
    CHECK(items[1].action == ControllerContextAction::Bind);
    CHECK(items[1].group == CardMenuGroup::Action);
}

TEST_CASE("controller context menu: bound pad with mic and USB Direct stays <= 5 items in 3 groups",
          "[contextmenu]") {
    ControllerMenuState st;
    st.bound = true;
    st.bindable = true;
    st.micArmed = true;
    st.micMuted = false;
    st.pathSupported = true;
    st.directDesired = false;

    const auto items = deriveControllerContextMenu(st);
    checkD49Invariants(items);
    const std::vector<ControllerMenuItem> expected{
        {ControllerContextAction::Open, CardMenuGroup::Primary, false},
        {ControllerContextAction::Configure, CardMenuGroup::Action, false},
        {ControllerContextAction::MuteMic, CardMenuGroup::Action, false},
        {ControllerContextAction::SwitchToDirect, CardMenuGroup::Action, false},
        {ControllerContextAction::Unbind, CardMenuGroup::Destructive, true},
    };
    CHECK(items == expected);
}

TEST_CASE("controller context menu: muted mic and Direct active flip verbs; claim hides path",
          "[contextmenu]") {
    ControllerMenuState st;
    st.bound = true;
    st.micArmed = true;
    st.micMuted = true;
    st.pathSupported = true;
    st.directDesired = true;
    st.claimInProgress = false;

    const auto idleItems = deriveControllerContextMenu(st);
    checkD49Invariants(idleItems);
    REQUIRE(idleItems.size() == 5U);
    CHECK(idleItems[2].action == ControllerContextAction::UnmuteMic);
    CHECK(idleItems[3].action == ControllerContextAction::SwitchToStandard);

    // While a Direct claim is running, the path switch is omitted (never dimmed).
    st.claimInProgress = true;
    const auto claimingItems = deriveControllerContextMenu(st);
    checkD49Invariants(claimingItems);
    REQUIRE(claimingItems.size() == 4U);
    CHECK(claimingItems[3].action == ControllerContextAction::Unbind);
}

TEST_CASE("controller context menu: registering or unbindable receiver omits unavailable actions",
          "[contextmenu]") {
    ControllerMenuState reg;
    reg.bound = true;
    reg.micArmed = true;
    reg.pathSupported = true;
    reg.registering = true;
    const auto regItems = deriveControllerContextMenu(reg);
    checkD49Invariants(regItems);
    REQUIRE(regItems.size() == 1U);
    CHECK(regItems[0].action == ControllerContextAction::Open);

    ControllerMenuState receiver;
    receiver.bound = false;
    receiver.bindable = false;
    const auto recvItems = deriveControllerContextMenu(receiver);
    checkD49Invariants(recvItems);
    REQUIRE(recvItems.size() == 1U);
    CHECK(recvItems[0].action == ControllerContextAction::Open);
}

TEST_CASE("pc context menu: paired live Satellite offers Open, Disconnect, Pair again, and Forget",
          "[contextmenu]") {
    PcMenuState st;
    st.paired = true;
    st.liveLink = true;
    st.isMoonlight = false;
    st.canOpenDetail = true;

    const auto items = derivePcContextMenu(st);
    checkD49Invariants(items);
    const std::vector<PcMenuItem> expected{
        {PcContextAction::Open, CardMenuGroup::Primary, false},
        {PcContextAction::Disconnect, CardMenuGroup::Action, false},
        {PcContextAction::PairAgain, CardMenuGroup::Action, false},
        {PcContextAction::Forget, CardMenuGroup::Destructive, true},
    };
    CHECK(items == expected);
}

TEST_CASE("pc context menu: paired offline Moonlight offers Open, Connect, and Forget",
          "[contextmenu]") {
    PcMenuState st;
    st.paired = true;
    st.liveLink = false;
    st.isMoonlight = true;
    st.canOpenDetail = true;

    const auto items = derivePcContextMenu(st);
    checkD49Invariants(items);
    REQUIRE(items.size() == 3U);
    CHECK(items[0].action == PcContextAction::Open);
    CHECK(items[1].action == PcContextAction::Connect);
    CHECK(items[2].action == PcContextAction::Forget);
    CHECK(items[2].destructive);
}

TEST_CASE("pc context menu: connecting, stale, busy, and discovered states expose exact actions",
          "[contextmenu]") {
    PcMenuState connecting;
    connecting.paired = true;
    connecting.connecting = true;
    const auto connItems = derivePcContextMenu(connecting);
    checkD49Invariants(connItems);
    REQUIRE(connItems.size() == 3U);
    CHECK(connItems[1].action == PcContextAction::Cancel);
    CHECK(connItems[2].action == PcContextAction::Forget);

    PcMenuState stale;
    stale.paired = true;
    stale.needsPairing = true;
    const auto staleItems = derivePcContextMenu(stale);
    checkD49Invariants(staleItems);
    REQUIRE(staleItems.size() == 3U);
    CHECK(staleItems[1].action == PcContextAction::PairAgain);

    PcMenuState busy;
    busy.paired = true;
    busy.serverBusy = true;
    busy.isMoonlight = true;
    const auto busyItems = derivePcContextMenu(busy);
    checkD49Invariants(busyItems);
    REQUIRE(busyItems.size() == 3U);
    CHECK(busyItems[1].action == PcContextAction::Retry);

    // Discovered unpaired Satellite has no detail page: Group 1 is Pair only.
    PcMenuState foundSat;
    foundSat.paired = false;
    foundSat.canOpenDetail = false;
    const auto foundSatItems = derivePcContextMenu(foundSat);
    checkD49Invariants(foundSatItems);
    REQUIRE(foundSatItems.size() == 1U);
    CHECK(foundSatItems[0].action == PcContextAction::Pair);

    // Discovered unpaired Moonlight has detail page + Pair/Cancel, no Forget.
    PcMenuState foundMoon;
    foundMoon.paired = false;
    foundMoon.isMoonlight = true;
    foundMoon.canOpenDetail = true;
    foundMoon.pairing = true;
    const auto foundMoonItems = derivePcContextMenu(foundMoon);
    checkD49Invariants(foundMoonItems);
    REQUIRE(foundMoonItems.size() == 2U);
    CHECK(foundMoonItems[0].action == PcContextAction::Open);
    CHECK(foundMoonItems[1].action == PcContextAction::Cancel);
}
