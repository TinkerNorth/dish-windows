// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Which way a pad's rumble goes, and that it ends. A pad on XInput is vibrated
// without SDL; every other pad is vibrated by SDL, which knows which one it
// opened. XInput is a stand-in here (SdlBridgeTestAccess.h). Then what else a pad
// is told: its light bar, its trigger motors and the reports only a DualSense has.

#include "Input/SDLGamepadBridge.h"

#include "HotPathRig.h"
#include "InstalledCatalog.h"
#include "SdlBridgeTestAccess.h"
#include "core/controllerdb/PadModel.h"
#include "core/input/PadTransport.h"
#include "core/input/UsbOutputReports.h"
#include "core/input/UsbReportParsers.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>

namespace {

namespace hp = dish::test::hotpath;
namespace usbout = dish::input::usbout;
using dish::input::PadDriver;
using dish::input::PadTransport;
using dish::input::SdlBridgeTestAccess;
using dish::input::SDLGamepadBridge;
using dish::input::usbparse::HidParser;
using dish::test::StillBridge;
using std::chrono::milliseconds;

// XInput's four pads: what each was last told, and how many calls there were in all.
struct XInputPads {
    static inline std::array<std::uint32_t, 4> last{};
    static inline int calls = 0;
    static inline bool takesThem = true;

    static void reset(bool takes = true) {
        last = {};
        calls = 0;
        takesThem = takes;
    }
    static bool vibrate(std::uint8_t slot, std::uint16_t strong, std::uint16_t weak) noexcept {
        ++calls;
        if (takesThem) { last[slot] = hp::motors(strong, weak); }
        return takesThem;
    }
};

// One virtual pad SDL opened, on the first player seat, and attached the way a case says.
class OnePad {
  public:
    explicit OnePad(const PadTransport& transport, bool xinputTakesIt = true,
                    HidParser family = HidParser::None) {
        XInputPads::reset(xinputTakesIt);
        SdlBridgeTestAccess::standInForXInput(still_.bridge, &XInputPads::vibrate);
        pad_.emplace("Feedback pad");
        REQUIRE(pad_->ok());
        controller_ = SDL_GameControllerOpen(0);
        REQUIRE(controller_ != nullptr);
        REQUIRE(SDL_GameControllerGetPlayerIndex(controller_) == 0);
        const auto index =
            SdlBridgeTestAccess::attach(still_.bridge, controller_, transport, family);
        REQUIRE(index.has_value());
        index_ = *index;
    }
    ~OnePad() {
        SDL_GameControllerClose(controller_);
        pad_.reset();
    }
    OnePad(const OnePad&) = delete;
    OnePad& operator=(const OnePad&) = delete;
    OnePad(OnePad&&) = delete;
    OnePad& operator=(OnePad&&) = delete;

    // Tells the pad something, by the number the processor knows it by.
    void tell(const std::function<void(SDLGamepadBridge&, std::uint32_t index)>& post) {
        post(still_.bridge, index_);
    }
    void rumble(std::uint16_t strong, std::uint16_t weak, std::uint16_t ms) {
        still_.bridge.postRumble(index_, strong, weak, ms);
    }
    void light(std::uint8_t r, std::uint8_t g, std::uint8_t b) {
        still_.bridge.postLightbar(index_, r, g, b);
    }
    // A pass of the worker `ms` into the case; whether something is left for a later one.
    bool passAt(int ms) {
        return SdlBridgeTestAccess::pass(still_.bridge, start_ + milliseconds(ms));
    }
    void lastPass() { SdlBridgeTestAccess::pass(still_.bridge, start_, /*closing=*/true); }

    std::uint64_t throughSdl() const { return pad_->rumbles(); }
    std::uint32_t lastThroughSdl() const { return pad_->lastRumble(); }
    const hp::VirtualPad& pad() const { return *pad_; }

  private:
    StillBridge still_;
    std::optional<hp::VirtualPad> pad_;
    SDL_GameController* controller_ = nullptr;
    dish::input::GamepadInputProcessor::DeviceIndex index_ = 0;
    std::chrono::steady_clock::time_point start_ = std::chrono::steady_clock::now();
};

const PadTransport kThirdOnXInput{PadDriver::XInput, std::uint8_t{2}};
const PadTransport kThroughSdl{PadDriver::HidApi, std::nullopt};

} // namespace

