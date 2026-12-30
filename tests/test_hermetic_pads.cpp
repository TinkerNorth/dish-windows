// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// HermeticPads.cpp from the inside: no controller of this PC gets into a test.

#include "Input/GamepadInputProcessor.h"
#include "Input/SDLGamepadBridge.h"
#include "InstalledCatalog.h"

#include <catch2/catch_test_macros.hpp>

#include <SDL.h>

TEST_CASE("SDL finds no controller of this PC", "[hermetic]") {
    dish::test::ensureApp();
    dish::input::GamepadInputProcessor processor;
    dish::input::SDLGamepadBridge bridge(&processor);
    bridge.start();
    bridge.stop(); // by now its thread has set the hints Dish wants
    for (const char* driver :
         {SDL_HINT_JOYSTICK_HIDAPI, SDL_HINT_JOYSTICK_RAWINPUT, SDL_HINT_JOYSTICK_WGI,
          SDL_HINT_XINPUT_ENABLED, SDL_HINT_DIRECTINPUT_ENABLED}) {
        CAPTURE(driver);
        CHECK(SDL_GetHintBoolean(driver, SDL_TRUE) == SDL_FALSE); // as the driver itself asks
    }
    // Whatever else would let one in: a switch for one model of pad, a driver a newer SDL brings.
    REQUIRE(SDL_InitSubSystem(SDL_INIT_JOYSTICK) == 0);
    CHECK(SDL_NumJoysticks() == 0);
    SDL_QuitSubSystem(SDL_INIT_JOYSTICK);
}
