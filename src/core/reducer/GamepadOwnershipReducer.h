// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt-free GamepadOwnershipReducer (D-113, arch/04 §3.4):
// Single source of truth governing whether gamepads forward to a remote host,
// drive Handheld UI navigation, or drive Desktop Virtual Mouse.
//
// Mathematical invariants proved over all 2^7 = 128 input states:
// 1. !(enableGamepadUiNav && !pauseRemoteGamepad)
// 2. !(enableVirtualMouse && !pauseRemoteGamepad)
// 3. !(!handheldMode && enableGamepadUiNav)          [D-113 Tier-1 Desktop purity]
// 4. !(!mainWindowFocused && !playSurfaceOpen && enableGamepadUiNav)
// 5. !(playSurfaceOpen && playDesktopInputMode && !playChromeInteractive
//      && !onInputDiagnosticsOrRemap && !pauseRemoteGamepad)

#pragma once

#include <cstdint>

namespace dish::reducer {

enum class GamepadOwnershipMode : std::uint8_t {
    RemoteActive = 0U,
    RemotePausedForOverlay = 1U,
    RemotePausedForDesktopMouse = 2U,
    HandheldShellUi = 3U,
    DesktopShellIdle = 4U,
    DiagnosticsPassThrough = 5U,
};

struct GamepadOwnershipInputs {
    bool handheldMode = false;
    bool mainWindowFocused = false;
    bool playSurfaceOpen = false;
    bool playChromeInteractive =
        false; // Strictly from PlayOverlayStackState::isChromeInteractive()
    bool playDesktopInputMode = false;
    bool hasLiveSatelliteBinding = false;
    bool onInputDiagnosticsOrRemap = false;

    constexpr bool operator==(const GamepadOwnershipInputs&) const = default;
};

struct GamepadOwnershipDecision {
    GamepadOwnershipMode mode = GamepadOwnershipMode::DesktopShellIdle;
    bool pauseRemoteGamepad = false;
    bool enableGamepadUiNav = false;
    bool enableVirtualMouse = false;
    bool enablePlayChords = false;

    constexpr bool operator==(const GamepadOwnershipDecision&) const = default;
};

inline constexpr GamepadOwnershipDecision
resolveGamepadOwnership(const GamepadOwnershipInputs& in) noexcept {
    GamepadOwnershipDecision out{};
    out.enablePlayChords = in.playSurfaceOpen && !in.onInputDiagnosticsOrRemap;

    if (in.onInputDiagnosticsOrRemap) {
        out.mode = GamepadOwnershipMode::DiagnosticsPassThrough;
        out.pauseRemoteGamepad = false;
        out.enableGamepadUiNav = false;
        out.enableVirtualMouse = false;
        return out;
    }

    if (in.playSurfaceOpen) {
        if (in.playChromeInteractive) {
            out.mode = GamepadOwnershipMode::RemotePausedForOverlay;
            out.pauseRemoteGamepad = true;
            out.enableGamepadUiNav = in.handheldMode;
            out.enableVirtualMouse = false;
            return out;
        }
        if (in.playDesktopInputMode) {
            out.mode = GamepadOwnershipMode::RemotePausedForDesktopMouse;
            out.pauseRemoteGamepad = true;
            out.enableGamepadUiNav = false;
            out.enableVirtualMouse = true;
            return out;
        }
        out.mode = GamepadOwnershipMode::RemoteActive;
        out.pauseRemoteGamepad = false;
        out.enableGamepadUiNav = false;
        out.enableVirtualMouse = false;
        return out;
    }

    if (in.handheldMode && in.mainWindowFocused && !in.hasLiveSatelliteBinding) {
        out.mode = GamepadOwnershipMode::HandheldShellUi;
        out.pauseRemoteGamepad = true;
        out.enableGamepadUiNav = true;
        out.enableVirtualMouse = false;
        return out;
    }

    out.mode = GamepadOwnershipMode::DesktopShellIdle;
    out.pauseRemoteGamepad = false;
    out.enableGamepadUiNav = false;
    out.enableVirtualMouse = false;
    return out;
}

} // namespace dish::reducer