TEST_CASE("bridge feedback: a pad on XInput vibrates there, in its own slot",
          "[sdl-bridge][feedback]") {
    OnePad pad(kThirdOnXInput);
    pad.rumble(0x4000, 0x2000, 100);
    CHECK(pad.passAt(0));
    CHECK(XInputPads::last == std::array<std::uint32_t, 4>{0, 0, hp::motors(0x4000, 0x2000), 0});
    CHECK(pad.throughSdl() == 0);
}

TEST_CASE("bridge feedback: a pad on any other driver never vibrates a pad on XInput",
          "[sdl-bridge][feedback]") {
    for (const PadDriver driver :
         {PadDriver::DirectInput, PadDriver::HidApi, PadDriver::RawInput, PadDriver::Virtual,
          PadDriver::WindowsGamingInput, PadDriver::XInput}) { // the last one without its slot
        CAPTURE(static_cast<int>(driver));
        OnePad pad(PadTransport{driver, std::nullopt});
        pad.rumble(0x4000, 0x2000, 100);
        CHECK_FALSE(pad.passAt(0));
        CHECK(pad.lastThroughSdl() == hp::motors(0x4000, 0x2000));
        CHECK(XInputPads::calls == 0);
    }
}

TEST_CASE("bridge feedback: the running bridge vibrates a pad on the first seat through SDL",
          "[sdl-bridge][feedback]") {
    dish::test::ensureApp();
    XInputPads::reset();
    dish::input::GamepadInputProcessor processor;
    const dish::controllerdb::PadModelResolver models;
    SDLGamepadBridge bridge(&processor, models);
    bridge.setAllowSdlVirtualForTest(true);
    SdlBridgeTestAccess::standInForXInput(bridge, &XInputPads::vibrate);
    SDL_GetTicks64();
    bridge.start();
    REQUIRE(hp::pumpUntil([] { return SDL_WasInit(SDL_INIT_GAMECONTROLLER) != 0; }));
    const hp::VirtualPad pad("Seated pad");
    REQUIRE(pad.ok());
    REQUIRE(hp::pumpUntil([&] { return bridge.devices().size() == 1; }));
    REQUIRE(SDL_JoystickFromPlayerIndex(0) != nullptr);

    bridge.postRumble(*processor.find(pad.deviceId().toStdString()), 0x4000, 0x2000, 100);
    CHECK(hp::pumpUntil([&] { return pad.lastRumble() == hp::motors(0x4000, 0x2000); }));
    CHECK(XInputPads::calls == 0);
    bridge.stop();
}

TEST_CASE("bridge feedback: a rumble on XInput ends when its time is over",
          "[sdl-bridge][feedback]") {
    OnePad pad(kThirdOnXInput);
    pad.rumble(0x4000, 0x2000, 100);
    CHECK(pad.passAt(0));
    CHECK(pad.passAt(99));
    CHECK(XInputPads::last[2] == hp::motors(0x4000, 0x2000));
    CHECK_FALSE(pad.passAt(100));
    CHECK(XInputPads::last[2] == 0);
    CHECK(XInputPads::calls == 2);
}

TEST_CASE("bridge feedback: a rumble without a time runs until it is told to stop",
          "[sdl-bridge][feedback]") {
    OnePad pad(kThirdOnXInput);
    pad.rumble(0x4000, 0x2000, 0);
    CHECK_FALSE(pad.passAt(0));
    pad.rumble(0x4000, 0x2000, 0); // nothing new
    CHECK_FALSE(pad.passAt(50));
    CHECK(XInputPads::calls == 1);
    pad.rumble(0, 0, 0);
    CHECK_FALSE(pad.passAt(60000));
    CHECK(XInputPads::last[2] == 0);
    CHECK(XInputPads::calls == 2);
}

TEST_CASE("bridge feedback: a stop ends a timed rumble, and its end says nothing more",
          "[sdl-bridge][feedback]") {
    OnePad pad(kThirdOnXInput);
    pad.rumble(0x4000, 0x2000, 100);
    CHECK(pad.passAt(0));
    pad.rumble(0, 0, 0);
    CHECK_FALSE(pad.passAt(10));
    CHECK(XInputPads::last[2] == 0);
    pad.rumble(0, 0, 0); // and again
    CHECK_FALSE(pad.passAt(200));
    CHECK(XInputPads::calls == 2);
}

TEST_CASE("bridge feedback: a rumble that arrives as Dish closes is not left running",
          "[sdl-bridge][feedback]") {
    OnePad pad(kThirdOnXInput);
    pad.rumble(0x4000, 0x2000, 100);
    pad.lastPass();
    CHECK(XInputPads::last[2] == 0);
}

