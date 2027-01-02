// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// A satellite is keyed on DiscoveredServer::id(): "mid:<machineId>" when the
// beacon carries one, else the legacy "wifi:<ip>:<udpPort>".

#include "repository/ConnectionStore.h"

#include "QSettingsFixture.h"

#include <catch2/catch_test_macros.hpp>

#include <QString>

using dish::models::DiscoveredServer;
using dish::repository::ConnectionStore;
using dish::repository::RepointStatus;
using dish::test::makeSharedSettings;

namespace {

DiscoveredServer server(const QString& machineId, const QString& ip,
                        const QString& name = QStringLiteral("Pc"), int udpPort = 9876,
                        int pairPort = 9443, int httpPort = 9443) {
    DiscoveredServer s;
    s.machineId = machineId;
    s.ip = ip;
    s.name = name;
    s.udpPort = udpPort;
    s.pairPort = pairPort;
    s.httpPort = httpPort;
    return s;
}

QString midId(const QString& machineId) { return QStringLiteral("mid:") + machineId; }
QString legacyId(const QString& ip, int udpPort = 9876) {
    return QStringLiteral("wifi:%1:%2").arg(ip).arg(udpPort);
}

const QString kKeyAA = QString(64, QLatin1Char('a'));
const QString kKeyBB = QString(64, QLatin1Char('b'));

} // namespace

TEST_CASE("same machine at a new IP stays one row under the stable id", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    store.rememberSatellite(server("m1", "10.0.0.99"));
    const auto rows = store.remembered();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].id == midId("m1"));
    CHECK(rows[0].ip == QStringLiteral("10.0.0.99"));
}

TEST_CASE("two different machines stay two rows", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    store.rememberSatellite(server("m2", "10.0.0.5"));
    CHECK(store.remembered().size() == 2);
}

TEST_CASE("the pairing key is keyed on the stable id and dies with forget", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    store.setSatelliteSharedKey(midId("m1"), kKeyAA);
    store.forgetSatellite(midId("m1"));
    CHECK_FALSE(store.satelliteSharedKey(midId("m1")).has_value());
    CHECK(store.remembered().isEmpty());
}

TEST_CASE("an identity upgrade migrates the legacy row's key without a re-pair", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("", "10.0.0.5")); // legacy row, no machineId
    store.setSatelliteSharedKey(legacyId("10.0.0.5"), kKeyAA);
    store.rememberSatellite(server("m1", "10.0.0.5")); // same box, now with a machineId
    const auto rows = store.remembered();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].id == midId("m1"));
    CHECK(store.satelliteSharedKey(midId("m1")) == kKeyAA);
    CHECK_FALSE(store.satelliteSharedKey(legacyId("10.0.0.5")).has_value());
}

TEST_CASE("an identity upgrade keeps the stable row's own key and purges the legacy", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("", "10.0.0.5"));
    store.setSatelliteSharedKey(legacyId("10.0.0.5"), kKeyBB);
    store.setSatelliteSharedKey(midId("m1"), kKeyAA); // stable row already has its own key
    store.rememberSatellite(server("m1", "10.0.0.5"));
    CHECK(store.satelliteSharedKey(midId("m1")) == kKeyAA);
    CHECK_FALSE(store.satelliteSharedKey(legacyId("10.0.0.5")).has_value());
}

TEST_CASE("a beacon without a machineId refreshes a known stable row, no ghost", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5", QStringLiteral("Old")));
    store.rememberSatellite(server("", "10.0.0.5", QStringLiteral("New")));
    const auto rows = store.remembered();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].id == midId("m1"));
    CHECK(rows[0].name == QStringLiteral("New"));
}

TEST_CASE("a scan re-points a remembered satellite at its current address", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    store.refreshFromDiscovery({server("m1", "10.0.0.99")});
    const auto rows = store.remembered();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].id == midId("m1"));
    CHECK(rows[0].ip == QStringLiteral("10.0.0.99"));
}

