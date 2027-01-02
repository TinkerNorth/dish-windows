// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// A PC's name has the time one request has to become an address. Time here is
// virtual; the one lookup Windows really does is for this PC itself.

#include "source/net/HostLookup.h"

#include "FakeWifiEffects.h"
#include "InstalledCatalog.h"
#include "MoonlightFakeHost.h"
#include "Network/MoonlightManager.h"
#include "Network/WifiManagerEffects.h"
#include "QSettingsFixture.h"
#include "RecordingHttpServer.h"

#include <catch2/catch_test_macros.hpp>

#include <QObject>
#include <QString>
#include <QStringList>

#include <optional>
#include <vector>

using dish::net::kLookupMs;
using dish::net::MoonlightManager;
using dish::test::spinUntilReady;

namespace {

const QString kName = QStringLiteral("study-pc");
const QStringList kFound{QStringLiteral("192.168.1.20")};

// A lookup on virtual time, whose resolver answers when the case says so.
struct SlowLookup {
    dish::test::FakeWifiEffects windows;
    QObject asker;
    std::vector<QStringList> answers;

    void start() {
        const dish::net::WifiManagerEffects effects = windows.effects();
        const auto lookUp = dish::net::withinBudget(effects.resolveHost, effects.after);
        lookUp(kName, &asker, [this](const QStringList& found) { answers.push_back(found); });
    }
};

} // namespace

TEST_CASE("host lookup: an answer that comes in time is the only one", "[net][lookup][budget]") {
    SlowLookup lookup;
    lookup.start();
    CHECK(lookup.windows.lastResolvedHost() == kName);
    lookup.windows.advance(kLookupMs - 1);
    CHECK(lookup.answers.empty());

    lookup.windows.finishResolves(kFound);
    CHECK(lookup.answers == std::vector<QStringList>{kFound});
    lookup.windows.advance(kLookupMs);
    CHECK(lookup.answers.size() == 1);
}

TEST_CASE("host lookup: a name still being looked for when its time is up has no address",
          "[net][lookup][budget]") {
    SlowLookup lookup;
    lookup.start();
    lookup.windows.advance(kLookupMs);
    CHECK(lookup.answers == std::vector<QStringList>{QStringList{}});

    lookup.windows.finishResolves(kFound);
    CHECK(lookup.answers.size() == 1);
}

TEST_CASE("host lookup: a satellite's name is looked up by Windows", "[net][lookup]") {
    dish::test::ensureApp();
    QObject asker;
    std::optional<QStringList> found;
    dish::net::realWifiManagerEffects().resolveHost(
        QStringLiteral("localhost"), &asker,
        [&found](const QStringList& addresses) { found = addresses; });
    CHECK_FALSE(found.has_value());
    REQUIRE(spinUntilReady([&found] { return found.has_value(); }));
    CHECK(found->contains(QStringLiteral("127.0.0.1")));
}

TEST_CASE("host lookup: a Moonlight host's name is looked up by Windows",
          "[net][lookup][moonlight]") {
    dish::test::ensureApp();
    dish::test::MoonlightFakeHost host(QStringLiteral("1234"));
    REQUIRE(host.listening());
    host.answerWith(QStringLiteral("/serverinfo"), 200,
                    "<root status_code=\"200\"><hostname>Study PC</hostname></root>");
    MoonlightManager manager(dish::test::makeSharedSettings());
    std::optional<MoonlightManager::CustomMoonlightResult> added;
    manager.probeCustomHost(
        QStringLiteral("localhost:%1").arg(host.port()), QString(),
        [&added](const MoonlightManager::CustomMoonlightResult& result) { added = result; });
    REQUIRE(spinUntilReady([&added] { return added.has_value(); }));
    CHECK(added->ok);
    CHECK(added->hostLabel == QStringLiteral("Study PC"));
}
