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
    SwitchToDirect,
    Bind,
    OpenBinding,
    Unbind,
};

struct ControllerMenuItem {
    ControllerContextAction action = ControllerContextAction::Open;
    CardMenuGroup group = CardMenuGroup::Primary;
    bool destructive = false;

    bool operator==(const ControllerMenuItem&) const = default;
};

struct ControllerMenuState {
    bool connected = true;
    bool bound = false;
    bool bindable = true;
    bool registering = false;
    bool pathSupported = false;
    bool directDesired = false;
    bool claimInProgress = false;
};

// Derives the ordered D-49 / D-88 context menu for a hardware Controller card:
//   Group 1: Open
//   Group 2: Switch (to Direct, only when connected, USB Direct is supported,
//            not already Direct, and no claim is in flight),
//            plus Bind (connected & bindable & unbound) OR Open binding (bound)
//   Group 3: Unbind (only when bound, destructive)
// Unavailable actions are omitted rather than dimmed, and the total never
// exceeds kMaxCardContextMenuItems (5).
inline std::vector<ControllerMenuItem>
deriveControllerContextMenu(const ControllerMenuState& state) {
    std::vector<ControllerMenuItem> items;
    items.reserve(kMaxCardContextMenuItems);

    items.push_back(ControllerMenuItem{ControllerContextAction::Open, CardMenuGroup::Primary,
                                       /*destructive=*/false});

    if (!state.connected || state.registering) { return items; }

    const bool hasDestructive = state.bound;
    const std::size_t maxBeforeDestructive =
        hasDestructive ? kMaxCardContextMenuItems - 1U : kMaxCardContextMenuItems;

    const auto appendAction = [&](ControllerContextAction action) {
        if (items.size() < maxBeforeDestructive) {
            items.push_back(ControllerMenuItem{action, CardMenuGroup::Action, false});
        }
    };

    if (state.pathSupported && !state.directDesired && !state.claimInProgress) {
        appendAction(ControllerContextAction::SwitchToDirect);
    }

    if (state.bound) {
        appendAction(ControllerContextAction::OpenBinding);
    } else if (state.bindable) {
        appendAction(ControllerContextAction::Bind);
    }

    if (hasDestructive) {
        items.push_back(ControllerMenuItem{ControllerContextAction::Unbind,
                                           CardMenuGroup::Destructive, /*destructive=*/true});
    }

    return items;
}

enum class BindingContextAction : std::uint8_t {
    Open,
    Pair,
    Reconnect,
    SwitchToDirect,
    Allow,
    SeeWhy,
    SeeAll,
    BindElsewhere,
    TryAgain,
    EditBinding,
    Unbind,
};

enum class BindingMenuFix : std::uint8_t {
    None,
    Pair,
    Reconnect,
    SwitchToDirect,
    Allow,
    SeeWhy,
    SeeAll,
    BindElsewhere,
    TryAgain,
};

struct BindingMenuItem {
    BindingContextAction action = BindingContextAction::Open;
    CardMenuGroup group = CardMenuGroup::Primary;
    bool destructive = false;

    bool operator==(const BindingMenuItem&) const = default;
};

struct BindingMenuState {
    BindingMenuFix fix = BindingMenuFix::None;
};

