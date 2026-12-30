// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Linked into every test executable (tests/CMakeLists.txt adds it). Dish opens every controller SDL
// finds, so a test that starts the SDL bridge would hear the buttons of whoever runs it. Here SDL's
// drivers for real hardware are off, which leaves the virtual pads a test plugs in. SDL_SetHint,
// which Dish uses, cannot turn one back on: SDL puts the environment first.

#include "BeforeStaticObjects.h"

#include <cstdlib>
#include <initializer_list>

namespace {

void leaveRealPadsAlone() {
    for (const wchar_t* driver :
         {L"SDL_JOYSTICK_HIDAPI", L"SDL_JOYSTICK_RAWINPUT", L"SDL_JOYSTICK_WGI",
          L"SDL_XINPUT_ENABLED", L"SDL_DIRECTINPUT_ENABLED"}) {
        _wputenv_s(driver, L"0");
    }
}

} // namespace

DISH_BEFORE_STATIC_OBJECTS(leaveRealPadsAlone)
