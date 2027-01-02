// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Linked into every test executable (tests/CMakeLists.txt adds it) and into the bench, whose smoke
// is a test. Dish opens every controller SDL finds, so a test that starts the SDL bridge would hear
// the buttons of whoever runs it. Here SDL's drivers for real hardware are off, which leaves the
// virtual pads a test plugs in. SDL puts the environment above SDL_SetHint, so Dish cannot turn
// these back on. A switch for one model of pad (SDL_JOYSTICK_HIDAPI_PS5) would beat the first of
// them; Dish sets none.

#include "HermeticPads.h"

#include "BeforeStaticObjects.h"

#include <cstdlib>
#include <initializer_list>

namespace {

void setEveryDriver(const wchar_t* value) {
    for (const wchar_t* driver :
         {L"SDL_JOYSTICK_HIDAPI", L"SDL_JOYSTICK_RAWINPUT", L"SDL_JOYSTICK_WGI",
          L"SDL_XINPUT_ENABLED", L"SDL_DIRECTINPUT_ENABLED"}) {
        _wputenv_s(driver, value);
    }
}

} // namespace

void dish::test::leaveRealPadsAlone() { setEveryDriver(L"0"); }

void dish::test::letRealPadsIn() { setEveryDriver(L""); } // which removes the variables

namespace {

// SDL answers a failed assertion of its own with a dialog, and waits for whoever sits at the PC.
void endOnSdlAssertions() { _wputenv_s(L"SDL_ASSERT", L"abort"); }

} // namespace

using dish::test::leaveRealPadsAlone;
DISH_BEFORE_STATIC_OBJECTS(leaveRealPadsAlone)
DISH_BEFORE_STATIC_OBJECTS(endOnSdlAssertions)
