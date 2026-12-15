// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure D-49 card context-menu derivation for desktop Controller and PC cards.
// Enforces the 3-group layout (Group 1 Open/primary, Group 2 state-available
// actions hidden-never-dimmed, Group 3 destructive Unbind/Forget) and the hard
// <= 5-item ceiling. Zero Qt and zero Win32 so the reducer stays testable on
// any C++20 host.

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace dish::reducer {

inline constexpr std::size_t kMaxCardContextMenuItems = 5;

enum class CardMenuGroup : std::uint8_t {
    Primary = 0,
    Action = 1,
    Destructive = 2,
};

enum class ControllerContextAction : std::uint8_t {
    Open,
    Bind,
    Configure,
    MuteMic,
    UnmuteMic,
    SwitchToDirect,
    SwitchToStandard,
    Unbind,
};

struct ControllerMenuItem {
    ControllerContextAction action = ControllerContextAction::Open;
    CardMenuGroup group = CardMenuGroup::Primary;
    bool destructive = false;

    bool operator==(const ControllerMenuItem&) const = default;
};

struct ControllerMenuState {
    bool bound = false;
    bool bindable = true;
    bool registering = false;
    bool micArmed = false;
    bool micMuted = false;
    bool pathSupported = false;
    bool directDesired = false;
    bool claimInProgress = false;
};

// Derives the ordered D-49 context menu for a controller card:
//   Group 1: Open
//   Group 2: Bind / Configure, Mute/Unmute mic (only when armed),
//            Switch to Direct/Standard (only when supported and idle)
//   Group 3: Unbind (only when bound, destructive)
// Unavailable actions are omitted rather than dimmed, and the total never
// exceeds kMaxCardContextMenuItems (5).
inline std::vector<ControllerMenuItem>
deriveControllerContextMenu(const ControllerMenuState& state) {
    std::vector<ControllerMenuItem> items;
    items.reserve(kMaxCardContextMenuItems);

    items.push_back(ControllerMenuItem{ControllerContextAction::Open, CardMenuGroup::Primary,
                                       /*destructive=*/false});

    if (state.registering) { return items; }

    const bool hasDestructive = state.bound;
    const std::size_t maxBeforeDestructive =
        hasDestructive ? kMaxCardContextMenuItems - 1U : kMaxCardContextMenuItems;

    const auto appendAction = [&](ControllerContextAction action) {
        if (items.size() < maxBeforeDestructive) {
            items.push_back(ControllerMenuItem{action, CardMenuGroup::Action, false});
        }
    };

    if (state.bindable && !state.bound) {
        appendAction(ControllerContextAction::Bind);
    } else if (state.bound) {
        appendAction(ControllerContextAction::Configure);
    }

    if (state.micArmed) {
        appendAction(state.micMuted ? ControllerContextAction::UnmuteMic
                                    : ControllerContextAction::MuteMic);
    }

    if (state.pathSupported && !state.claimInProgress) {
        appendAction(state.directDesired ? ControllerContextAction::SwitchToStandard
                                         : ControllerContextAction::SwitchToDirect);
    }

    if (hasDestructive) {
        items.push_back(ControllerMenuItem{ControllerContextAction::Unbind,
                                           CardMenuGroup::Destructive, /*destructive=*/true});
    }

    return items;
}

enum class PcContextAction : std::uint8_t {
    Open,
    Connect,
    Disconnect,
    Cancel,
    Retry,
    Pair,
    PairAgain,
    Forget,
};

struct PcMenuItem {
    PcContextAction action = PcContextAction::Open;
    CardMenuGroup group = CardMenuGroup::Primary;
    bool destructive = false;

    bool operator==(const PcMenuItem&) const = default;
};

struct PcMenuState {
    bool paired = true;
    bool liveLink = false;
    bool connecting = false;
    bool pairing = false;
    bool needsPairing = false;
    bool serverBusy = false;
    bool isMoonlight = false;
    bool canOpenDetail = true;
};

// Derives the ordered D-49 context menu for a Satellite or Moonlight PC card:
//   Group 1: Open (or Pair for a discovered unpaired Satellite with no detail page)
//   Group 2: state-available link action (Disconnect / Cancel / Pair again /
//            Retry / Connect / Pair), plus Pair again for paired Satellites
//   Group 3: Forget (paired hosts only, destructive)
inline std::vector<PcMenuItem> derivePcContextMenu(const PcMenuState& state) {
    std::vector<PcMenuItem> items;
    items.reserve(kMaxCardContextMenuItems);

    if (state.canOpenDetail) {
        items.push_back(PcMenuItem{PcContextAction::Open, CardMenuGroup::Primary, false});
    } else {
        items.push_back(PcMenuItem{state.pairing ? PcContextAction::Cancel : PcContextAction::Pair,
                                   CardMenuGroup::Primary, false});
        return items;
    }

    const bool hasDestructive = state.paired;
    const std::size_t maxBeforeDestructive =
        hasDestructive ? kMaxCardContextMenuItems - 1U : kMaxCardContextMenuItems;

    const auto appendAction = [&](PcContextAction action) {
        if (items.size() < maxBeforeDestructive) {
            items.push_back(PcMenuItem{action, CardMenuGroup::Action, false});
        }
    };

    if (!state.paired) {
        appendAction(state.pairing ? PcContextAction::Cancel : PcContextAction::Pair);
        return items;
    }

    if (state.liveLink) {
        appendAction(PcContextAction::Disconnect);
    } else if (state.connecting || state.pairing) {
        appendAction(PcContextAction::Cancel);
    } else if (state.needsPairing) {
        appendAction(PcContextAction::PairAgain);
    } else if (state.serverBusy) {
        appendAction(PcContextAction::Retry);
    } else {
        appendAction(PcContextAction::Connect);
    }

    if (!state.isMoonlight && !state.needsPairing && !state.connecting && !state.pairing) {
        appendAction(PcContextAction::PairAgain);
    }

    if (hasDestructive) {
        items.push_back(PcMenuItem{PcContextAction::Forget, CardMenuGroup::Destructive, true});
    }

    return items;
}

} // namespace dish::reducer
