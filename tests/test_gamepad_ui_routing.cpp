// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Input/GamepadInputProcessor.h"
#include "core/model/Protocol.h"
#include "core/reducer/GamepadOwnershipReducer.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string>
#include <vector>

using dish::input::GamepadInputProcessor;
using dish::reducer::GamepadOwnershipInputs;
using dish::reducer::resolveGamepadOwnership;

TEST_CASE("GamepadInputProcessor zero-leak chords trigger across Pad 2+ without leaking chord "
          "buttons to Satellite (LH-XPLAT-08, DESK-EDGE-06)",
          "[input][chords][routing]") {
    GamepadInputProcessor proc;
    struct SentReport {
        std::string id;
        std::uint16_t buttons = 0U;
        std::uint32_t ext = 0U;
    };
    std::vector<SentReport> sent;
    proc.setReportSender(
        [&sent](const std::string& id, std::uint16_t buttons, std::uint8_t, std::uint8_t,
                std::int16_t, std::int16_t, std::int16_t, std::int16_t,
                std::uint32_t ext) { sent.push_back(SentReport{id, buttons, ext}); });

    const auto pad0 = proc.add("pad-builtin");
    const auto pad1 = proc.add("pad-external");
    REQUIRE(pad0.has_value());
    REQUIRE(pad1.has_value());

    proc.setChordsEnabled(true);

    // Pad 0 sends idle reports while Pad 1 holds Select+Start for 600 ms.
    GamepadInputProcessor::DeviceState idle{};
    GamepadInputProcessor::DeviceState selStart{};
    selStart.wButtons = static_cast<std::uint16_t>(GamepadInputProcessor::Buttons::kBack |
                                                   GamepadInputProcessor::Buttons::kStart);

    proc.publishAt(*pad1, selStart, 1'000'000ULL);
    proc.publishAt(*pad0, idle, 1'100'000ULL);
    CHECK(proc.consumePendingChords() == 0U);

    proc.publishAt(*pad1, selStart, 1'650'000ULL);
    CHECK((proc.consumePendingChords() & GamepadInputProcessor::kChordToggleOverlay) != 0U);

    // Zero leaked Select or Start bits reached Satellite!
    for (const auto& r : sent) {
        if (r.id == "pad-external") {
            CHECK((r.buttons & GamepadInputProcessor::Buttons::kBack) == 0U);
            CHECK((r.buttons & GamepadInputProcessor::Buttons::kStart) == 0U);
        }
    }

    // Release Pad 1, then test Hold Start 800 ms on Pad 1 -> kChordToggleInputMode without leak.
    proc.publishAt(*pad1, idle, 1'700'000ULL);
    sent.clear();
    GamepadInputProcessor::DeviceState holdStart{};
    holdStart.wButtons = GamepadInputProcessor::Buttons::kStart;
    proc.publishAt(*pad1, holdStart, 2'000'000ULL);
    proc.publishAt(*pad0, idle, 2'400'000ULL);
    CHECK(proc.consumePendingChords() == 0U);
    proc.publishAt(*pad1, holdStart, 2'850'000ULL);
    CHECK((proc.consumePendingChords() & GamepadInputProcessor::kChordToggleInputMode) != 0U);
    for (const auto& r : sent) {
        CHECK((r.buttons & GamepadInputProcessor::Buttons::kStart) == 0U);
    }

    // Short Start tap (< 800 ms) still emits Start cleanly on release so games work!
    proc.publishAt(*pad1, idle, 2'900'000ULL);
    sent.clear();
    proc.publishAt(*pad1, holdStart, 3'000'000ULL);
    proc.publishAt(*pad1, idle, 3'100'000ULL);
    bool sawStartTap = false;
    for (const auto& r : sent) {
        if ((r.buttons & GamepadInputProcessor::Buttons::kStart) != 0U) { sawStartTap = true; }
    }
    CHECK(sawStartTap);

    // Instant LB+RB+Select+Start and Select+Y and L5 paddle on Pad 1.
    GamepadInputProcessor::DeviceState guide{};
    guide.wButtons = static_cast<std::uint16_t>(GamepadInputProcessor::Buttons::kBack |
                                                GamepadInputProcessor::Buttons::kY);
    proc.publishAt(*pad1, guide, 4'000'000ULL);
    CHECK((proc.consumePendingChords() & GamepadInputProcessor::kChordSendGuide) != 0U);

    GamepadInputProcessor::DeviceState l5{};
    l5.extButtons = dish::proto::kExtButtonLeftPaddle2;
    proc.publishAt(*pad1, l5, 5'000'000ULL);
    CHECK((proc.consumePendingChords() & GamepadInputProcessor::kChordToggleOverlay) != 0U);
}

TEST_CASE("GamepadInputProcessor pause emits neutral zeroing and blocks report/motion/touchpad "
          "uniformly (LH-XPLAT-06/07)",
          "[input][pause][routing]") {
    GamepadInputProcessor proc;
    int reportCount = 0;
    int neutralCount = 0;
    int motionCount = 0;
    int touchCount = 0;
    proc.setReportSender([&](const std::string&, std::uint16_t buttons, std::uint8_t lt,
                             std::uint8_t rt, std::int16_t lx, std::int16_t ly, std::int16_t rx,
                             std::int16_t ry, std::uint32_t ext) {
        ++reportCount;
        if (buttons == 0U && lt == 0U && rt == 0U && lx == 0 && ly == 0 && rx == 0 && ry == 0 &&
            ext == 0U) {
            ++neutralCount;
        }
    });
    proc.setMotionSender([&](const std::string&, std::int16_t, std::int16_t, std::int16_t,
                             std::int16_t, std::int16_t, std::int16_t,
                             std::uint32_t) { ++motionCount; });
    proc.setTouchpadSender(
        [&](const std::string&, const GamepadInputProcessor::TouchpadSample&) { ++touchCount; });

    const auto idx = proc.add("pad-a");
    REQUIRE(idx.has_value());

    GamepadInputProcessor::DeviceState held{};
    held.wButtons = GamepadInputProcessor::Buttons::kA;
    held.lx = 24000;
    proc.publish(*idx, held);
    CHECK(reportCount == 1);

    // Pause for Desktop Mode or Play Overlay -> immediate neutral report sent.
    proc.setRemoteGamepadPaused(true);
    CHECK(neutralCount == 1);

    const int beforeReports = reportCount;
    held.wButtons = GamepadInputProcessor::Buttons::kB;
    proc.publish(*idx, held);
    CHECK(reportCount == beforeReports);

    // Inspect still sees live wire state for Desktop Virtual Mouse & Handheld UI!
    const auto insp = proc.inspect("pad-a");
    REQUIRE(insp.wire.has_value());
    CHECK(insp.wire->wButtons == GamepadInputProcessor::Buttons::kB);

    GamepadInputProcessor::MotionSample m{};
    m.gyroX = 500;
    CHECK_FALSE(proc.publishMotionAt(*idx, m, 100'000ULL));
    CHECK(motionCount == 0);

    GamepadInputProcessor::TouchpadSample t{};
    t.finger0Active = true;
    proc.publishTouchpad(*idx, t);
    CHECK(touchCount == 0);

    // Unpause -> reports flow again cleanly.
    proc.setRemoteGamepadPaused(false);
    proc.publish(*idx, held);
    CHECK(reportCount == beforeReports + 1);
    CHECK(proc.publishMotionAt(*idx, m, 200'000ULL));
    CHECK(motionCount == 1);
}
