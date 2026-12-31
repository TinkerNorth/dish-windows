// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The bridge's feedback without its threads and without a real controller. SDL has no virtual pad
// that is on XInput, and a real one must not vibrate, so a case names a pad's transport itself and
// brings a stand-in for XInput.

#pragma once

#include "Input/GamepadInputProcessor.h"
#include "Input/SDLGamepadBridge.h"
#include "core/input/PadTransport.h"

#include <SDL2/SDL.h>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

namespace dish::input {

class SdlBridgeTestAccess {
  public:
    using Vibrate = bool (*)(std::uint8_t slot, std::uint16_t strong, std::uint16_t weak) noexcept;

    // Before start(), and before a pad attaches.
    static void standInForXInput(SDLGamepadBridge& bridge, Vibrate vibrate) {
        bridge.xinputRumble_ = vibrate;
    }

    // Registers a pad SDL opened as `gc` and reaches the way `transport` says.
    static std::optional<GamepadInputProcessor::DeviceIndex>
    attach(SDLGamepadBridge& bridge, SDL_GameController* gc, const PadTransport& transport) {
        SDLGamepadBridge::Pad pad;
        pad.id = "sdl:" + std::to_string(SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(gc)));
        pad.kind = SDLGamepadBridge::PadKind::Controller;
        pad.gc = gc;
        pad.js = SDL_GameControllerGetJoystick(gc);
        pad.transport = transport;
        bridge.registerPad(pad);
        return pad.index;
    }

    // One pass of the feedback worker at `now`; its last one when Dish is `closing`.
    static bool pass(SDLGamepadBridge& bridge, std::chrono::steady_clock::time_point now,
                     bool closing = false) {
        return bridge.drainFeedbackWorker(now, closing);
    }
};

} // namespace dish::input
