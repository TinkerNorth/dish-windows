// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Which standing Moonlight bindings to put back when a pad appears, and under
// which slot (pure Qt-free dish_pure_core).

#include "core/moonlight/MoonlightBindingReattach.h"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <unordered_set>

using dish::moonlight::bindingsToReattach;
using dish::moonlight::MoonlightBindingFact;
using dish::moonlight::PresentPad;

namespace {

const std::string kPad = "sdl:1";
const std::string kOtherPad = "sdl:2";
const std::string kHost = "ml:ip:192.168.0.2";
const std::string kDualSense = "guid:0300aabb/serial:11:22:33";
const std::string kSecondDualSense = "guid:0300aabb/serial:44:55:66";

MoonlightBindingFact standing(const std::string& slot, const std::string& identity = {}) {
    MoonlightBindingFact binding;
    binding.slotId = slot;
    binding.hostId = kHost;
    binding.padIdentity = identity;
    return binding;
}

const std::unordered_set<std::string> kNone;

} // namespace

TEST_CASE("a record without an identity follows its slot id and learns the pad's identity",
          "[moonlight][binding][reattach]") {
    const auto plan = bindingsToReattach({standing(kPad)}, {{kPad, kDualSense}}, kNone);
    REQUIRE(plan.size() == 1);
    CHECK(plan.front().binding.slotId == kPad);
    CHECK(plan.front().binding.hostId == kHost);
    CHECK(plan.front().slotId == kPad);
    CHECK(plan.front().identity == kDualSense);
}

TEST_CASE("a record with an identity follows its pad to the slot it holds now",
          "[moonlight][binding][reattach]") {
    const auto plan =
        bindingsToReattach({standing(kPad, kDualSense)}, {{kOtherPad, kDualSense}}, kNone);
    REQUIRE(plan.size() == 1);
    CHECK(plan.front().binding.slotId == kPad);
    CHECK(plan.front().slotId == kOtherPad);
    CHECK(plan.front().identity == kDualSense);
}

TEST_CASE("a record with an identity ignores another pad that took its old slot id",
          "[moonlight][binding][reattach]") {
    CHECK(bindingsToReattach({standing(kPad, kDualSense)}, {{kPad, kSecondDualSense}}, kNone)
              .empty());
}

TEST_CASE("two records of one identity take two pads, never the same one",
          "[moonlight][binding][reattach]") {
    const auto plan =
        bindingsToReattach({standing(kPad, kDualSense), standing(kOtherPad, kDualSense)},
                           {{kOtherPad, kDualSense}, {kPad, kDualSense}}, kNone);
    REQUIRE(plan.size() == 2);
    CHECK(plan[0].slotId == kOtherPad);
    CHECK(plan[1].slotId == kPad);
}

TEST_CASE("a pad that is not here or already drives its host is left alone",
          "[moonlight][binding][reattach]") {
    CHECK(bindingsToReattach({standing(kPad)}, {}, kNone).empty());
    CHECK(bindingsToReattach({standing(kPad)}, {{kPad, {}}}, {kPad}).empty());
}

TEST_CASE("the driving check applies to the slot the pad holds now, not the one the record names",
          "[moonlight][binding][reattach]") {
    const auto standingPad = standing(kPad, kDualSense);
    CHECK(bindingsToReattach({standingPad}, {{kOtherPad, kDualSense}}, {kOtherPad}).empty());
    CHECK(bindingsToReattach({standingPad}, {{kOtherPad, kDualSense}}, {kPad}).size() == 1);
}

TEST_CASE("a record never lands on a slot that carries no binding",
          "[moonlight][binding][reattach]") {
    CHECK(bindingsToReattach({standing(kPad)}, {{kPad, kDualSense, false}}, kNone).empty());
    CHECK(bindingsToReattach({standing(kOtherPad, kDualSense)}, {{kPad, kDualSense, false}}, kNone)
              .empty());
}

TEST_CASE("only the bindings whose pads are here are put back", "[moonlight][binding][reattach]") {
    const auto plan =
        bindingsToReattach({standing(kPad), standing(kOtherPad)}, {{kOtherPad, {}}}, kNone);
    REQUIRE(plan.size() == 1);
    CHECK(plan.front().slotId == kOtherPad);
}

TEST_CASE("an already-bound pad keeps its own record ahead of an unmatched same-identity record",
          "[moonlight][binding][reattach]") {
    MoonlightBindingFact waiting = standing("saved:0", kDualSense);
    waiting.hostId = "ml:ip:192.168.0.10";
    MoonlightBindingFact alreadyMet = standing(kPad, kDualSense);
    alreadyMet.hostId = "ml:ip:192.168.0.20";

    const auto plan = bindingsToReattach({waiting, alreadyMet},
                                         {{kPad, kDualSense}, {kOtherPad, kDualSense}}, {kPad});
    REQUIRE(plan.size() == 1);
    CHECK(plan.front().binding.slotId == "saved:0");
    CHECK(plan.front().binding.hostId == "ml:ip:192.168.0.10");
    CHECK(plan.front().slotId == kOtherPad);
}

TEST_CASE("an identity-bearing record wins over an earlier legacy slot-only record",
          "[moonlight][binding][reattach]") {
    MoonlightBindingFact legacy = standing(kPad);
    legacy.hostId = "ml:ip:192.168.0.10";
    MoonlightBindingFact named = standing("saved:1", kDualSense);
    named.hostId = "ml:ip:192.168.0.20";

    const auto plan = bindingsToReattach({legacy, named}, {{kPad, kDualSense}}, kNone);
    REQUIRE(plan.size() == 1);
    CHECK(plan.front().binding.slotId == "saved:1");
    CHECK(plan.front().binding.hostId == "ml:ip:192.168.0.20");
    CHECK(plan.front().slotId == kPad);
}