TEST_CASE("bridge feedback: what XInput does not take goes through SDL", "[sdl-bridge][feedback]") {
    OnePad pad(kThirdOnXInput, /*xinputTakesIt=*/false);
    pad.rumble(0x4000, 0x2000, 100);
    CHECK_FALSE(pad.passAt(0));
    CHECK(XInputPads::calls == 1);
    CHECK(pad.lastThroughSdl() == hp::motors(0x4000, 0x2000));
}

TEST_CASE("bridge feedback: SDL gets the newest of rumbles that come fast, a little later",
          "[sdl-bridge][feedback]") {
    OnePad pad(kThroughSdl);
    pad.rumble(0x1000, 0, 100);
    CHECK_FALSE(pad.passAt(0));
    pad.rumble(0x2000, 0, 100);
    CHECK(pad.passAt(4));
    pad.rumble(0x3000, 0, 100);
    CHECK(pad.passAt(8));
    CHECK(pad.lastThroughSdl() == hp::motors(0x1000, 0));
    CHECK_FALSE(pad.passAt(12));
    CHECK(pad.lastThroughSdl() == hp::motors(0x3000, 0));
    CHECK(pad.throughSdl() == 2);
}

TEST_CASE("bridge feedback: a rumble that waits goes to XInput once it takes the pad again",
          "[sdl-bridge][feedback]") {
    OnePad pad(kThirdOnXInput, /*xinputTakesIt=*/false);
    pad.rumble(0x1000, 0, 100);
    CHECK_FALSE(pad.passAt(0));
    pad.rumble(0x2000, 0, 100);
    CHECK(pad.passAt(4));
    XInputPads::takesThem = true;
    CHECK(pad.passAt(12));
    CHECK(XInputPads::last[2] == hp::motors(0x2000, 0));
    CHECK(pad.throughSdl() == 1);
    CHECK_FALSE(pad.passAt(112));
    CHECK(XInputPads::last[2] == 0);
}

TEST_CASE("bridge feedback: the light bar takes a colour once, and the newest of fast ones",
          "[sdl-bridge][feedback][lightbar]") {
    OnePad pad(kThroughSdl);
    pad.light(0x10, 0, 0);
    CHECK_FALSE(pad.passAt(0));
    CHECK(pad.pad().lastLed() == 0x100000);
    pad.light(0, 0x20, 0);
    CHECK(pad.passAt(4));
    pad.light(0, 0, 0x30);
    CHECK(pad.passAt(8));
    CHECK(pad.pad().leds() == 1);
    CHECK_FALSE(pad.passAt(12));
    CHECK(pad.pad().lastLed() == 0x000030);
    pad.light(0, 0, 0x30);
    CHECK_FALSE(pad.passAt(16));
    CHECK(pad.pad().leds() == 2);

    // Off, and on again from off, is a step a person sees: neither waits.
    pad.light(0, 0, 0);
    CHECK_FALSE(pad.passAt(17));
    CHECK(pad.pad().lastLed() == 0);
    pad.light(0x40, 0x40, 0x40);
    CHECK_FALSE(pad.passAt(18));
    CHECK(pad.pad().lastLed() == 0x404040);
}

TEST_CASE("bridge feedback: a pending light bar lands as Dish closes, and a running motor stops",
          "[sdl-bridge][feedback][lightbar]") {
    OnePad pad(kThroughSdl);
    pad.rumble(0x1000, 0, 0);
    pad.light(0x10, 0, 0);
    CHECK_FALSE(pad.passAt(0));
    pad.rumble(0x2000, 0, 0);
    pad.light(0x20, 0, 0);
    CHECK(pad.passAt(0));
    pad.lastPass();
    CHECK(pad.lastThroughSdl() == 0U);
    CHECK(pad.pad().lastLed() == 0x200000);
}