TEST_CASE("a scan refreshes the name and ports alongside the address", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5", QStringLiteral("Old")));
    store.refreshFromDiscovery(
        {server("m1", "10.0.0.5", QStringLiteral("Renamed"), 9876, 9444, 9445)});
    const auto rows = store.remembered();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].name == QStringLiteral("Renamed"));
    CHECK(rows[0].pairPort == 9444);
    CHECK(rows[0].httpPort == 9445);
}

TEST_CASE("a scan never adds an un-remembered satellite", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    store.refreshFromDiscovery({server("m2", "10.0.0.6")});
    const auto rows = store.remembered();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].id == midId("m1"));
}

TEST_CASE("a beacon without a machineId never re-points a row", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    store.refreshFromDiscovery({server("", "10.0.0.99")});
    const auto rows = store.remembered();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].ip == QStringLiteral("10.0.0.5"));
}

TEST_CASE("a scan upgrades a legacy row to a stable id and carries the key", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("", "10.0.0.5")); // legacy
    store.setSatelliteSharedKey(legacyId("10.0.0.5"), kKeyAA);
    store.refreshFromDiscovery({server("m1", "10.0.0.5")});
    const auto rows = store.remembered();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].id == midId("m1"));
    CHECK(store.satelliteSharedKey(midId("m1")) == kKeyAA);
    CHECK_FALSE(store.satelliteSharedKey(legacyId("10.0.0.5")).has_value());
}

TEST_CASE("a scan refreshes only the rows it saw", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    store.rememberSatellite(server("m2", "10.0.0.6"));
    store.refreshFromDiscovery({server("m1", "10.0.0.99")});
    const auto rows = store.remembered();
    REQUIRE(rows.size() == 2);
    QString m1Ip, m2Ip;
    for (const auto& r : rows) {
        if (r.id == midId("m1")) { m1Ip = r.ip; }
        if (r.id == midId("m2")) { m2Ip = r.ip; }
    }
    CHECK(m1Ip == QStringLiteral("10.0.0.99"));
    CHECK(m2Ip == QStringLiteral("10.0.0.6"));
}

TEST_CASE("an unchanged scan leaves the row identical", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    const auto before = store.remembered();
    store.refreshFromDiscovery({server("m1", "10.0.0.5")});
    const auto after = store.remembered();
    REQUIRE(before.size() == 1);
    REQUIRE(after.size() == 1);
    CHECK(before[0] == after[0]);
}

// The pin is keyed by IP, so an address change has to migrate it.

TEST_CASE("a beacon without a machineId brings a known satellite's new hostname", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    auto beacon = server("", "10.0.0.5");
    beacon.hostname = QStringLiteral("den-pc.local");
    store.rememberSatellite(beacon);
    store.rememberSatellite(beacon);
    REQUIRE(store.remembered().size() == 1);
    CHECK(store.remembered().front().hostname == QStringLiteral("den-pc.local"));
}

TEST_CASE("two satellites on one address are two while their ports differ", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("", "10.0.0.5", "Old", 9900));
    store.rememberSatellite(server("m1", "10.0.0.5", "New", 9876));
    store.rememberSatellite(server("", "10.0.0.5", "Third", 9901));
    CHECK(store.remembered().size() == 3);
    store.refreshFromDiscovery({server("m2", "10.0.0.5", "Fourth", 9902)});
    CHECK(store.remembered().size() == 3);
}

TEST_CASE("the cert pin follows the box to a new address", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    store.pins().pin("10.0.0.5", "fp-original");
    store.refreshFromDiscovery({server("m1", "10.0.0.99")});
    CHECK(store.pins().pinnedFingerprint("10.0.0.99") == QStringLiteral("fp-original"));
    CHECK_FALSE(store.pins().pinnedFingerprint("10.0.0.5").has_value());
}

