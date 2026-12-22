// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure D-49 card context-menu derivation tests: 3-group ordering, <= 5 items,
// hidden-never-dimmed state gating, and destructive actions strictly in Group 3.

#include "core/reducer/CardContextMenu.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <utility>

using dish::reducer::BindingContextAction;
using dish::reducer::BindingMenuFix;
using dish::reducer::BindingMenuItem;
using dish::reducer::BindingMenuState;
using dish::reducer::CardMenuGroup;
using dish::reducer::ControllerContextAction;
using dish::reducer::ControllerMenuItem;
using dish::reducer::ControllerMenuState;
using dish::reducer::deriveBindingContextMenu;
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
    st.connected = true;
    st.bound = false;
    st.bindable = true;

    const auto items = deriveControllerContextMenu(st);
    checkD49Invariants(items);
    REQUIRE(items.size() == 2U);
    CHECK(items[0].action == ControllerContextAction::Open);
    CHECK(items[1].action == ControllerContextAction::Bind);
    CHECK(items[1].group == CardMenuGroup::Action);
}

TEST_CASE("controller context menu: D-88 hardware card offers Switch to Direct, Open binding, and "
          "Unbind in 3 groups",
          "[contextmenu]") {
    ControllerMenuState st;
    st.connected = true;
    st.bound = true;
    st.bindable = true;
    st.pathSupported = true;
    st.directDesired = false;

    const auto items = deriveControllerContextMenu(st);
    checkD49Invariants(items);
    const std::vector<ControllerMenuItem> expected{
        {ControllerContextAction::Open, CardMenuGroup::Primary, false},
        {ControllerContextAction::SwitchToDirect, CardMenuGroup::Action, false},
        {ControllerContextAction::OpenBinding, CardMenuGroup::Action, false},
        {ControllerContextAction::Unbind, CardMenuGroup::Destructive, true},
    };
    CHECK(items == expected);
}

TEST_CASE("controller context menu: Direct active, claim in progress, or offline hides unavailable "
          "actions",
          "[contextmenu]") {
    ControllerMenuState st;
    st.connected = true;
    st.bound = true;
    st.pathSupported = true;
    st.directDesired = true;
    st.claimInProgress = false;

    // Already Direct: SwitchToDirect omitted, Open / OpenBinding / Unbind remain.
    const auto directItems = deriveControllerContextMenu(st);
    checkD49Invariants(directItems);
    const std::vector<ControllerMenuItem> expectedDirect{
        {ControllerContextAction::Open, CardMenuGroup::Primary, false},
        {ControllerContextAction::OpenBinding, CardMenuGroup::Action, false},
        {ControllerContextAction::Unbind, CardMenuGroup::Destructive, true},
    };
    CHECK(directItems == expectedDirect);

    // While a Direct claim is running, SwitchToDirect is omitted (never dimmed).
    st.directDesired = false;
    st.claimInProgress = true;
    const auto claimingItems = deriveControllerContextMenu(st);
    checkD49Invariants(claimingItems);
    CHECK(claimingItems == expectedDirect);

    // Unbound pad eligible for USB Direct (C10): Open, SwitchToDirect, Bind.
    ControllerMenuState offer;
    offer.connected = true;
    offer.bound = false;
    offer.bindable = true;
    offer.pathSupported = true;
    offer.directDesired = false;
    const auto offerItems = deriveControllerContextMenu(offer);
    checkD49Invariants(offerItems);
    const std::vector<ControllerMenuItem> expectedOffer{
        {ControllerContextAction::Open, CardMenuGroup::Primary, false},
        {ControllerContextAction::SwitchToDirect, CardMenuGroup::Action, false},
        {ControllerContextAction::Bind, CardMenuGroup::Action, false},
    };
    CHECK(offerItems == expectedOffer);

    // Offline remembered pad (C15): Open only.
    ControllerMenuState offline;
    offline.connected = false;
    offline.bound = true;
    offline.pathSupported = true;
    const auto offlineItems = deriveControllerContextMenu(offline);
    checkD49Invariants(offlineItems);
    REQUIRE(offlineItems.size() == 1U);
    CHECK(offlineItems[0].action == ControllerContextAction::Open);
}

TEST_CASE("controller context menu: registering or unbindable receiver omits unavailable actions",
          "[contextmenu]") {
    ControllerMenuState reg;
    reg.connected = true;
    reg.bound = true;
    reg.pathSupported = true;
    reg.registering = true;
    const auto regItems = deriveControllerContextMenu(reg);
    checkD49Invariants(regItems);
    REQUIRE(regItems.size() == 1U);
    CHECK(regItems[0].action == ControllerContextAction::Open);

    ControllerMenuState receiver;
    receiver.connected = true;
    receiver.bound = false;
    receiver.bindable = false;
    const auto recvItems = deriveControllerContextMenu(receiver);
    checkD49Invariants(recvItems);
    REQUIRE(recvItems.size() == 1U);
    CHECK(recvItems[0].action == ControllerContextAction::Open);
}

TEST_CASE("binding context menu: healthy and every fix/recovery arm obey D-49 and D-88",
          "[contextmenu]") {
    const auto healthy = deriveBindingContextMenu(BindingMenuState{BindingMenuFix::None});
    checkD49Invariants(healthy);
    const std::vector<BindingMenuItem> expectedHealthy{
        {BindingContextAction::Open, CardMenuGroup::Primary, false},
        {BindingContextAction::EditBinding, CardMenuGroup::Action, false},
        {BindingContextAction::Unbind, CardMenuGroup::Destructive, true},
    };
    CHECK(healthy == expectedHealthy);

    const std::vector<std::pair<BindingMenuFix, BindingContextAction>> cases{
        {BindingMenuFix::Pair, BindingContextAction::Pair},
        {BindingMenuFix::Reconnect, BindingContextAction::Reconnect},
        {BindingMenuFix::SwitchToDirect, BindingContextAction::SwitchToDirect},
        {BindingMenuFix::Allow, BindingContextAction::Allow},
        {BindingMenuFix::SeeWhy, BindingContextAction::SeeWhy},
        {BindingMenuFix::SeeAll, BindingContextAction::SeeAll},
        {BindingMenuFix::BindElsewhere, BindingContextAction::BindElsewhere},
        {BindingMenuFix::TryAgain, BindingContextAction::TryAgain},
    };
    for (const auto& [fix, expectedAction] : cases) {
        const auto items = deriveBindingContextMenu(BindingMenuState{fix});
        checkD49Invariants(items);
        const std::vector<BindingMenuItem> expected{
            {BindingContextAction::Open, CardMenuGroup::Primary, false},
            {expectedAction, CardMenuGroup::Action, false},
            {BindingContextAction::EditBinding, CardMenuGroup::Action, false},
            {BindingContextAction::Unbind, CardMenuGroup::Destructive, true},
        };
        CHECK(items == expected);
    }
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
