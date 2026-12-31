// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// What the running app hands the Wi-Fi manager for time and for its UDP link. The name lookup has
// its own suite (test_host_lookup.cpp); a scan asks the whole network, so no test starts one.

#include "Network/WifiManagerEffects.h"

#include "InstalledCatalog.h"
#include "Network/SatelliteClient.h"
#include "Network/WinsockInit.h"
#include "RecordingHttpServer.h"

#include <catch2/catch_test_macros.hpp>

#include <QObject>

#include <optional>
#include <utility>

TEST_CASE("wifi effects: a call set for later is made once, and never for an object that is gone",
          "[wifi][effects]") {
    dish::test::ensureApp();
    const auto effects = dish::net::realWifiManagerEffects();
    int madeForTheGone = 0;
    int made = 0;
    std::optional<QObject> gone(std::in_place);
    effects.after(0, &*gone, [&madeForTheGone] { ++madeForTheGone; });
    gone.reset();
    QObject asker;
    effects.after(0, &asker, [&made] { ++made; });
    CHECK(made == 0);

    REQUIRE(dish::test::spinUntilReady([&made] { return made > 0; }));
    CHECK(made == 1);
    CHECK(madeForTheGone == 0);
}

TEST_CASE("wifi effects: a link opens to an address, and to nothing else", "[wifi][effects]") {
    const dish::net::WinsockInit winsock; // as main() has it
    const auto effects = dish::net::realWifiManagerEffects();
    CHECK(effects.openLink("127.0.0.1", 59876) != nullptr);
    CHECK(effects.openLink("study-pc.local", 59876) == nullptr);
}