// Derives the ordered D-49 / D-88 context menu for a Binding card on Home:
//   Group 1: Open
//   Group 2: [Fix or Primary recovery action, when present], Edit binding
//   Group 3: Unbind (destructive)
// Total never exceeds kMaxCardContextMenuItems (5).
inline std::vector<BindingMenuItem> deriveBindingContextMenu(const BindingMenuState& state) {
    std::vector<BindingMenuItem> items;
    items.reserve(kMaxCardContextMenuItems);

    items.push_back(
        BindingMenuItem{BindingContextAction::Open, CardMenuGroup::Primary, /*destructive=*/false});

    switch (state.fix) {
    case BindingMenuFix::None:
        break;
    case BindingMenuFix::Pair:
        items.push_back(BindingMenuItem{BindingContextAction::Pair, CardMenuGroup::Action, false});
        break;
    case BindingMenuFix::Reconnect:
        items.push_back(
            BindingMenuItem{BindingContextAction::Reconnect, CardMenuGroup::Action, false});
        break;
    case BindingMenuFix::SwitchToDirect:
        items.push_back(
            BindingMenuItem{BindingContextAction::SwitchToDirect, CardMenuGroup::Action, false});
        break;
    case BindingMenuFix::Allow:
        items.push_back(BindingMenuItem{BindingContextAction::Allow, CardMenuGroup::Action, false});
        break;
    case BindingMenuFix::SeeWhy:
        items.push_back(
            BindingMenuItem{BindingContextAction::SeeWhy, CardMenuGroup::Action, false});
        break;
    case BindingMenuFix::SeeAll:
        items.push_back(
            BindingMenuItem{BindingContextAction::SeeAll, CardMenuGroup::Action, false});
        break;
    case BindingMenuFix::BindElsewhere:
        items.push_back(
            BindingMenuItem{BindingContextAction::BindElsewhere, CardMenuGroup::Action, false});
        break;
    case BindingMenuFix::TryAgain:
        items.push_back(
            BindingMenuItem{BindingContextAction::TryAgain, CardMenuGroup::Action, false});
        break;
    }

    items.push_back(
        BindingMenuItem{BindingContextAction::EditBinding, CardMenuGroup::Action, false});
    items.push_back(BindingMenuItem{BindingContextAction::Unbind, CardMenuGroup::Destructive,
                                    /*destructive=*/true});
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

enum class PlayContextAction : std::uint8_t {
    Open,
    TryAgain,
    ReconnectNow,
    Pair,
    PairAgain,
    HowToUpdate,
    UpdateDish,
    ShowHere,
    SoundHere,
    SoundWithScreen,
    Stop,
};

enum class PlayMenuFix : std::uint8_t {
    None,
    TryAgain,
    ReconnectNow,
    Pair,
    PairAgain,
    HowToUpdate,
    UpdateDish,
};

struct PlayMenuItem {
    PlayContextAction action = PlayContextAction::Open;
    CardMenuGroup group = CardMenuGroup::Primary;
    bool destructive = false;

    bool operator==(const PlayMenuItem&) const = default;
};

struct PlayMenuState {
    bool pictureElsewhere = false;
    bool faltering = false;
    bool showSoundHere = false;
    bool soundHereEnabled = false;
    bool soundOff = false;
    bool hostSoundSupported = true;
    bool showStop = false;
    bool stopEnabled = false;
    PlayMenuFix fix = PlayMenuFix::None;
};

// Derives the ordered D-49 / D-91 / D-94 context menu for a Play card on Home:
//   Group 1: Open
//   Group 2: the connection fix (when unreachable), OR the enabled screen/sound
//            actions in order (Show here, Sound here, Sound with the screen, Stop).
// Disabled actions are omitted rather than dimmed, and the total never exceeds 5.
inline std::vector<PlayMenuItem> derivePlayContextMenu(const PlayMenuState& state) {
    std::vector<PlayMenuItem> items;
    items.reserve(kMaxCardContextMenuItems);

    items.push_back(
        PlayMenuItem{PlayContextAction::Open, CardMenuGroup::Primary, /*destructive=*/false});

    if (state.fix != PlayMenuFix::None) {
        switch (state.fix) {
        case PlayMenuFix::TryAgain:
            items.push_back(
                PlayMenuItem{PlayContextAction::TryAgain, CardMenuGroup::Action, false});
            break;
        case PlayMenuFix::ReconnectNow:
            items.push_back(
                PlayMenuItem{PlayContextAction::ReconnectNow, CardMenuGroup::Action, false});
            break;
        case PlayMenuFix::Pair:
            items.push_back(PlayMenuItem{PlayContextAction::Pair, CardMenuGroup::Action, false});
            break;
        case PlayMenuFix::PairAgain:
            items.push_back(
                PlayMenuItem{PlayContextAction::PairAgain, CardMenuGroup::Action, false});
            break;
        case PlayMenuFix::HowToUpdate:
            items.push_back(
                PlayMenuItem{PlayContextAction::HowToUpdate, CardMenuGroup::Action, false});
            break;
        case PlayMenuFix::UpdateDish:
            items.push_back(
                PlayMenuItem{PlayContextAction::UpdateDish, CardMenuGroup::Action, false});
            break;
        case PlayMenuFix::None:
            break;
        }
        return items;
    }

    if (state.faltering) { return items; }

    if (state.pictureElsewhere) {
        items.push_back(PlayMenuItem{PlayContextAction::ShowHere, CardMenuGroup::Action, false});
    }
    if (state.showSoundHere && state.soundHereEnabled) {
        items.push_back(PlayMenuItem{PlayContextAction::SoundHere, CardMenuGroup::Action, false});
    }
    if (state.soundOff && state.pictureElsewhere && state.hostSoundSupported) {
        items.push_back(
            PlayMenuItem{PlayContextAction::SoundWithScreen, CardMenuGroup::Action, false});
    }
    if (state.showStop && state.stopEnabled) {
        items.push_back(PlayMenuItem{PlayContextAction::Stop, CardMenuGroup::Action, false});
    }
    return items;
}

enum class LibraryAppContextAction : std::uint8_t {
    Play,
    GameSettings,
    CloseApp,
    ForceClose,
};

struct LibraryAppMenuItem {
    LibraryAppContextAction action = LibraryAppContextAction::Play;
    CardMenuGroup group = CardMenuGroup::Primary;
    bool destructive = false;

    bool operator==(const LibraryAppMenuItem&) const = default;
};

struct LibraryAppMenuState {
    bool running = false;
    bool closable = true;
    bool stillRunning = false;
    bool isDesktop = false;
};

// Derives the ordered D-49 / D-104 context menu for a game/app poster card in
// AppLibraryPage:
//   Group 1: Play
//   Group 2: Game settings
//   Group 3: Close app / Force close (when running and closable, destructive)
// Unavailable actions are omitted rather than dimmed, and total <= 5.
inline std::vector<LibraryAppMenuItem>
deriveLibraryAppContextMenu(const LibraryAppMenuState& state) {
    std::vector<LibraryAppMenuItem> items;
    items.reserve(kMaxCardContextMenuItems);

    items.push_back(
        LibraryAppMenuItem{LibraryAppContextAction::Play, CardMenuGroup::Primary, false});
    items.push_back(
        LibraryAppMenuItem{LibraryAppContextAction::GameSettings, CardMenuGroup::Action, false});

    if (state.running && !state.isDesktop) {
        if (state.stillRunning) {
            items.push_back(LibraryAppMenuItem{LibraryAppContextAction::ForceClose,
                                               CardMenuGroup::Destructive, true});
        } else if (state.closable) {
            items.push_back(LibraryAppMenuItem{LibraryAppContextAction::CloseApp,
                                               CardMenuGroup::Destructive, true});
        }
    }
    return items;
}

} // namespace dish::reducer
