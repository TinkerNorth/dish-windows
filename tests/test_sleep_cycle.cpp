// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// What each power fact means in each phase. Windows repeats the suspend when it
// escalates to hibernate, sends two resume events for one wake, and a resume can
// arrive for a suspend Dish never saw, so most of the table is about what must
// NOT act. A dark screen is in it for the same reason.

#include "core/reducer/SleepCycle.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

using dish::reducer::PowerFact;
using dish::reducer::reduceSleepCycle;
using dish::reducer::SleepEffect;
using dish::reducer::SleepPhase;
using dish::reducer::SleepReduction;

namespace {

struct Row {
    const char* what;
    SleepPhase phase;
    PowerFact fact;
    SleepPhase next;
    SleepEffect effect;
};

constexpr auto kAwake = SleepPhase::Awake;
constexpr auto kSuspending = SleepPhase::Suspending;

} // namespace

TEST_CASE("reduceSleepCycle: every power fact in every phase", "[sleep]") {
    const auto row = GENERATE(
        Row{"a suspend closes the sessions", kAwake, PowerFact::Suspending, kSuspending,
            SleepEffect::TearDown},
        Row{"a repeated suspend holds without tearing down twice", kSuspending,
            PowerFact::Suspending, kSuspending, SleepEffect::Hold},
        Row{"a resume reconnects", kSuspending, PowerFact::Resumed, kAwake, SleepEffect::Reconnect},
        Row{"a resume without a suspend does nothing", kAwake, PowerFact::Resumed, kAwake,
            SleepEffect::None},
        Row{"a dark screen is not a sleep", kAwake, PowerFact::DisplayOff, kAwake,
            SleepEffect::None},
        Row{"a screen that goes dark on the way down changes nothing", kSuspending,
            PowerFact::DisplayOff, kSuspending, SleepEffect::None},
        Row{"a lit screen while awake does nothing", kAwake, PowerFact::DisplayOn, kAwake,
            SleepEffect::None},
        Row{"a lit screen ends a sleep whose resume event is late", kSuspending,
            PowerFact::DisplayOn, kAwake, SleepEffect::Reconnect});
    INFO(row.what);
    CHECK(reduceSleepCycle(row.phase, row.fact) == SleepReduction{row.next, row.effect});
}

TEST_CASE("reduceSleepCycle: the screen's facts and both resume events make one sleep and one wake",
          "[sleep]") {
    // The order of the display's message and the power events is not documented.
    int teardowns = 0;
    int reconnects = 0;
    SleepPhase phase = SleepPhase::Awake;
    for (const PowerFact fact :
         {PowerFact::DisplayOff, PowerFact::Suspending, PowerFact::Suspending,
          PowerFact::DisplayOff, PowerFact::DisplayOn, PowerFact::Resumed, PowerFact::Resumed}) {
        const auto reduction = reduceSleepCycle(phase, fact);
        phase = reduction.next;
        teardowns += reduction.effect == SleepEffect::TearDown ? 1 : 0;
        reconnects += reduction.effect == SleepEffect::Reconnect ? 1 : 0;
    }
    CHECK(phase == SleepPhase::Awake);
    CHECK(teardowns == 1);
    CHECK(reconnects == 1);
}

TEST_CASE("SleepReduction: compares field-wise", "[sleep]") {
    const SleepReduction a{SleepPhase::Suspending, SleepEffect::TearDown};
    REQUIRE(a == SleepReduction{SleepPhase::Suspending, SleepEffect::TearDown});
    REQUIRE(a != SleepReduction{SleepPhase::Awake, SleepEffect::TearDown});
    REQUIRE(a != SleepReduction{SleepPhase::Suspending, SleepEffect::None});
}
