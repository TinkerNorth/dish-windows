// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt-free PlayOverlayStack FSM (D-111, arch/04 §3.2):
// Enforces strict Z-order Back precedence (ConfirmDialog > SubMenu > SubDrawer >
// CommandOverlay), deterministic opener focus return, atomic chord dismiss,
// Layer-0 input purity (Escape vs Gamepad B / Mouse Back), pointer-lock click
// safety, and non-interactive HUD isolation.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace dish::reducer {

enum class PlayLayerKind : std::uint8_t {
    None = 0U,
    CommandOverlay = 1U,
    SubDrawer = 2U,
    SubMenu = 3U,
    ConfirmDialog = 4U,
};

enum class PlaySubDrawerKind : std::uint8_t {
    None = 0U,
    VideoStream = 1U,
    AudioStream = 2U,
    Roster = 3U,
    Destination = 4U,
    VirtualKeyboard = 5U,
};

enum class PlayConfirmKind : std::uint8_t {
    None = 0U,
    CloseApp = 1U,
    ForceClose = 2U,
};

enum class OverlayControlToken : std::uint8_t {
    None = 0U,
    VideoBtn = 1U,
    SoundBtn = 2U,
    RosterBtn = 3U,
    KeyboardBtn = 4U,
    DestinationBtn = 5U,
    CloseAppBtn = 6U,
    LeaveBtn = 7U,
};

enum class PlayBackSource : std::uint8_t {
    Escape = 0U,
    GamepadB = 1U,
    MouseBack = 2U,
    ScrimClick = 3U,
    DrawerDone = 4U,
};

enum class PlayBackEffect : std::uint8_t {
    NoOp = 0U,
    Handled = 1U,
    ExitFullScreen = 2U,
    SummonedOverlay = 3U,
};

inline constexpr std::string_view overlayControlTokenName(OverlayControlToken token) noexcept {
    switch (token) {
    case OverlayControlToken::VideoBtn:
        return "video";
    case OverlayControlToken::SoundBtn:
        return "sound";
    case OverlayControlToken::RosterBtn:
        return "roster";
    case OverlayControlToken::KeyboardBtn:
        return "keyboard";
    case OverlayControlToken::DestinationBtn:
        return "destination";
    case OverlayControlToken::CloseAppBtn:
        return "closeApp";
    case OverlayControlToken::LeaveBtn:
        return "leave";
    case OverlayControlToken::None:
        break;
    }
    return "";
}

inline constexpr OverlayControlToken parseOverlayControlToken(std::string_view name) noexcept {
    if (name == "video") { return OverlayControlToken::VideoBtn; }
    if (name == "sound") { return OverlayControlToken::SoundBtn; }
    if (name == "roster") { return OverlayControlToken::RosterBtn; }
    if (name == "keyboard") { return OverlayControlToken::KeyboardBtn; }
    if (name == "destination") { return OverlayControlToken::DestinationBtn; }
    if (name == "closeApp") { return OverlayControlToken::CloseAppBtn; }
    if (name == "leave") { return OverlayControlToken::LeaveBtn; }
    return OverlayControlToken::None;
}

inline constexpr OverlayControlToken defaultOpenerForDrawer(PlaySubDrawerKind drawer) noexcept {
    switch (drawer) {
    case PlaySubDrawerKind::VideoStream:
        return OverlayControlToken::VideoBtn;
    case PlaySubDrawerKind::AudioStream:
        return OverlayControlToken::SoundBtn;
    case PlaySubDrawerKind::Roster:
        return OverlayControlToken::RosterBtn;
    case PlaySubDrawerKind::Destination:
        return OverlayControlToken::DestinationBtn;
    case PlaySubDrawerKind::VirtualKeyboard:
        return OverlayControlToken::KeyboardBtn;
    case PlaySubDrawerKind::None:
        break;
    }
    return OverlayControlToken::None;
}

struct PlayOverlayEntry {
    PlayLayerKind kind = PlayLayerKind::None;
    PlaySubDrawerKind drawer = PlaySubDrawerKind::None;
    PlayConfirmKind confirm = PlayConfirmKind::None;
    OverlayControlToken returnFocusControl = OverlayControlToken::None;

    constexpr bool operator==(const PlayOverlayEntry&) const = default;
};

struct PlayOverlayStackState {
    static constexpr std::size_t kMaxDepth = 5U;

    std::array<PlayOverlayEntry, kMaxDepth> entries{};
    std::uint8_t depth = 0U;
    OverlayControlToken pendingOverlayFocus = OverlayControlToken::None;
    bool focusRootVideo = false;