TEST_CASE("a pin already trusted at the new address refuses the move and preserves both pins",
          "[cstore][security]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    store.pins().pin("10.0.0.5", "fp-old-box");
    store.pins().pin("10.0.0.99", "fp-new-box");
    store.refreshFromDiscovery({server("m1", "10.0.0.99")});
    CHECK(store.pins().pinnedFingerprint("10.0.0.99") == QStringLiteral("fp-new-box"));
    CHECK(store.pins().pinnedFingerprint("10.0.0.5") == QStringLiteral("fp-old-box"));
    const auto rows = store.remembered();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].ip == QStringLiteral("10.0.0.5"));
}

TEST_CASE("a box moves to an address whose pin is its own already", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    store.pins().pin("10.0.0.5", "fp-a");
    store.pins().pin("10.0.0.6", "fp-a");
    CHECK(store.repointRememberedAddress(midId("m1"), "10.0.0.6").ok());
    CHECK(store.pins().pinnedFingerprint("10.0.0.6") == QStringLiteral("fp-a"));
    CHECK_FALSE(store.pins().pinnedFingerprint("10.0.0.5").has_value());
}

TEST_CASE("an unchanged address leaves the pin alone", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    store.pins().pin("10.0.0.5", "fp-original");
    store.refreshFromDiscovery({server("m1", "10.0.0.5")});
    CHECK(store.pins().pinnedFingerprint("10.0.0.5") == QStringLiteral("fp-original"));
}

TEST_CASE("remembering a session at a new address migrates the pin", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    store.pins().pin("10.0.0.5", "fp-original");
    store.rememberSatellite(server("m1", "10.0.0.42"));
    CHECK(store.pins().pinnedFingerprint("10.0.0.42") == QStringLiteral("fp-original"));
    CHECK_FALSE(store.pins().pinnedFingerprint("10.0.0.5").has_value());
}

TEST_CASE("forget drops the cert pin with the row and the key", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    store.setSatelliteSharedKey(midId("m1"), kKeyAA);
    store.pins().pin("10.0.0.5", "fp-original");
    store.forgetSatellite(midId("m1"));
    CHECK_FALSE(store.pins().pinnedFingerprint("10.0.0.5").has_value());
    CHECK_FALSE(store.satelliteSharedKey(midId("m1")).has_value());
    CHECK(store.remembered().isEmpty());
}

TEST_CASE("forget of an unknown id leaves other pins alone", "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    store.pins().pin("10.0.0.5", "fp-original");
    store.forgetSatellite(midId("other"));
    CHECK(store.pins().pinnedFingerprint("10.0.0.5") == QStringLiteral("fp-original"));
    CHECK(store.remembered().size() == 1);
}

TEST_CASE("persisted hostname survives discovery refresh and legacy machineId upgrade",
          "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    DiscoveredServer manual = server("", "100.64.0.10", QStringLiteral("Desk"));
    manual.hostname = QStringLiteral("desk-pc.ts.net");
    store.rememberSatellite(manual);
    store.setSatelliteSharedKey(legacyId("100.64.0.10"), kKeyAA);

    // Discovery later provides a machineId without a DNS hostname: keep the stored hostname.
    store.refreshFromDiscovery({server("m1", "100.64.0.10", QStringLiteral("Desk"))});
    const auto upgraded = store.remembered();
    REQUIRE(upgraded.size() == 1);
    CHECK(upgraded[0].id == midId("m1"));
    CHECK(upgraded[0].hostname == QStringLiteral("desk-pc.ts.net"));
    CHECK(store.satelliteSharedKey(midId("m1")) == kKeyAA);

    // Subsequent beacon refresh with a new IP also preserves the hostname.
    store.refreshFromDiscovery({server("m1", "100.64.0.22", QStringLiteral("Desk"))});
    const auto moved = store.remembered();
    REQUIRE(moved.size() == 1);
    CHECK(moved[0].ip == QStringLiteral("100.64.0.22"));
    CHECK(moved[0].hostname == QStringLiteral("desk-pc.ts.net"));
}

