// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "repository/RememberedSatelliteRepository.h"

#include "QSettingsFixture.h"
#include "RepositoryContract.h"
#include "repository/SettingsKeys.h"

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QString>

using dish::models::RememberedWifi;
using dish::repository::RememberedSatelliteRepository;
using dish::test::makeSharedSettings;
namespace keys = dish::repository::keys;

namespace {
RememberedWifi sat(const QString& id, const QString& name = QStringLiteral("Box"),
                   const QString& ip = QStringLiteral("10.0.0.1")) {
    RememberedWifi r;
    r.id = id;
    r.name = name;
    r.ip = ip;
    r.udpPort = 9876;
    r.pairPort = 9443;
    r.httpPort = 9443;
    return r;
}
} // namespace

TEST_CASE("RememberedSatelliteRepository satisfies the repository contract", "[repository][rem]") {
    dish::test::runRepositoryContract<QString, RememberedWifi>(
        [] { return std::make_unique<RememberedSatelliteRepository>(makeSharedSettings()); },
        [](int i) { return QStringLiteral("satellite:mid:%1").arg(i); },
        [](const QString& k) { return sat(k, QStringLiteral("name-") + k); });
}

TEST_CASE("put then get round-trips by id", "[rem]") {
    RememberedSatelliteRepository repo(makeSharedSettings());
    repo.put(sat("satellite:mid:abc", "Den"));
    const auto got = repo.get("satellite:mid:abc");
    REQUIRE(got.has_value());
    CHECK(got->name == QStringLiteral("Den"));
}

TEST_CASE("entries survive into a fresh repo over the same store", "[rem]") {
    auto store = makeSharedSettings();
    RememberedSatelliteRepository(store).put(sat("satellite:mid:abc"));
    const auto got = RememberedSatelliteRepository(store).get("satellite:mid:abc");
    REQUIRE(got.has_value());
    CHECK(got->name == QStringLiteral("Box"));
}

TEST_CASE("corrupt JSON falls back to empty without crashing", "[rem]") {
    auto store = makeSharedSettings();
    store->setValue(QLatin1String(keys::kSatelliteListKey), "{not valid json");
    RememberedSatelliteRepository repo(store);
    CHECK(repo.all().empty());
    CHECK_FALSE(repo.get("anything").has_value());
}

TEST_CASE("a non-array JSON blob also falls back to empty", "[rem]") {
    auto store = makeSharedSettings();
    store->setValue(QLatin1String(keys::kSatelliteListKey), "{\"id\":\"x\"}");
    RememberedSatelliteRepository repo(store);
    CHECK(repo.all().empty());
}

TEST_CASE("hostname round-trips through repository and legacy JSON without hostname still loads",
          "[rem]") {
    auto store = makeSharedSettings();
    RememberedWifi manual = sat("wifi:100.64.0.10:9900", "Tailscale PC", "100.64.0.10");
    manual.udpPort = 9900;
    manual.hostname = QStringLiteral("desk-pc.ts.net");
    RememberedSatelliteRepository(store).put(manual);

    const auto reloaded = RememberedSatelliteRepository(store).get(manual.id);
    REQUIRE(reloaded.has_value());
    CHECK(reloaded->hostname == QStringLiteral("desk-pc.ts.net"));
    CHECK(reloaded->udpPort == 9900);

    // Pre-hostname persisted array entries still load cleanly with an empty hostname.
    auto legacyStore = makeSharedSettings();
    legacyStore->setValue(
        QLatin1String(keys::kSatelliteListKey),
        QByteArray(
            R"([{"id":"mid:legacy","name":"Old Box","ip":"10.0.0.5","udpPort":9876,"pairPort":9443,"httpPort":9443,"machineId":"legacy"}])"));
    const auto legacyRow = RememberedSatelliteRepository(legacyStore).get("mid:legacy");
    REQUIRE(legacyRow.has_value());
    CHECK(legacyRow->ip == QStringLiteral("10.0.0.5"));
    CHECK(legacyRow->hostname.isEmpty());
}