    constexpr bool operator==(const PlayOverlayStackState&) const = default;

    constexpr bool isChromeInteractive() const noexcept { return depth > 0U; }

    constexpr PlayOverlayEntry top() const noexcept {
        return depth > 0U ? entries[depth - 1U] : PlayOverlayEntry{};
    }

    constexpr bool hasLayer(PlayLayerKind kind) const noexcept {
        for (std::uint8_t i = 0U; i < depth; ++i) {
            if (entries[i].kind == kind) { return true; }
        }
        return false;
    }

    // CommandOverlay stays visually open when it is the top layer OR when a
    // SubMenu (SpecialKeysMenu) or ConfirmDialog opened directly from it is on top.
    constexpr bool commandOverlayOpen() const noexcept {
        if (!hasLayer(PlayLayerKind::CommandOverlay)) { return false; }
        return !hasLayer(PlayLayerKind::SubDrawer);
    }

    // CommandOverlay accepts keyboard/pointer interaction ONLY when no
    // SubDrawer, SubMenu, or ConfirmDialog sits above it.
    constexpr bool commandOverlayInteractive() const noexcept {
        return depth > 0U && entries[depth - 1U].kind == PlayLayerKind::CommandOverlay;
    }

    constexpr PlaySubDrawerKind activeSubDrawer() const noexcept {
        for (std::uint8_t i = depth; i > 0U; --i) {
            if (entries[i - 1U].kind == PlayLayerKind::SubDrawer) { return entries[i - 1U].drawer; }
        }
        return PlaySubDrawerKind::None;
    }

    constexpr PlayConfirmKind activeConfirm() const noexcept {
        if (depth > 0U && entries[depth - 1U].kind == PlayLayerKind::ConfirmDialog) {
            return entries[depth - 1U].confirm;
        }
        return PlayConfirmKind::None;
    }

    constexpr bool specialKeysMenuOpen() const noexcept { return hasLayer(PlayLayerKind::SubMenu); }

    constexpr bool autoHideOverlayPaused() const noexcept { return depth > 1U; }
};

struct PlayBackResult {
    PlayOverlayStackState next{};
    PlayBackEffect effect = PlayBackEffect::NoOp;

    constexpr bool operator==(const PlayBackResult&) const = default;
};

namespace detail {

inline constexpr PlayOverlayStackState pushEntry(PlayOverlayStackState state,
                                                 const PlayOverlayEntry& entry) noexcept {
    if (state.depth >= PlayOverlayStackState::kMaxDepth) { return state; }
    state.entries[state.depth] = entry;
    state.depth = static_cast<std::uint8_t>(state.depth + 1U);
    state.focusRootVideo = false;
    return state;
}

inline constexpr PlayOverlayStackState popTop(PlayOverlayStackState state) noexcept {
    if (state.depth == 0U) { return state; }
    const PlayOverlayEntry popped = state.entries[state.depth - 1U];
    state.entries[state.depth - 1U] = PlayOverlayEntry{};
    state.depth = static_cast<std::uint8_t>(state.depth - 1U);
    if (state.depth == 0U) {
        state.pendingOverlayFocus = OverlayControlToken::None;
        state.focusRootVideo = true;
    } else if (state.entries[state.depth - 1U].kind == PlayLayerKind::CommandOverlay) {
        state.pendingOverlayFocus = popped.returnFocusControl;
        state.focusRootVideo = false;
    } else {
        state.pendingOverlayFocus = OverlayControlToken::None;
        state.focusRootVideo = false;
    }
    return state;
}

} // namespace detail

inline constexpr PlayOverlayStackState clearPlayOverlayStack() noexcept {
    PlayOverlayStackState next{};
    next.focusRootVideo = true;
    return next;
}

inline constexpr PlayOverlayStackState
summonPlayOverlay(PlayOverlayStackState state,
                  OverlayControlToken focusControl = OverlayControlToken::None) noexcept {
    PlayOverlayStackState next{};
    next = detail::pushEntry(next, PlayOverlayEntry{PlayLayerKind::CommandOverlay});
    next.pendingOverlayFocus = focusControl;
    next.focusRootVideo = false;
    static_cast<void>(state);
    return next;
}