TEST_CASE("bridge feedback: a rumble without an end time stops when Dish closes, on every path",
          "[sdl-bridge][feedback]") {
    SECTION("direct XInput") {
        OnePad pad(kThirdOnXInput);
        pad.rumble(0x4000, 0x2000, 0);
        CHECK_FALSE(pad.passAt(0));
        REQUIRE(XInputPads::last[2] == hp::motors(0x4000, 0x2000));
        pad.lastPass();
        CHECK(XInputPads::last[2] == 0U);
    }
    SECTION("SDL game controller") {
        OnePad pad(kThroughSdl);
        pad.rumble(0x4000, 0x2000, 0);
        CHECK_FALSE(pad.passAt(0));
        REQUIRE(pad.lastThroughSdl() == hp::motors(0x4000, 0x2000));
        pad.lastPass();
        CHECK(pad.lastThroughSdl() == 0U);
    }
    SECTION("raw joystick") {
        StillBridge still;
        const hp::VirtualPad pad("Plain joystick", hp::VirtualKind::RawJoystick);
        still.cycle();
        const std::uint32_t index = still.indexOf(pad.deviceId());
        const auto now = std::chrono::steady_clock::now();
        still.bridge.postRumble(index, 0x4000, 0x2000, 0);
        CHECK_FALSE(SdlBridgeTestAccess::pass(still.bridge, now));
        REQUIRE(pad.lastRumble() == hp::motors(0x4000, 0x2000));
        SdlBridgeTestAccess::pass(still.bridge, now, /*closing=*/true);
        CHECK(pad.lastRumble() == 0U);
    }
}

TEST_CASE("bridge feedback: the trigger motors turn through SDL", "[sdl-bridge][feedback]") {
    OnePad pad(kThroughSdl);
    pad.tell([](SDLGamepadBridge& bridge, std::uint32_t index) {
        bridge.postTriggerRumble(index, 0x3000, 0x1000, 50);
    });
    CHECK_FALSE(pad.passAt(0));
    CHECK(pad.pad().lastTriggerRumble() == hp::motors(0x3000, 0x1000));
}

TEST_CASE("bridge feedback: a raw joystick can rumble, and nothing else",
          "[sdl-bridge][feedback]") {
    StillBridge still;
    const hp::VirtualPad pad("Plain joystick", hp::VirtualKind::RawJoystick);
    still.cycle();
    const std::uint32_t index = still.indexOf(pad.deviceId());
    const auto pass = [&still] {
        return SdlBridgeTestAccess::pass(still.bridge, std::chrono::steady_clock::now());
    };
    still.bridge.postTriggerRumble(index, 0x3000, 0x1000, 50);
    still.bridge.postLightbar(index, 1, 2, 3);
    CHECK_FALSE(pass());
    CHECK(pad.triggerRumbles() == 0);
    CHECK(pad.leds() == 0);

    still.bridge.postRumble(index, 0x4000, 0x2000, 0);
    CHECK_FALSE(pass());
    CHECK(pad.lastRumble() == hp::motors(0x4000, 0x2000));
    still.bridge.postRumble(index, 0x4000, 0x2000, 0); // it runs until it is told to stop
    CHECK_FALSE(pass());
    CHECK(pad.rumbles() == 1);
}

// ── The reports only a DualSense has ────────────────────────────────────────

namespace {

constexpr std::array<std::uint8_t, usbout::kTriggerEffectBlockBytes> kLeft{1, 2, 3};
constexpr std::array<std::uint8_t, usbout::kTriggerEffectBlockBytes> kRight{4, 5, 6};

using Report = std::array<std::uint8_t, usbout::kMaxOutputReportBytes>;

void tellTriggers(SDLGamepadBridge& bridge, std::uint32_t index) {
    bridge.postTriggerEffects(index, kLeft, kRight);
}
void tellPlayerLights(SDLGamepadBridge& bridge, std::uint32_t index) {
    bridge.postPlayerLeds(index, 0x15);
}
void tellMuteLamp(SDLGamepadBridge& bridge, std::uint32_t index) {
    bridge.postMicLed(index, usbout::kMicMuteLedPulse);
}

} // namespace

TEST_CASE("bridge feedback: a DualSense gets its triggers, player lights and mute lamp in reports "
          "of its own, and the lamp stays as it was",
          "[sdl-bridge][feedback][dualsense]") {
    OnePad pad(kThroughSdl, true, HidParser::DualSense);
    usbout::FeedbackState shown;
    Report report{};
    // SDL adds the report id, so it is handed what follows it.
    const auto gotTheReport = [&] {
        CHECK_FALSE(pad.passAt(0));
        const auto body =
            std::span(report).subspan(usbout::kDs5EffectBodyOffset, usbout::kDs5EffectBodyBytes);
        return std::ranges::equal(pad.pad().lastEffect(), body);
    };
    pad.tell(&tellTriggers);
    usbout::buildTriggerEffectsReport(HidParser::DualSense, shown, kLeft.data(), kRight.data(),
                                      report.data(), report.size());
    CHECK(gotTheReport());

    pad.tell(&tellMuteLamp);
    usbout::buildMicMuteLedReport(HidParser::DualSense, shown, usbout::kMicMuteLedPulse,
                                  report.data(), report.size());
    CHECK(gotTheReport());

    pad.tell(&tellPlayerLights);
    usbout::buildPlayerLedsReport(HidParser::DualSense, shown, 0x15, 0, report.data(),
                                  report.size());
    CHECK(gotTheReport());
    CHECK(pad.pad().effects() == 3);

    // On close, stiff triggers are released back to off.
    pad.lastPass();
    std::array<std::uint8_t, usbout::kTriggerEffectBlockBytes> off{};
    usbout::buildTriggerEffectsReport(HidParser::DualSense, shown, off.data(), off.data(),
                                      report.data(), report.size());
    const auto offBody =
        std::span(report).subspan(usbout::kDs5EffectBodyOffset, usbout::kDs5EffectBodyBytes);
    CHECK(std::ranges::equal(pad.pad().lastEffect(), offBody));
}