TEST_CASE("repointRememberedAddress migrates IP, pin, and legacy key without clobbering peers",
          "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    DiscoveredServer manual = server("", "100.64.0.10", QStringLiteral("Desk"), 9900);
    manual.hostname = QStringLiteral("desk-pc.ts.net");
    store.rememberSatellite(manual);
    store.setSatelliteSharedKey(legacyId("100.64.0.10", 9900), kKeyAA);
    store.pins().pin("100.64.0.10", "fp-desk");

    const auto moved = store.repointRememberedAddress(legacyId("100.64.0.10", 9900), "100.64.0.22");
    REQUIRE(moved.ok());
    CHECK(moved.status == RepointStatus::Updated);
    REQUIRE(moved.row.has_value());
    CHECK(moved.row->id == legacyId("100.64.0.22", 9900));
    CHECK(moved.row->ip == QStringLiteral("100.64.0.22"));
    CHECK(moved.row->hostname == QStringLiteral("desk-pc.ts.net"));
    CHECK(store.remembered().size() == 1);
    CHECK(store.satelliteSharedKey(legacyId("100.64.0.22", 9900)) == kKeyAA);
    CHECK_FALSE(store.satelliteSharedKey(legacyId("100.64.0.10", 9900)).has_value());
    CHECK(store.pins().pinnedFingerprint("100.64.0.22") == QStringLiteral("fp-desk"));
    CHECK_FALSE(store.pins().pinnedFingerprint("100.64.0.10").has_value());

    // Refuse to overwrite an existing unrelated remembered host on collision.
    store.rememberSatellite(server("", "100.64.0.30", QStringLiteral("Other"), 9900));
    const auto collided =
        store.repointRememberedAddress(legacyId("100.64.0.22", 9900), "100.64.0.30");
    CHECK_FALSE(collided.ok());
    CHECK(collided.status == RepointStatus::RowCollision);
    CHECK_FALSE(collided.row.has_value());
    CHECK(store.remembered().size() == 2);
}

TEST_CASE("a satellite that refused this device still has when its id changes", "[cstore][trust]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("", "10.0.0.5"));
    store.refuseSatelliteSharedKey(legacyId("10.0.0.5"));

    REQUIRE(store.repointRememberedAddress(legacyId("10.0.0.5"), "10.0.0.6").ok());
    CHECK_FALSE(store.isSatelliteSharedKeyRefused(legacyId("10.0.0.5")));
    CHECK(store.isSatelliteSharedKeyRefused(legacyId("10.0.0.6")));

    store.rememberSatellite(server("m1", "10.0.0.6")); // the same box, now with a machineId
    CHECK(store.isSatelliteSharedKeyRefused(midId("m1")));

    store.forgetSatellite(midId("m1"));
    CHECK_FALSE(store.isSatelliteSharedKeyRefused(midId("m1")));
}

TEST_CASE("repointRememberedAddress changes nothing for a satellite nobody knows, or that stays",
          "[cstore]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5"));
    CHECK(store.repointRememberedAddress(midId("m2"), "10.0.0.6").status ==
          RepointStatus::NotFound);
    CHECK(store.repointRememberedAddress(midId("m1"), "").status == RepointStatus::NotFound);
    CHECK(store.repointRememberedAddress(midId("m2"), "10.0.0.6", "", 0, 0, 0).status ==
          RepointStatus::NotFound);
    CHECK(store.repointRememberedAddress(midId("m1"), "", "", 0, 0, 0).status ==
          RepointStatus::NotFound);
    const auto same = store.repointRememberedAddress(midId("m1"), "10.0.0.5");
    CHECK(same.status == RepointStatus::Unchanged);
    REQUIRE(same.row.has_value());
    CHECK(same.row->ip == QStringLiteral("10.0.0.5"));
}

