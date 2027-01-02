// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Regression tests for off-GUI ClientReaper teardown and SatelliteClient wake
// socket stop (deterministic ownership & completion checks without brittle
// wall-clock limits).

#include "Network/ClientReaper.h"
#include "Network/SatelliteClient.h"
#include "Network/WinsockInit.h"

#include <catch2/catch_test_macros.hpp>

#include <memory>

TEST_CASE("ClientReaper retires clients asynchronously and drains ownership cleanly",
          "[net][reaper]") {
    const dish::net::WinsockInit winsock;
    dish::net::ClientReaper reaper;

    // Retiring nullptr is a harmless no-op.
    reaper.retire(nullptr);
    CHECK(reaper.pendingCount() == 0U);

    // Retiring live connected clients hands off ownership and drain() closes
    // and destroys every client cleanly.
    auto clientA = std::make_shared<dish::net::SatelliteClient>();
    auto clientB = std::make_shared<dish::net::SatelliteClient>();
    REQUIRE(clientA->openSocket("127.0.0.1", 59876));
    REQUIRE(clientB->openSocket("127.0.0.1", 59877));
    const std::weak_ptr<dish::net::SatelliteClient> weakA = clientA;
    const std::weak_ptr<dish::net::SatelliteClient> weakB = clientB;

    reaper.retire(std::move(clientA));
    reaper.retire(std::move(clientB));
    reaper.drain();

    CHECK(reaper.pendingCount() == 0U);
    CHECK(weakA.expired());
    CHECK(weakB.expired());
}
