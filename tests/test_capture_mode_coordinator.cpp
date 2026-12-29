// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "InstalledCatalog.h"
#include "composer/CaptureModeCoordinator.h"

#include <catch2/catch_test_macros.hpp>

#include <tuple>
#include <vector>

using dish::composer::CaptureModeCoordinator;

TEST_CASE("CaptureModeCoordinator toggles capture gate and filters raw inputs to the armed slot",
          "[composer][capture_mode]") {
    dish::test::ensureApp();

    std::vector<bool> enableCalls;
    CaptureModeCoordinator coord([&](bool enabled) { enableCalls.push_back(enabled); });

    std::vector<std::tuple<QString, int, int, int>> captured;
    QObject::connect(&coord, &CaptureModeCoordinator::rawInputCaptured, &coord,
                     [&](const QString& slotId, int kind, int index, int value) {
                         captured.emplace_back(slotId, kind, index, value);
                     });

    CHECK_FALSE(coord.isCapturing());
    coord.onRawJoystickInput(QStringLiteral("slot-1"), 1, 0, 1);
    CHECK(captured.empty());

    coord.startCapture(QStringLiteral("slot-1"));
    CHECK(coord.isCapturing());
    CHECK(coord.capturingSlotId() == QStringLiteral("slot-1"));
    REQUIRE(enableCalls.size() == 1U);
    CHECK(enableCalls.back() == true);

    // Other devices are ignored; armed slot emits.
    coord.onRawJoystickInput(QStringLiteral("slot-2"), 1, 3, 1);
    CHECK(captured.empty());
    coord.onRawJoystickInput(QStringLiteral("slot-1"), 0, 2, 32000);
    REQUIRE(captured.size() == 1U);
    CHECK(std::get<0>(captured[0]) == QStringLiteral("slot-1"));
    CHECK(std::get<1>(captured[0]) == 0);
    CHECK(std::get<2>(captured[0]) == 2);
    CHECK(std::get<3>(captured[0]) == 32000);

    // Re-pointing switches filter immediately.
    coord.startCapture(QStringLiteral("slot-2"));
    coord.onRawJoystickInput(QStringLiteral("slot-1"), 1, 1, 1);
    CHECK(captured.size() == 1U);
    coord.onRawJoystickInput(QStringLiteral("slot-2"), 1, 4, 1);
    REQUIRE(captured.size() == 2U);
    CHECK(std::get<0>(captured[1]) == QStringLiteral("slot-2"));

    coord.stopCapture();
    CHECK_FALSE(coord.isCapturing());
    CHECK(enableCalls.back() == false);
    coord.onRawJoystickInput(QStringLiteral("slot-2"), 1, 4, 1);
    CHECK(captured.size() == 2U);
}