TEST_CASE("repointRememberedAddress refuses IP collision with a different trusted pin",
          "[cstore][security]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "100.64.0.10", QStringLiteral("Host A")));
    store.rememberSatellite(server("m2", "100.64.0.99", QStringLiteral("Host B")));
    store.setSatelliteSharedKey(midId("m1"), kKeyAA);
    store.setSatelliteSharedKey(midId("m2"), kKeyBB);
    store.pins().pin("100.64.0.10", "fp-host-a");
    store.pins().pin("100.64.0.99", "fp-host-b");

    const auto res = store.repointRememberedAddress(midId("m1"), "100.64.0.99");
    CHECK_FALSE(res.ok());
    CHECK(res.status == RepointStatus::PinConflict);
    CHECK_FALSE(res.row.has_value());
    CHECK(store.pins().pinnedFingerprint("100.64.0.10") == QStringLiteral("fp-host-a"));
    CHECK(store.pins().pinnedFingerprint("100.64.0.99") == QStringLiteral("fp-host-b"));

    QString m1Ip;
    for (const auto& r : store.remembered()) {
        if (r.id == midId("m1")) { m1Ip = r.ip; }
    }
    CHECK(m1Ip == QStringLiteral("100.64.0.10"));
}

TEST_CASE("shared-IP sibling pin survives repoint and forget of one sibling",
          "[cstore][security]") {
    ConnectionStore store(makeSharedSettings());
    store.rememberSatellite(server("m1", "10.0.0.5", QStringLiteral("First"), 9876));
    store.rememberSatellite(server("m2", "10.0.0.5", QStringLiteral("Second"), 9900));
    store.pins().pin("10.0.0.5", "fp-shared");

    // Moving m1 off 10.0.0.5 migrates the pin to 10.0.0.42 while keeping 10.0.0.5 for m2.
    const auto moved = store.repointRememberedAddress(midId("m1"), "10.0.0.42");
    REQUIRE(moved.ok());
    CHECK(store.pins().pinnedFingerprint("10.0.0.42") == QStringLiteral("fp-shared"));
    CHECK(store.pins().pinnedFingerprint("10.0.0.5") == QStringLiteral("fp-shared"));

    // Forgetting one of two siblings still sharing 10.0.0.5 keeps the pin until the last goes.
    store.rememberSatellite(server("m3", "10.0.0.5", QStringLiteral("Third"), 9901));
    store.forgetSatellite(midId("m2"));
    CHECK(store.pins().pinnedFingerprint("10.0.0.5") == QStringLiteral("fp-shared"));

    store.forgetSatellite(midId("m3"));
    CHECK_FALSE(store.pins().pinnedFingerprint("10.0.0.5").has_value());
}

TEST_CASE("repointRememberedAddress updates hostname and custom HTTP/pair/UDP ports safely",
          "[cstore][security]") {
    ConnectionStore store(makeSharedSettings());
    DiscoveredServer manual = server("", "100.64.0.10", QStringLiteral("Desk"), 9876);
    manual.hostname = QStringLiteral("old-desk.ts.net");
    store.rememberSatellite(manual);
    store.setSatelliteSharedKey(legacyId("100.64.0.10", 9876), kKeyAA);
    store.pins().pin("100.64.0.10", "fp-desk");

    // 6-arg edit: update IP, hostname, HTTP/pair ports, and custom UDP port.
    const auto edited =
        store.repointRememberedAddress(legacyId("100.64.0.10", 9876), QStringLiteral("100.64.0.25"),
                                       QStringLiteral("new-desk.ts.net"), 9445, 9445, 9910);
    REQUIRE(edited.ok());
    CHECK(edited.status == RepointStatus::Updated);
    REQUIRE(edited.row.has_value());
    CHECK(edited.row->id == legacyId("100.64.0.25", 9910));
    CHECK(edited.row->ip == QStringLiteral("100.64.0.25"));
    CHECK(edited.row->hostname == QStringLiteral("new-desk.ts.net"));
    CHECK(edited.row->httpPort == 9445);
    CHECK(edited.row->pairPort == 9445);
    CHECK(edited.row->udpPort == 9910);
    CHECK(store.satelliteSharedKey(legacyId("100.64.0.25", 9910)) == kKeyAA);
    CHECK_FALSE(store.satelliteSharedKey(legacyId("100.64.0.10", 9876)).has_value());
    CHECK(store.pins().pinnedFingerprint("100.64.0.25") == QStringLiteral("fp-desk"));
    CHECK_FALSE(store.pins().pinnedFingerprint("100.64.0.10").has_value());

    // Machine-id row keeps its stable id when editing IP/hostname/ports.
    store.rememberSatellite(server("m-edit", "10.0.0.10", QStringLiteral("Rig"), 9876));
    store.setSatelliteSharedKey(midId("m-edit"), kKeyBB);
    store.pins().pin("10.0.0.10", "fp-rig");
    const auto editedMid =
        store.repointRememberedAddress(midId("m-edit"), QStringLiteral("10.0.0.11"),
                                       QStringLiteral("rig.local"), 9444, 9444, 9920);
    REQUIRE(editedMid.ok());
    REQUIRE(editedMid.row.has_value());
    CHECK(editedMid.row->id == midId("m-edit"));
    CHECK(editedMid.row->ip == QStringLiteral("10.0.0.11"));
    CHECK(editedMid.row->hostname == QStringLiteral("rig.local"));
    CHECK(editedMid.row->httpPort == 9444);
    CHECK(editedMid.row->udpPort == 9920);
    CHECK(store.pins().pinnedFingerprint("10.0.0.11") == QStringLiteral("fp-rig"));
    CHECK_FALSE(store.pins().pinnedFingerprint("10.0.0.10").has_value());

    // Refuse moving m-edit onto 100.64.0.25 because another TLS pin owns that IP.
    const auto conflict =
        store.repointRememberedAddress(midId("m-edit"), QStringLiteral("100.64.0.25"),
                                       QStringLiteral("new-desk.ts.net"), 9445, 9445, 9920);
    CHECK_FALSE(conflict.ok());
    CHECK(conflict.status == RepointStatus::PinConflict);
    CHECK(store.pins().pinnedFingerprint("10.0.0.11") == QStringLiteral("fp-rig"));
    CHECK(store.pins().pinnedFingerprint("100.64.0.25") == QStringLiteral("fp-desk"));
}

