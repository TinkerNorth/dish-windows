// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// What the SDL thread makes of a cycle's events: which devices it opens, and the
// reports, motion samples and touch frames their events become. The bridge never
// starts here. A case runs the cycles itself, so nothing waits and nothing races.

#include "Input/SDLGamepadBridge.h"

#include "HotPathRig.h"
#include "Input/GamepadInputProcessor.h"
#include "Input/JoystickMapping.h"
#include "SdlBridgeTestAccess.h"
#include "core/input/SdlMotionConvert.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QByteArray>
#include <QCoreApplication>
#include <QObject>
#include <QString>
#include <QStringList>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace {

namespace hp = dish::test::hotpath;
using dish::input::GamepadInputProcessor;
using dish::input::JoystickRemap;
using dish::input::RemapButton;
using dish::input::SdlBridgeTestAccess;
using dish::input::SDLGamepadBridge;
using dish::test::StillBridge;
using hp::VirtualKind;
using hp::VirtualPad;
using Buttons = GamepadInputProcessor::Buttons;

SDL_Event sensorEvent(SDL_JoystickID pad, SDL_SensorType sensor, float x, float y, float z) {
    SDL_Event ev{};
    ev.type = SDL_CONTROLLERSENSORUPDATE;
    ev.csensor.which = pad;
    ev.csensor.sensor = sensor;
    ev.csensor.data[0] = x;
    ev.csensor.data[1] = y;
    ev.csensor.data[2] = z;
    return ev;
}

SDL_Event touchEvent(SDL_JoystickID pad, SDL_EventType type, int finger, float x, float y) {
    SDL_Event ev{};
    ev.type = type;
    ev.ctouchpad.which = pad;
    ev.ctouchpad.finger = finger;
    ev.ctouchpad.x = x;
    ev.ctouchpad.y = y;
    return ev;
}

constexpr SDL_JoystickID kNobody = 12345;

} // namespace

// ── Which devices it opens ──────────────────────────────────────────────────

TEST_CASE("bridge input: a pad beyond the 32 there is room for is left alone",
          "[sdl-bridge][input]") {
    const auto kind = GENERATE(VirtualKind::GameController, VirtualKind::RawJoystick);
    StillBridge still;
    std::vector<std::unique_ptr<VirtualPad>> pads;
    for (int i = 0; i < 33; ++i) { pads.push_back(std::make_unique<VirtualPad>("Crowd", kind)); }
    still.cycle();
    CHECK(still.bridge.devices().size() == 32);

    pads.clear();
    still.cycle();
    CHECK(still.bridge.devices().isEmpty());
}

TEST_CASE("bridge input: a pad SDL itself made up is none of the person's", "[sdl-bridge][input]") {
    const auto kind = GENERATE(VirtualKind::GameController, VirtualKind::RawJoystick);
    StillBridge still;
    still.bridge.setAllowSdlVirtualForTest(false);
    const VirtualPad pad("Made up", kind);
    still.cycle();
    CHECK(still.bridge.devices().isEmpty());
}

TEST_CASE("bridge input: a device with axes and no button is no pad", "[sdl-bridge][input]") {
    StillBridge still;
    const int tiltSensor = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_UNKNOWN, /*naxes=*/3,
                                                     /*nbuttons=*/0, /*nhats=*/0);
    REQUIRE(tiltSensor >= 0);
    still.cycle();
    CHECK(still.bridge.devices().isEmpty());
    SDL_JoystickDetachVirtual(tiltSensor);
}

// ── Reports ─────────────────────────────────────────────────────────────────

TEST_CASE("bridge input: all a pad did in a cycle is one report", "[sdl-bridge][input]") {
    const auto kind = GENERATE(VirtualKind::GameController, VirtualKind::RawJoystick);
    StillBridge still;
    const VirtualPad pad("Moving pad", kind);
    still.meet();

    pad.setAxis(0, 20000);
    pad.setAxis(1, -20000);
    pad.setButton(0, true);
    still.cycle();
    REQUIRE(still.reports.size() == 1);
    CHECK(still.reports.front().lx > 0);
    CHECK(still.reports.front().ly > 0);
    CHECK(still.reports.front().wButtons == Buttons::kA);

    still.cycle();
    CHECK(still.reports.size() == 1);
}

TEST_CASE("bridge input: a raw joystick follows a person's own layout while it has one",
          "[sdl-bridge][input]") {
    StillBridge still;
    const VirtualPad pad("Odd joystick", VirtualKind::RawJoystick);
    still.meet();
    const auto whatButtonZeroIs = [&] {
        pad.setButton(0, true);
        still.cycle();
        pad.setButton(0, false);
        still.cycle();
        return still.reports.at(still.reports.size() - 2).wButtons;
    };
    CHECK(whatButtonZeroIs() == Buttons::kA);

    JoystickRemap own;
    own.buttons[static_cast<std::size_t>(RemapButton::A)] = 1;
    own.buttons[static_cast<std::size_t>(RemapButton::B)] = 0;
    still.bridge.setJoystickRemap(VirtualPad::kRawVendorId, VirtualPad::kRawProductId, own);
    CHECK(whatButtonZeroIs() == Buttons::kB);

    still.bridge.clearJoystickRemap(VirtualPad::kRawVendorId, VirtualPad::kRawProductId);
    CHECK(whatButtonZeroIs() == Buttons::kA);
}

