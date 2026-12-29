// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/input/SpecialKeyMap.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <string_view>

using dish::input::diffPointerButtonsToMoonlight;
using dish::input::lookupSpecialKey;
using dish::input::proto7ModsToMoonlightMods;

TEST_CASE("lookupSpecialKey covers all 21 Play-window special key tokens", "[core][input]") {
    constexpr std::array<std::string_view, 21> kTokens{
        "altTab", "win",       "ctrlAltDel", "esc",  "showDesktop", "altF4",  "ctrlShiftEsc",
        "guide",  "backspace", "enter",      "tab",  "space",       "delete", "home",
        "end",    "right",     "left",       "down", "up",          "ctrl",   "alt",
    };
    for (const auto token : kTokens) {
        const auto m = lookupSpecialKey(token);
        REQUIRE(m.has_value());
        CHECK(m->hidUsage != 0U);
    }

    const auto altTab = lookupSpecialKey("altTab");
    REQUIRE(altTab.has_value());
    CHECK(altTab->hidUsage == 0x2BU);
    CHECK(altTab->proto7Mods == dish::proto7::kModLAlt);

    const auto cad = lookupSpecialKey("ctrlAltDel");
    REQUIRE(cad.has_value());
    CHECK(cad->hidUsage == 0x4CU);
    CHECK(cad->proto7Mods ==
          static_cast<std::uint8_t>(dish::proto7::kModLCtrl | dish::proto7::kModLAlt));

    const auto guide = lookupSpecialKey("guide");
    REQUIRE(guide.has_value());
    CHECK(guide->hidUsage == 0x0AU);
    CHECK(guide->proto7Mods == dish::proto7::kModLMeta);

    CHECK_FALSE(lookupSpecialKey("").has_value());
    CHECK_FALSE(lookupSpecialKey("unknownKey").has_value());
}

TEST_CASE("proto7ModsToMoonlightMods maps left and right HID modifiers", "[core][input]") {
    CHECK(proto7ModsToMoonlightMods(0U) == 0U);
    CHECK(proto7ModsToMoonlightMods(dish::proto7::kModLShift) == dish::moonlight::kModShift);
    CHECK(proto7ModsToMoonlightMods(dish::proto7::kModRShift) == dish::moonlight::kModShift);
    CHECK(proto7ModsToMoonlightMods(dish::proto7::kModLCtrl) == dish::moonlight::kModCtrl);
    CHECK(proto7ModsToMoonlightMods(dish::proto7::kModRCtrl) == dish::moonlight::kModCtrl);
    CHECK(proto7ModsToMoonlightMods(dish::proto7::kModLAlt) == dish::moonlight::kModAlt);
    CHECK(proto7ModsToMoonlightMods(dish::proto7::kModRAlt) == dish::moonlight::kModAlt);
    CHECK(proto7ModsToMoonlightMods(dish::proto7::kModLMeta) == dish::moonlight::kModMeta);
    CHECK(proto7ModsToMoonlightMods(dish::proto7::kModRMeta) == dish::moonlight::kModMeta);

    const auto combo = static_cast<std::uint8_t>(dish::proto7::kModLCtrl | dish::proto7::kModRAlt |
                                                 dish::proto7::kModLShift);
    CHECK(proto7ModsToMoonlightMods(combo) ==
          static_cast<std::uint8_t>(dish::moonlight::kModCtrl | dish::moonlight::kModAlt |
                                    dish::moonlight::kModShift));
}

TEST_CASE("diffPointerButtonsToMoonlight emits exact press and release transitions",
          "[core][input]") {
    const auto unchanged =
        diffPointerButtonsToMoonlight(dish::proto7::kPtrBtnLeft, dish::proto7::kPtrBtnLeft);
    CHECK(unchanged.count == 0U);

    const auto pressTwo = diffPointerButtonsToMoonlight(
        0U, static_cast<std::uint8_t>(dish::proto7::kPtrBtnLeft | dish::proto7::kPtrBtnRight));
    REQUIRE(pressTwo.count == 2U);
    CHECK(pressTwo.changes[0].moonlightButton == dish::moonlight::kMouseBtnLeft);
    CHECK(pressTwo.changes[0].down);
    CHECK(pressTwo.changes[1].moonlightButton == dish::moonlight::kMouseBtnRight);
    CHECK(pressTwo.changes[1].down);

    const auto swap =
        diffPointerButtonsToMoonlight(dish::proto7::kPtrBtnLeft, dish::proto7::kPtrBtnX2);
    REQUIRE(swap.count == 2U);
    CHECK(swap.changes[0].moonlightButton == dish::moonlight::kMouseBtnLeft);
    CHECK_FALSE(swap.changes[0].down);
    CHECK(swap.changes[1].moonlightButton == dish::moonlight::kMouseBtnX2);
    CHECK(swap.changes[1].down);
}
