// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/reducer/GamepadOwnershipReducer.h"

#include <catch2/catch_test_macros.hpp>

using dish::reducer::GamepadOwnershipDecision;
using dish::reducer::GamepadOwnershipInputs;
using dish::reducer::GamepadOwnershipMode;
using dish::reducer::resolveGamepadOwnership;

TEST_CASE("GamepadOwnershipReducer satisfies all mutual-exclusion and D-113 invariants across "
          "all 128 boolean combinations",
          "[reducer][input][ownership]") {
    for (int mask = 0; mask < 128; ++mask) {
        GamepadOwnershipInputs in{};
        in.handheldMode = (mask & 1) != 0;
        in.mainWindowFocused = (mask & 2) != 0;
        in.playSurfaceOpen = (mask & 4) != 0;
        in.playChromeInteractive = (mask & 8) != 0;
        in.playDesktopInputMode = (mask & 16) != 0;
        in.hasLiveSatelliteBinding = (mask & 32) != 0;
        in.onInputDiagnosticsOrRemap = (mask & 64) != 0;

        const GamepadOwnershipDecision d = resolveGamepadOwnership(in);

        // Law 1: UI navigation NEVER runs while remote gamepad forwarding is unpaused.
        CHECK_FALSE((d.enableGamepadUiNav && !d.pauseRemoteGamepad));
        // Law 2: Desktop Virtual Mouse NEVER runs while remote gamepad forwarding is unpaused.
        CHECK_FALSE((d.enableVirtualMouse && !d.pauseRemoteGamepad));
        // Law 3 (D-113 Tier-1 Desktop purity): Desktop mode NEVER synthesizes gamepad UI nav.
        CHECK_FALSE((!in.handheldMode && d.enableGamepadUiNav));
        // Law 4: Unfocused shell window NEVER steals controller input for UI nav.
        CHECK_FALSE((!in.mainWindowFocused && !in.playSurfaceOpen && d.enableGamepadUiNav));
        // Law 5: Desktop Mode in Play (outside diagnostics) ALWAYS pauses remote gamepads.
        if (in.playSurfaceOpen && in.playDesktopInputMode && !in.playChromeInteractive &&
            !in.onInputDiagnosticsOrRemap) {
            CHECK(d.pauseRemoteGamepad);
            CHECK(d.enableVirtualMouse);
            CHECK(d.mode == GamepadOwnershipMode::RemotePausedForDesktopMouse);
        }
    }
}

TEST_CASE("GamepadOwnershipReducer specific scenarios match D-113 Windows Desktop & Handheld",
          "[reducer][input][ownership]") {
    // Desktop Play overlay: pauses remote gamepads, keeps UI nav OFF (mouse/keyboard owns it).
    GamepadOwnershipInputs desktopOverlay{};
    desktopOverlay.handheldMode = false;
    desktopOverlay.playSurfaceOpen = true;
    desktopOverlay.playChromeInteractive = true;
    const auto d1 = resolveGamepadOwnership(desktopOverlay);
    CHECK(d1.mode == GamepadOwnershipMode::RemotePausedForOverlay);
    CHECK(d1.pauseRemoteGamepad);
    CHECK_FALSE(d1.enableGamepadUiNav);
    CHECK_FALSE(d1.enableVirtualMouse);

    // Handheld Play overlay: pauses remote gamepads AND enables Gamepad UI nav.
    GamepadOwnershipInputs handheldOverlay = desktopOverlay;
    handheldOverlay.handheldMode = true;
    const auto d2 = resolveGamepadOwnership(handheldOverlay);
    CHECK(d2.mode == GamepadOwnershipMode::RemotePausedForOverlay);
    CHECK(d2.pauseRemoteGamepad);
    CHECK(d2.enableGamepadUiNav);

    // Handheld AppShell with active Satellite binding does NOT steal pad for shell UI.
    GamepadOwnershipInputs handheldLiveBind{};
    handheldLiveBind.handheldMode = true;
    handheldLiveBind.mainWindowFocused = true;
    handheldLiveBind.hasLiveSatelliteBinding = true;
    const auto d3 = resolveGamepadOwnership(handheldLiveBind);
    CHECK_FALSE(d3.enableGamepadUiNav);
    CHECK_FALSE(d3.pauseRemoteGamepad);
}