TEST_CASE("bridge input: a raw joystick's hat is its d-pad", "[sdl-bridge][input]") {
    StillBridge still;
    const VirtualPad pad("Hat joystick", VirtualKind::RawJoystick);
    still.meet();
    pad.setHat(SDL_HAT_RIGHTUP);
    still.cycle();
    REQUIRE(still.reports.size() == 1);
    CHECK(still.reports.front().wButtons == (Buttons::kDpadUp | Buttons::kDpadRight));
}

TEST_CASE("bridge input: a pad SDL maps anew is read anew", "[sdl-bridge][input]") {
    StillBridge still;
    const VirtualPad pad("Mapped pad");
    still.meet();
    pad.setButton(0, true);
    still.cycle();
    REQUIRE(still.reports.size() == 1);
    CHECK(still.reports.back().wButtons == Buttons::kA);

    const std::unique_ptr<char, decltype(&SDL_free)> current(
        SDL_GameControllerMapping(SDL_GameControllerFromInstanceID(pad.instanceId())), &SDL_free);
    const QByteArray swapped = QByteArray(current.get()).replace("a:b0,b:b1,", "a:b1,b:b0,");
    REQUIRE(swapped != current.get());
    REQUIRE(SDL_GameControllerAddMapping(swapped.constData()) >= 0);
    still.cycle();
    REQUIRE(still.reports.size() == 2);
    CHECK(still.reports.back().wButtons == Buttons::kB);
}

TEST_CASE("bridge input: a pad that Dish reads past SDL says nothing here until it is let go",
          "[sdl-bridge][input]") {
    const auto kind = GENERATE(VirtualKind::GameController, VirtualKind::RawJoystick);
    StillBridge still;
    const VirtualPad pad("Twin pad", kind);
    still.meet();
    SdlBridgeTestAccess::giveSensors(still.bridge, pad.instanceId());
    const auto doEverything = [&](std::int16_t x) {
        pad.setAxis(0, x);
        still.cycleWith(sensorEvent(pad.instanceId(), SDL_SENSOR_ACCEL, 0.0F, 9.8F, 0.0F));
        still.cycleWith(sensorEvent(pad.instanceId(), SDL_SENSOR_GYRO, 1.0F, 0.0F, 0.0F));
        still.cycleWith(touchEvent(pad.instanceId(), SDL_CONTROLLERTOUCHPADDOWN, 0, 0.5F, 0.5F));
    };

    still.bridge.setSuppressedDeviceIds({pad.deviceId().toStdString()});
    doEverything(20000);
    CHECK(still.reports.empty());
    CHECK(still.motion.empty());
    CHECK(still.touches.empty());

    still.bridge.setSuppressedDeviceIds({});
    doEverything(-20000);
    CHECK(still.reports.size() == 1);
    CHECK(still.motion.size() == 1);
    CHECK(still.touches.size() == 1);
}

// ── Motion and touch ────────────────────────────────────────────────────────

TEST_CASE("bridge input: every turn goes out with the gravity known at the time",
          "[sdl-bridge][input][motion]") {
    StillBridge still;
    const VirtualPad pad("Tilting pad");
    still.meet();
    const SDL_JoystickID id = pad.instanceId();
    const SDL_Event turn = sensorEvent(id, SDL_SENSOR_GYRO, 1.0F, 2.0F, 3.0F);
    const SDL_Event gravity = sensorEvent(id, SDL_SENSOR_ACCEL, 1.0F, 9.8F, 2.0F);

    still.cycleWith(gravity);
    still.cycleWith(turn);
    CHECK(still.motion.empty()); // the pad has no sensors to speak of

    SdlBridgeTestAccess::giveSensors(still.bridge, id);
    still.cycleWith(turn);
    CHECK(still.motion.empty()); // no gravity yet, and none is not zero
    still.cycleWith(gravity);
    CHECK(still.motion.empty());
    still.cycleWith(turn);
    REQUIRE(still.motion.size() == 1);
    CHECK(still.motion.front().gyroX == dish::input::gyroRadPerSecToInt16(1.0F));
    CHECK(still.motion.front().gyroY == dish::input::gyroRadPerSecToInt16(2.0F));
    CHECK(still.motion.front().gyroZ == dish::input::gyroRadPerSecToInt16(3.0F));
    CHECK(still.motion.front().accelX == dish::input::accelMps2ToInt16(1.0F));
    CHECK(still.motion.front().accelY == dish::input::accelMps2ToInt16(9.8F));
    CHECK(still.motion.front().accelZ == dish::input::accelMps2ToInt16(2.0F));

    still.cycleWith(sensorEvent(id, SDL_SENSOR_UNKNOWN, 1.0F, 1.0F, 1.0F));
    still.cycleWith(sensorEvent(kNobody, SDL_SENSOR_GYRO, 1.0F, 1.0F, 1.0F));
    CHECK(still.motion.size() == 1);
}