inline constexpr PlayOverlayStackState
openPlaySubDrawer(PlayOverlayStackState state, PlaySubDrawerKind drawer,
                  OverlayControlToken openerControl = OverlayControlToken::None,
                  bool returnToOverlay = true) noexcept {
    if (drawer == PlaySubDrawerKind::None) { return state; }
    const OverlayControlToken resolvedOpener =
        openerControl != OverlayControlToken::None ? openerControl : defaultOpenerForDrawer(drawer);
    PlayOverlayStackState next{};
    if (returnToOverlay) {
        next = detail::pushEntry(next, PlayOverlayEntry{PlayLayerKind::CommandOverlay});
    }
    next = detail::pushEntry(
        next, PlayOverlayEntry{PlayLayerKind::SubDrawer, drawer, PlayConfirmKind::None,
                               returnToOverlay ? resolvedOpener : OverlayControlToken::None});
    next.pendingOverlayFocus = OverlayControlToken::None;
    next.focusRootVideo = false;
    return next;
}

inline constexpr PlayOverlayStackState openSpecialKeysMenu(PlayOverlayStackState state) noexcept {
    if (state.activeConfirm() != PlayConfirmKind::None) { return state; }
    if (state.activeSubDrawer() != PlaySubDrawerKind::None) { return state; }
    if (!state.hasLayer(PlayLayerKind::CommandOverlay)) { state = summonPlayOverlay(state); }
    if (state.specialKeysMenuOpen()) { return state; }
    return detail::pushEntry(state, PlayOverlayEntry{PlayLayerKind::SubMenu,
                                                     PlaySubDrawerKind::None, PlayConfirmKind::None,
                                                     OverlayControlToken::KeyboardBtn});
}

inline constexpr PlayOverlayStackState
openPlayConfirm(PlayOverlayStackState state, PlayConfirmKind confirm,
                OverlayControlToken openerControl = OverlayControlToken::CloseAppBtn) noexcept {
    if (confirm == PlayConfirmKind::None) { return state; }
    if (state.activeConfirm() == confirm) { return state; }
    if (state.activeConfirm() != PlayConfirmKind::None) { state = detail::popTop(state); }
    return detail::pushEntry(state,
                             PlayOverlayEntry{PlayLayerKind::ConfirmDialog, PlaySubDrawerKind::None,
                                              confirm, openerControl});
}

inline constexpr PlayOverlayStackState
closeActivePlaySubDrawer(PlayOverlayStackState state, bool skipReturnToOverlay = false) noexcept {
    if (state.activeConfirm() != PlayConfirmKind::None) { return state; }
    if (state.top().kind != PlayLayerKind::SubDrawer) { return state; }
    if (skipReturnToOverlay) { return clearPlayOverlayStack(); }
    return detail::popTop(state);
}

inline constexpr PlayBackResult handlePlayBack(PlayOverlayStackState state, PlayBackSource source,
                                               bool isFullScreen) noexcept {
    if (state.depth > 0U) { return PlayBackResult{detail::popTop(state), PlayBackEffect::Handled}; }
    if (source == PlayBackSource::Escape) {
        if (isFullScreen) { return PlayBackResult{state, PlayBackEffect::ExitFullScreen}; }
        return PlayBackResult{summonPlayOverlay(state), PlayBackEffect::SummonedOverlay};
    }
    // Layer-0 purity (D-111): Gamepad B and Mouse Back at Layer 0 are strictly no-op.
    return PlayBackResult{state, PlayBackEffect::NoOp};
}

// Atomic chord dismiss (`Ctrl+Shift+O`, `LB+RB+Select+Start`, `Select+Start 600ms`, `L5`):
// if ANY chrome (confirm, submenu, subdrawer, or overlay) is open, closes ALL chrome;
// if nothing is open, summons CommandOverlay.
inline constexpr PlayOverlayStackState handlePlayToggleChord(PlayOverlayStackState state) noexcept {
    if (state.depth > 0U) { return clearPlayOverlayStack(); }
    return summonPlayOverlay(state);
}

// Pointer-lock click safety (DESK-EDGE-21): clicking the video surface while
// pointerLocked is active NEVER summons or dismisses chrome.
// When unlocked: if a sub-drawer or submenu is open, dismisses ONLY that top layer
// (revealing CommandOverlay underneath); if only CommandOverlay is open, dismisses it;
// if Layer 0, summons CommandOverlay.
inline constexpr PlayBackResult handlePlayPictureClick(PlayOverlayStackState state,
                                                       bool pointerLocked) noexcept {
    if (pointerLocked) { return PlayBackResult{state, PlayBackEffect::NoOp}; }
    if (state.depth > 0U) {
        if (state.top().kind == PlayLayerKind::ConfirmDialog) {
            return PlayBackResult{state, PlayBackEffect::NoOp};
        }
        return PlayBackResult{detail::popTop(state), PlayBackEffect::Handled};
    }
    return PlayBackResult{summonPlayOverlay(state), PlayBackEffect::SummonedOverlay};
}

} // namespace dish::reducer