TEST_CASE("macAddress is persisted, preserved across refreshes, and inherited across legacy "
          "upgrades",
          "[cstore][wol]") {
    const auto settings = makeSharedSettings();
    {
        ConnectionStore store(settings);
        auto legacy = server("", "10.0.0.5", QStringLiteral("Desk"));
        legacy.macAddress = QStringLiteral("AA:BB:CC:DD:EE:FF");
        store.rememberSatellite(legacy);
        REQUIRE(store.remembered().size() == 1);
        CHECK(store.remembered()[0].macAddress == QStringLiteral("AA:BB:CC:DD:EE:FF"));

        // Upgrading to a machineId row without a MAC inherits the legacy row's MAC.
        store.rememberSatellite(server("m1", "10.0.0.5", QStringLiteral("Desk")));
        REQUIRE(store.remembered().size() == 1);
        CHECK(store.remembered()[0].id == midId("m1"));
        CHECK(store.remembered()[0].macAddress == QStringLiteral("AA:BB:CC:DD:EE:FF"));

        // A later beacon without machineId or MAC refreshes name without wiping MAC.
        store.rememberSatellite(server("", "10.0.0.5", QStringLiteral("Desk Renamed")));
        REQUIRE(store.remembered().size() == 1);
        CHECK(store.remembered()[0].name == QStringLiteral("Desk Renamed"));
        CHECK(store.remembered()[0].macAddress == QStringLiteral("AA:BB:CC:DD:EE:FF"));

        // A scan with a newer MAC updates the stored row.
        auto updated = server("m1", "10.0.0.5", QStringLiteral("Desk Renamed"));
        updated.macAddress = QStringLiteral("11:22:33:44:55:66");
        store.refreshFromDiscovery({updated});
        REQUIRE(store.remembered().size() == 1);
        CHECK(store.remembered()[0].macAddress == QStringLiteral("11:22:33:44:55:66"));
    }

    // Reopening from the same QSettings keeps the MAC address across restart.
    ConnectionStore reopened(settings);
    REQUIRE(reopened.remembered().size() == 1);
    CHECK(reopened.remembered()[0].macAddress == QStringLiteral("11:22:33:44:55:66"));
}