TEST_CASE("bridge feedback: a pad of another family gets none of a DualSense's reports",
          "[sdl-bridge][feedback][dualsense]") {
    for (const HidParser family : {HidParser::DualShock4, HidParser::SwitchProUsb,
                                   HidParser::SteamController, HidParser::None}) {
        CAPTURE(static_cast<int>(family));
        OnePad pad(kThroughSdl, true, family);
        pad.tell(&tellTriggers);
        pad.tell(&tellPlayerLights);
        pad.tell(&tellMuteLamp);
        CHECK_FALSE(pad.passAt(0));
        CHECK(pad.pad().effects() == 0);
    }
}

TEST_CASE("bridge feedback: what is meant for a pad the bridge does not hold goes nowhere",
          "[sdl-bridge][feedback]") {
    OnePad pad(kThroughSdl, true, HidParser::DualSense);
    constexpr std::uint32_t kNobody = 1000;
    pad.tell([](SDLGamepadBridge& bridge, std::uint32_t) {
        bridge.postRumble(kNobody, 0x4000, 0x2000, 100);
        bridge.postTriggerRumble(kNobody, 0x3000, 0x1000, 50);
        bridge.postLightbar(kNobody, 1, 2, 3);
        tellTriggers(bridge, kNobody);
        tellPlayerLights(bridge, kNobody);
        tellMuteLamp(bridge, kNobody);
    });
    CHECK_FALSE(pad.passAt(0));
    CHECK(pad.throughSdl() == 0);
    CHECK(pad.pad().triggerRumbles() == 0);
    CHECK(pad.pad().leds() == 0);
    CHECK(pad.pad().effects() == 0);
}

TEST_CASE(
    "bridge feedback: an immediate zero rumble on XInput cancels any pending auto-stop expiry",
    "[sdl-bridge][feedback][xinput]") {
    OnePad pad(kThirdOnXInput, /*xinputTakesIt=*/true);
    // Start a timed XInput rumble so xinputRumbleHasExpiry becomes active.
    pad.rumble(0x8000, 0x4000, 500);
    REQUIRE(pad.passAt(0));
    REQUIRE(XInputPads::calls == 1);
    REQUIRE(XInputPads::last[2] == hp::motors(0x8000, 0x4000));

    // Zero rumble bypasses cadence gating, stops motors immediately, and clears
    // the pending XInput auto-stop expiry so nothing remains deferred.
    pad.rumble(0, 0, 0);
    CHECK_FALSE(pad.passAt(4));
    CHECK(XInputPads::calls == 2);
    CHECK(XInputPads::last[2] == 0U);
}

TEST_CASE("bridge feedback: stopMotors zeroes rumble and optionally releases DualSense triggers",
          "[sdl-bridge][feedback][dualsense]") {
    OnePad pad(kThroughSdl, /*xinputTakesIt=*/true, HidParser::DualSense);
    pad.tell(&tellTriggers);
    pad.rumble(0x7000, 0x3000, 200);
    CHECK_FALSE(pad.passAt(0));
    CHECK(pad.pad().effects() == 1);
    CHECK(pad.throughSdl() == 1);

    pad.tell([](SDLGamepadBridge& bridge, std::uint32_t index) {
        bridge.stopMotors(index, /*releaseTriggers=*/true);
        // Out-of-range device index is a safe no-op.
        bridge.stopMotors(1000, /*releaseTriggers=*/true);
    });
    CHECK_FALSE(pad.passAt(20));
    CHECK(pad.pad().effects() == 2);
    CHECK(pad.lastThroughSdl() == 0U);
}
