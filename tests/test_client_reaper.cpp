// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Regression tests for off-GUI ClientReaper teardown and SatelliteClient wake
// socket fast stop (< 10 ms instead of blocking the GUI thread on SO_RCVTIMEO).

#include "Network/ClientReaper.h"
#include "Network/SatelliteClient.h"
#include "Network/WinsockInit.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <memory>

TEST_CASE("ClientReaper retires clients asynchronously without stalling caller", "[net][reaper]") {
    const dish::net::WinsockInit winsock;
    dish::net::ClientReaper reaper;

    // Retiring nullptr is a harmless no-op.
    reaper.retire(nullptr);
    CHECK(reaper.pendingCount() == 0U);

    // Retiring a live connected client returns promptly and drain() joins cleanly.
    auto client = std::make_shared<dish::net::SatelliteClient>();
    REQUIRE(client->openSocket("127.0.0.1", 59876));

    const auto t0 = std::chrono::steady_clock::now();
    reaper.retire(std::move(client));
    const auto retireMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
            .count();
    CHECK(retireMs < 25);

    const auto d0 = std::chrono::steady_clock::now();
    reaper.drain();
    const auto drainMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - d0)
            .count();
    CHECK(reaper.pendingCount() == 0U);
    // Wake socket unblocks rxLoop and heartbeatLoop immediately rather than waiting 500 ms.
    CHECK(drainMs < 400);
}
