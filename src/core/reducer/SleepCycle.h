// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// What the PC's power means for the sessions, as a two-state machine. Windows can report a suspend
// more than once when it escalates to hibernate, sends two resume events for one wake
// (PBT_APMRESUMEAUTOMATIC, then PBT_APMRESUMESUSPEND when a user woke the machine), and a resume
// can arrive for a suspend Dish never saw, so every repeat and every unpaired fact has to be inert.
//
// Only a suspend begins a sleep. A dark screen does not: forwarding a controller needs the machine,
// not the screen. A lit screen ends one, because Windows promises no time by which the resume event
// follows a wake from Modern Standby.

#pragma once

#include <cstdint>

namespace dish::reducer {

// What Windows says about the PC's power, one value per fact.
enum class PowerFact : std::uint8_t { Suspending, Resumed, DisplayOff, DisplayOn };

enum class SleepPhase : std::uint8_t { Awake, Suspending };
enum class SleepEffect : std::uint8_t { None, TearDown, Reconnect };

struct SleepReduction {
    SleepPhase next = SleepPhase::Awake;
    SleepEffect effect = SleepEffect::None;

    bool operator==(const SleepReduction& o) const { return next == o.next && effect == o.effect; }
    bool operator!=(const SleepReduction& o) const { return !(*this == o); }
};

inline SleepReduction reduceSleepCycle(SleepPhase current, PowerFact fact) {
    const bool awake = current == SleepPhase::Awake;
    switch (fact) {
    case PowerFact::Suspending:
        return {SleepPhase::Suspending, awake ? SleepEffect::TearDown : SleepEffect::None};
    case PowerFact::Resumed:
    case PowerFact::DisplayOn:
        return {SleepPhase::Awake, awake ? SleepEffect::None : SleepEffect::Reconnect};
    case PowerFact::DisplayOff:
        break;
    }
    return {current, SleepEffect::None};
}

} // namespace dish::reducer
