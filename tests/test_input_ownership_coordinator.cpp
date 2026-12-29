// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Input/GamepadInputProcessor.h"
#include "Input/GamepadNavBridge.h"
#include "InstalledCatalog.h"
#include "composer/InputOwnershipCoordinator.h"

#include <catch2/catch_test_macros.hpp>

using dish::composer::InputOwnershipCoordinator;
using dish::input::GamepadInputProcessor;
using dish::input::GamepadNavBridge;
using dish::reducer::GamepadOwnershipInputs;
using dish::reducer::GamepadOwnershipMode;

TEST_CASE("InputOwnershipCoordinator arbitrates UI nav vs GameStream vs VirtualMouse cleanly",
          "[composer][input]") {
    dish::test::ensureApp();
    GamepadInputProcessor processor;
    GamepadNavBridge navBridge;
    InputOwnershipCoordinator coord(&processor, &navBridge);

    // 1. Handheld mode on focused main shell -> UI navigation owns the gamepad.
    GamepadOwnershipInputs in{};
    in.handheldMode = true;
    in.mainWindowFocused = true;
    in.playSurfaceOpen = false;
    coord.updateContext(in, {QStringLiteral("slot-1")}, false);
    CHECK(coord.currentDecision().mode == GamepadOwnershipMode::HandheldShellUi);
    CHECK(coord.currentDecision().enableGamepadUiNav);
    CHECK(coord.currentDecision().pauseRemoteGamepad);

    // 2. Play surface open in Game mode -> GameStream owns the gamepad (no UI nav leak).
    in.playSurfaceOpen = true;
    in.playDesktopInputMode = false;
    in.playChromeInteractive = false;
    coord.updateContext(in, {QStringLiteral("slot-1")}, false);
    CHECK(coord.currentDecision().mode == GamepadOwnershipMode::RemoteActive);
    CHECK_FALSE(coord.currentDecision().pauseRemoteGamepad);
    CHECK_FALSE(coord.currentDecision().enableGamepadUiNav);

    // 3. Play surface open in Desktop mode -> VirtualMouse owns the gamepad.
    in.playDesktopInputMode = true;
    coord.updateContext(in, {QStringLiteral("slot-1")}, false);
    CHECK(coord.currentDecision().mode == GamepadOwnershipMode::RemotePausedForDesktopMouse);
    CHECK(coord.currentDecision().enableVirtualMouse);
    CHECK(coord.currentDecision().pauseRemoteGamepad);

    // 4. Opening interactive Play chrome overlay hands ownership back to UI navigation.
    in.playChromeInteractive = true;
    coord.updateContext(in, {QStringLiteral("slot-1")}, false);
    CHECK(coord.currentDecision().mode == GamepadOwnershipMode::RemotePausedForOverlay);
    CHECK(coord.currentDecision().enableGamepadUiNav);
    CHECK(coord.currentDecision().pauseRemoteGamepad);

    // 5. Reset virtual mouse is safe in any state.
    coord.resetVirtualMouse();
}
