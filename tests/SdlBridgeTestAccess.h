// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The bridge without its threads: a case runs a cycle of the SDL thread, or a pass of the feedback
// worker, itself. SDL has no virtual pad that is on XInput or that has a sensor, and a real one
// must not vibrate, so a case names a pad's transport and sensors itself and brings a stand-in for
// XInput.

#pragma once

#include "Input/GamepadInputProcessor.h"
#include "Input/SDLGamepadBridge.h"
#include "InstalledCatalog.h"
#include "core/controllerdb/PadModel.h"
#include "core/input/PadTransport.h"
#include "core/input/UsbReportParsers.h"

#include <catch2/catch_test_macros.hpp>

#include <QString>

#include <SDL2/SDL.h>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace dish::input {

class SdlBridgeTestAccess {
  public:
    using TimePoint = std::chrono::steady_clock::time_point;
    using Vibrate = bool (*)(std::uint8_t slot, std::uint16_t strong, std::uint16_t weak) noexcept;

    // Before start(), and before a pad attaches.
    static void standInForXInput(SDLGamepadBridge& bridge, Vibrate vibrate) {
        bridge.xinputRumble_ = vibrate;
    }

    // Registers a pad SDL opened as `gc`, of that family, and reaches the way `transport` says.
    static std::optional<GamepadInputProcessor::DeviceIndex> attach(SDLGamepadBridge& bridge,
                                                                    SDL_GameController* gc,
                                                                    const PadTransport& transport,
                                                                    usbparse::HidParser family) {
        SDLGamepadBridge::Pad pad;
        pad.id = "sdl:" + std::to_string(SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(gc)));
        pad.kind = SDLGamepadBridge::PadKind::Controller;
        pad.gc = gc;
        pad.js = SDL_GameControllerGetJoystick(gc);
        pad.transport = transport;
        pad.device.parser = family;
        bridge.registerPad(pad);
        return pad.index;
    }

    // One pass of the feedback worker at `now`; its last one when Dish is `closing`.
    static bool pass(SDLGamepadBridge& bridge, TimePoint now, bool closing = false) {
        return bridge.drainFeedbackWorker(now, closing);
    }

    // One cycle of the SDL thread at `now`, and the last thing that thread does.
    static void cycle(SDLGamepadBridge& bridge, TimePoint now) { bridge.pumpOnce(now); }
    static void closeAllDevices(SDLGamepadBridge& bridge) { bridge.closeAllDevices(); }

    static void giveSensors(SDLGamepadBridge& bridge, SDL_JoystickID pad) {
        bridge.padFor(pad)->device.motionCapable = true;
    }
};

} // namespace dish::input

namespace dish::test {

// SDL and a bridge that never starts: the case runs the SDL thread's cycles itself. Declared before
// the case's pads, which leave first.
class StillBridge {
  public:
    StillBridge() : bridge(&processor_, models_) {
        ensureApp();
        REQUIRE(SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) == 0);
        bridge.setAllowSdlVirtualForTest(true);
        processor_.setNanoTime(
            [this] { return std::chrono::nanoseconds(now_.time_since_epoch()).count(); });
        processor_.setReportSender([this](const std::string&, std::uint16_t buttons,
                                          std::uint8_t lt, std::uint8_t rt, std::int16_t lx,
                                          std::int16_t ly, std::int16_t rx, std::int16_t ry,
                                          std::uint32_t extended) {
            reports.push_back({buttons, lt, rt, lx, ly, rx, ry, extended});
        });
        processor_.setMotionSender(
            [this](const std::string&, std::int16_t gyroX, std::int16_t gyroY, std::int16_t gyroZ,
                   std::int16_t accelX, std::int16_t accelY, std::int16_t accelZ, std::uint32_t) {
                motion.push_back({gyroX, gyroY, gyroZ, accelX, accelY, accelZ});
            });
        processor_.setTouchpadSender(
            [this](const std::string&, const input::GamepadInputProcessor::TouchpadSample& sample) {
                touches.push_back(sample);
            });
    }
    ~StillBridge() {
        input::SdlBridgeTestAccess::closeAllDevices(bridge);
        SDL_QuitSubSystem(SDL_INIT_GAMECONTROLLER);
    }
    StillBridge(const StillBridge&) = delete;
    StillBridge& operator=(const StillBridge&) = delete;
    StillBridge(StillBridge&&) = delete;
    StillBridge& operator=(StillBridge&&) = delete;

    // One cycle, far enough from the last that no rate limit holds a sample back.
    void cycle() {
        now_ += std::chrono::milliseconds(10);
        input::SdlBridgeTestAccess::cycle(bridge, now_);
    }
    void cycleWith(SDL_Event event) {
        REQUIRE(SDL_PushEvent(&event) == 1);
        cycle();
    }
    // Finds what was plugged in, and forgets what that made it say.
    void meet() {
        cycle();
        reports.clear();
    }
    // What feedback for a pad it met is addressed to.
    std::uint32_t indexOf(const QString& deviceId) const {
        return processor_.find(deviceId.toStdString()).value();
    }

  private:
    input::GamepadInputProcessor processor_;
    controllerdb::PadModelResolver models_;
    std::chrono::steady_clock::time_point now_ = std::chrono::steady_clock::now();

  public:
    input::SDLGamepadBridge bridge;
    std::vector<input::GamepadInputProcessor::DeviceState> reports;
    std::vector<input::GamepadInputProcessor::MotionSample> motion;
    std::vector<input::GamepadInputProcessor::TouchpadSample> touches;
};

} // namespace dish::test