TEST_CASE("bridge input: two fingers on a touchpad, and every contact has a number of its own",
          "[sdl-bridge][input][touchpad]") {
    StillBridge still;
    const VirtualPad pad("Touched pad");
    still.meet();
    const auto touch = [&](SDL_EventType type, int finger, float x, float y) {
        still.cycleWith(touchEvent(pad.instanceId(), type, finger, x, y));
        return still.touches.back();
    };

    const auto down = touch(SDL_CONTROLLERTOUCHPADDOWN, 0, 0.25F, 0.75F);
    CHECK(down.finger0Active);
    CHECK_FALSE(down.finger1Active);
    CHECK(down.finger0X == dish::input::touchpadCoordToInt16(0.25F));
    CHECK(down.finger0Y == dish::input::touchpadCoordToInt16(0.75F));

    const auto moved = touch(SDL_CONTROLLERTOUCHPADMOTION, 0, 0.5F, 0.5F);
    CHECK(moved.finger0Id == down.finger0Id);
    CHECK(moved.finger0X == dish::input::touchpadCoordToInt16(0.5F));

    const auto second = touch(SDL_CONTROLLERTOUCHPADDOWN, 1, 1.0F, 1.0F);
    CHECK(second.finger0Active);
    CHECK(second.finger1Active);
    CHECK(second.finger1Y == dish::input::touchpadCoordToInt16(1.0F));

    const auto lifted = touch(SDL_CONTROLLERTOUCHPADUP, 0, 0.5F, 0.5F);
    CHECK_FALSE(lifted.finger0Active);
    CHECK(lifted.finger1Active);
    CHECK(touch(SDL_CONTROLLERTOUCHPADDOWN, 0, 0.5F, 0.5F).finger0Id != down.finger0Id);

    // There is no room for a third finger on the wire, nor for a pad nobody opened.
    CHECK(touch(SDL_CONTROLLERTOUCHPADDOWN, 2, 0.1F, 0.1F).sameTouch(still.touches.at(4)));
    const std::size_t before = still.touches.size();
    still.cycleWith(touchEvent(kNobody, SDL_CONTROLLERTOUCHPADDOWN, 0, 0.5F, 0.5F));
    CHECK(still.touches.size() == before);
}

// ── What it passes on ───────────────────────────────────────────────────────

TEST_CASE("bridge input: the controls page is offered what a person pressed, while it asks",
          "[sdl-bridge][input][capture]") {
    StillBridge still;
    const VirtualPad pad("Captured joystick", VirtualKind::RawJoystick);
    still.meet();
    still.bridge.setAllowSdlVirtualForTest(false);
    const VirtualPad unopened("A joystick Dish left alone", VirtualKind::RawJoystick);
    still.meet();
    QStringList offered;
    QObject::connect(&still.bridge, &SDLGamepadBridge::rawJoystickInput, &still.bridge,
                     [&](const QString& id, int kind, int index, int value) {
                         CHECK(id == pad.deviceId());
                         offered.append(QStringLiteral("%1 %2 %3").arg(kind).arg(index).arg(value));
                     });
    const auto offers = [&] {
        offered.clear();
        still.cycle();
        QCoreApplication::processEvents();
        return offered;
    };
    pad.setButton(3, true);
    CHECK(offers().isEmpty());

    still.bridge.setJoystickCaptureEnabled(true);
    pad.setButton(3, false);
    CHECK(offers().isEmpty()); // letting go is not a choice
    pad.setButton(3, true);
    CHECK(offers() == QStringList{QStringLiteral("1 3 1")});
    pad.setAxis(2, 9000);
    CHECK(offers().isEmpty()); // nor is a stick near its middle
    pad.setAxis(2, -30000);
    CHECK(offers() == QStringList{QStringLiteral("0 2 -30000")});
    pad.setHat(SDL_HAT_LEFT);
    CHECK(offers() == QStringList{QStringLiteral("2 0 8")});
    pad.setHat(SDL_HAT_CENTERED);
    CHECK(offers().isEmpty());
    unopened.setButton(3, true);
    CHECK(offers().isEmpty());

    still.bridge.setJoystickCaptureEnabled(false);
    pad.setButton(5, true);
    CHECK(offers().isEmpty());
}

TEST_CASE("bridge input: sound devices that come and go are passed on", "[sdl-bridge][input]") {
    const auto type = GENERATE(SDL_AUDIODEVICEADDED, SDL_AUDIODEVICEREMOVED);
    StillBridge still;
    int changes = 0;
    QObject::connect(&still.bridge, &SDLGamepadBridge::audioDevicesChanged, &still.bridge,
                     [&changes] { ++changes; });
    SDL_Event ev{};
    ev.type = type;
    still.cycleWith(ev);
    QCoreApplication::processEvents();
    CHECK(changes == 1);
}
