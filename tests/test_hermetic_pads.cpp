// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// HermeticPads.cpp from the inside: no controller of this PC gets into a test.

#include "HermeticPads.h"
#include "Input/GamepadInputProcessor.h"
#include "Input/SDLGamepadBridge.h"
#include "InstalledCatalog.h"
#include "core/controllerdb/PadModel.h"

#include <catch2/catch_test_macros.hpp>

#include <SDL.h>

#include <algorithm>
#include <string_view>

namespace {

constexpr const char* kDrivers[] = {SDL_HINT_JOYSTICK_HIDAPI, SDL_HINT_JOYSTICK_RAWINPUT,
                                    SDL_HINT_JOYSTICK_WGI, SDL_HINT_XINPUT_ENABLED,
                                    SDL_HINT_DIRECTINPUT_ENABLED};

// As the driver itself asks before it looks for a pad.
bool isOn(const char* driver) { return SDL_GetHintBoolean(driver, SDL_TRUE) == SDL_TRUE; }

} // namespace

TEST_CASE("SDL finds no controller of this PC", "[hermetic]") {
    dish::test::ensureApp();
    dish::input::GamepadInputProcessor processor;
    const dish::controllerdb::PadModelResolver models;
    dish::input::SDLGamepadBridge bridge(&processor, models);
    bridge.start();
    bridge.stop(); // by now its thread has set the hints Dish wants
    for (const char* driver : kDrivers) {
        CAPTURE(driver);
        CHECK_FALSE(isOn(driver));
    }
    // Whatever else would let one in: a switch for one model of pad, a driver a newer SDL brings.
    REQUIRE(SDL_InitSubSystem(SDL_INIT_JOYSTICK) == 0);
    CHECK(SDL_NumJoysticks() == 0);
    SDL_QuitSubSystem(SDL_INIT_JOYSTICK);
}

TEST_CASE("A measurement gets SDL's drivers back when it asks", "[hermetic]") {
    dish::test::letRealPadsIn();
    const bool back = std::ranges::all_of(kDrivers, isOn);
    dish::test::leaveRealPadsAlone();
    CHECK(back);
    CHECK(std::ranges::none_of(kDrivers, isOn));
}

TEST_CASE("An assertion of SDL's ends the run, and asks nobody", "[hermetic]") {
    const char* const answer = SDL_getenv("SDL_ASSERT"); // where it looks before it asks
    REQUIRE(answer != nullptr);
    CHECK(std::string_view(answer) == "abort");
}
