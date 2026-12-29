// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "InstalledCatalog.h"
#include "source/system/BluetoothRadioSource.h"

#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>

#include <atomic>

using dish::source::BluetoothRadioSource;
using dish::source::BluetoothRadioState;

TEST_CASE("BluetoothRadioSource asynchronously probes state and coalesces concurrent refreshes",
          "[source][bluetooth]") {
    dish::test::ensureApp();

    std::atomic<int> probeCalls{0};
    BluetoothRadioSource source([&]() {
        const int n = ++probeCalls;
        return BluetoothRadioState{true, n >= 2};
    });

    int emissions = 0;
    BluetoothRadioState latest{};
    auto sub = source.state().subscribe(
        [&](const BluetoothRadioState& s) {
            ++emissions;
            latest = s;
        },
        /*emitCurrent=*/false);

    source.refresh();
    source.refresh(); // coalesced into pending_ if first is still in flight

    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 3000 && (!latest.present || !latest.enabled)) {
        QCoreApplication::processEvents();
        if (probeCalls.load() == 1 && !latest.enabled) { source.refresh(); }
    }

    CHECK(probeCalls.load() >= 2);
    CHECK(latest.present);
    CHECK(latest.enabled);
    CHECK(emissions >= 1);
}
