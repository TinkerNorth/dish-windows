// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Which PCs the lists show and what a PC's page gathers, over the real managers:
// the rows are in core and in the maps (test_connection_maps.cpp), the looking up
// is here. No host is contacted: every address is one nobody has (RFC 5737).

#include "qml/ConnectionMaps.h"

#include "Models/Models.h"
#include "Models/MoonlightHost.h"
#include "Network/ConnectionStore.h"
#include "Network/MoonlightManager.h"
#include "SatelliteRun.h"
#include "qml/ConnectionListModel.h"

#include <catch2/catch_test_macros.hpp>

#include <QList>
#include <QSettings>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <memory>

namespace {

using dish::models::ControllerSlot;
using dish::models::DiscoveredServer;
using dish::models::MoonlightHost;
using dish::qml::PcDetailLookupContext;
using dish::test::kPairingKeyHex;
using dish::test::SatelliteRun;

const QString kStudyPc = QStringLiteral("mid:m1");
const QString kStudyAddress = QStringLiteral("192.0.2.10");
const QString kDenAddress = QStringLiteral("192.0.2.20");
const QString kDenHost = QStringLiteral("ml:ip:192.0.2.20");

DiscoveredServer studyPc() {
    DiscoveredServer pc =
        dish::test::satelliteNamed(QStringLiteral("Study PC"), QStringLiteral("m1"), kStudyAddress);
    pc.hostname = QStringLiteral("study.local");
    pc.httpPort = 9444;
    return pc;
}

std::shared_ptr<QSettings> rememberingTheStudyPc() {
    auto settings = SatelliteRun::freshSettings();
    dish::net::ConnectionStore store(
        std::make_unique<QSettings>(settings->fileName(), QSettings::IniFormat));
    store.remember(studyPc());
    store.setSharedKey(kPairingKeyHex, kStudyPc);
    return settings;
}

MoonlightHost hostAt(const QString& name, const QString& ip) {
    MoonlightHost host;
    host.name = name;
    host.ip = ip;
    return host;
}

ControllerSlot slotNamed(const QString& id, const QString& name) {
    ControllerSlot slot;
    slot.id = id;
    slot.name = name;
    return slot;
}

QString text(const QVariantMap& map, const char* key) {
    return map.value(QLatin1String(key)).toString();
}

QStringList each(const QVariantList& items, const char* key) {
    QStringList out;
    for (const QVariant& item : items) { out.append(text(item.toMap(), key)); }
    return out;
}

// A satellite remembered as the study PC, and a Moonlight manager beside it.
class House : public SatelliteRun {
  public:
    House() : SatelliteRun(rememberingTheStudyPc()), moonlight(settings) {}

    PcDetailLookupContext lookup() const {
        PcDetailLookupContext ctx;
        ctx.connections = &rows;
        ctx.wifi = &manager;
        ctx.moonlight = &moonlight;
        return ctx;
    }

    dish::net::MoonlightManager moonlight;
};

} // namespace

TEST_CASE("card assembly: a satellite's page gathers what the store and the bindings know of it",
          "[maps][connections][assembly]") {
    House house;
    auto ctx = house.lookup();
    ControllerSlot bound = slotNamed(QStringLiteral("sdl:0"), QStringLiteral("Xbox pad"));
    bound.boundConnectionId = kStudyPc;
    ctx.slotList = {bound, slotNamed(QStringLiteral("sdl:1"), QStringLiteral("Free pad"))};
    ctx.hostBoundSlotCount = [](const QString& id) { return id == kStudyPc ? 1 : 0; };
    ctx.macAddress = [](const QString&) { return QStringLiteral("AA:BB:CC:DD:EE:FF"); };
    ctx.canWake = [](const QString& id) { return id == kStudyPc; };

    const QVariantMap page = dish::qml::buildPcDetailFor(kStudyPc, ctx);
    CHECK(text(page, "kind") == QStringLiteral("satellite"));
    CHECK(text(page, "label") == QStringLiteral("Study PC"));
    CHECK(text(page, "hostname") == QStringLiteral("study.local"));
    CHECK(page.value(QStringLiteral("httpPort")) == 9444);
    CHECK(page.value(QStringLiteral("remembered")).toBool());
    CHECK(page.value(QStringLiteral("paired")).toBool());
    CHECK(page.value(QStringLiteral("ownSlots")) == 1);
    CHECK(text(page, "macAddress") == QStringLiteral("AA:BB:CC:DD:EE:FF"));
    CHECK(page.value(QStringLiteral("canWake")).toBool());
    CHECK(each(page.value(QStringLiteral("boundControllers")).toList(), "name") ==
          QStringList{QStringLiteral("Xbox pad")});

    CHECK(dish::qml::buildPcDetailFor({}, ctx).isEmpty());
    CHECK(dish::qml::buildPcDetailFor(QStringLiteral("mid:nobody"), ctx).isEmpty());
}

TEST_CASE("card assembly: a PC a scan found has a page before anybody pairs it",
          "[maps][connections][assembly]") {
    House house;
    const auto found = dish::test::satelliteNamed(QStringLiteral("Attic PC"), QStringLiteral("m9"),
                                                  QStringLiteral("192.0.2.90"));
    house.scanSees({found});
    auto ctx = house.lookup();
    ctx.macAddress = [](const QString&) { return QStringLiteral("11:22:33:44:55:66"); };
    ctx.canWake = [](const QString&) { return true; };
    const QVariantMap page = dish::qml::buildPcDetailFor(found.id(), ctx);
    CHECK(text(page, "label") == QStringLiteral("Attic PC"));
    CHECK(text(page, "linkState") == QStringLiteral("found"));
    CHECK_FALSE(page.value(QStringLiteral("remembered")).toBool());
    CHECK(text(page, "macAddress") == QStringLiteral("11:22:33:44:55:66"));
    CHECK(page.value(QStringLiteral("canWake")).toBool());
    CHECK_FALSE(page.value(QStringLiteral("retrying")).toBool());
}

TEST_CASE("card assembly: a Moonlight host's page gathers its session and its bindings",
          "[maps][connections][assembly][moonlight]") {
    House house;
    house.moonlight.addManualHost(kDenAddress, QStringLiteral("Den PC"));
    REQUIRE(house.moonlight.bindSlot(QStringLiteral("sdl:0"), kDenHost,
                                     dish::models::kMoonlightDeviceAuto, false, false, false, false,
                                     false) == dish::moonlight::BindOutcome::Bound);
    auto ctx = house.lookup();
    ctx.slotList = {slotNamed(QStringLiteral("sdl:0"), QStringLiteral("Xbox pad")),
                    slotNamed(QStringLiteral("sdl:1"), QStringLiteral("Free pad"))};

    const QVariantMap plain = dish::qml::buildPcDetailFor(kDenHost, ctx);
    CHECK(text(plain, "kind") == QStringLiteral("moonlight"));
    CHECK(text(plain, "moonlightSessionState") == QStringLiteral("notPaired"));
    CHECK(text(plain, "moonlightTrust") == QStringLiteral("notPaired"));
    CHECK(plain.value(QStringLiteral("remembered")).toBool());
    CHECK(plain.value(QStringLiteral("ownSlots")) == 1);
    CHECK(each(plain.value(QStringLiteral("boundControllers")).toList(), "slotId") ==
          QStringList{QStringLiteral("sdl:0")});
    CHECK_FALSE(plain.value(QStringLiteral("canWake")).toBool());

    ctx.moonlightSessionState = [](const QString&, const QString&) {
        return QStringLiteral("live");
    };
    ctx.moonlightTrust = [](const QString&) { return QStringLiteral("paired"); };
    ctx.moonlightRunningAppName = [](const QString&) { return QStringLiteral("Desktop"); };
    ctx.moonlightRefusalMessage = [](const QString&) { return QStringLiteral("busy"); };
    ctx.webUiUrl = [](const QString& id) { return QStringLiteral("web:") + id; };
    ctx.macAddress = [](const QString&) { return QStringLiteral("AA:BB:CC:DD:EE:FF"); };
    ctx.canWake = [](const QString&) { return true; };
    const QVariantMap asked = dish::qml::buildPcDetailFor(kDenHost, ctx);
    CHECK(text(asked, "moonlightSessionState") == QStringLiteral("live"));
    CHECK(text(asked, "moonlightTrust") == QStringLiteral("paired"));
    CHECK(text(asked, "moonlightRunningApp") == QStringLiteral("Desktop"));
    CHECK(text(asked, "moonlightRefusal") == QStringLiteral("busy"));
    CHECK(text(asked, "webUiUrl") == QStringLiteral("web:") + kDenHost);
    CHECK(text(asked, "macAddress") == QStringLiteral("AA:BB:CC:DD:EE:FF"));
    CHECK(asked.value(QStringLiteral("canWake")).toBool());
}

TEST_CASE("card assembly: a PC with a Satellite and a Moonlight host is one card, for the one that "
          "is paired",
          "[maps][connections][assembly][trust]") {
    House house;
    house.moonlight.applyDiscoverySweep({hostAt(QStringLiteral("Study PC"), kStudyAddress),
                                         hostAt(QStringLiteral("Den PC"), kDenAddress)});
    const QString studyHost = QStringLiteral("ml:ip:") + kStudyAddress;
    const auto cards = [&house] { return dish::qml::buildUnifiedPcCardsFor(house.lookup()); };
    CHECK(each(cards(), "id") == QStringList{kStudyPc, kDenHost});
    const QVariantMap study = cards().front().toMap();
    CHECK(study.value(QStringLiteral("hasMultipleProtocols")).toBool());
    CHECK(study.value(QStringLiteral("alternateHostIds")).toStringList() == QStringList{studyHost});

    // Refused by the Satellite, it is still reached through Moonlight, where it is paired, also
    // while it is switched off.
    house.store.refuseKey(kStudyPc);
    emit house.manager.poolChanged();
    house.moonlight.rememberProvenTrust(studyHost);
    house.moonlight.applyDiscoverySweep({});
    house.moonlight.applyDiscoverySweep({});
    CHECK(each(cards(), "id").contains(studyHost));
    CHECK_FALSE(each(cards(), "id").contains(kStudyPc));

    // A PC that is only found is offered with the found ones, not here.
    house.scanSees({dish::test::satelliteNamed(QStringLiteral("Attic PC"), QStringLiteral("m9"),
                                               QStringLiteral("192.0.2.90"))});
    CHECK_FALSE(each(cards(), "label").contains(QStringLiteral("Attic PC")));
}

TEST_CASE("card assembly: the saved PCs are the paired hosts of either kind",
          "[maps][connections][assembly][moonlight]") {
    House house;
    house.moonlight.applyDiscoverySweep(
        {hostAt(QStringLiteral("Den PC"), kDenAddress), hostAt({}, QStringLiteral("192.0.2.30"))});
    house.moonlight.rememberProvenTrust(kDenHost);
    dish::qml::ConnectionListModel satellites;
    satellites.setRows(house.rows.connections().value());
    QString session;
    const auto saved = [&](bool availableOnly) {
        return dish::qml::buildSavedConnectionCardsFor(
            satellites, &house.moonlight,
            [&session](const QString&, const QString&) { return session; }, availableOnly);
    };
    CHECK(each(saved(false), "pcKey") == QStringList{QStringLiteral("satellite:") + kStudyPc,
                                                     QStringLiteral("moonlight:") + kDenHost});

    // For the next controller, a full host is no choice, and one that is there comes first.
    session = QStringLiteral("remembered");
    CHECK(each(saved(true), "label") == QStringList{"Den PC", "Study PC"});
    session = QStringLiteral("live");
    CHECK(saved(true).size() == 2);
    session = QStringLiteral("busyOther");
    CHECK(saved(false).last().toMap().value(QStringLiteral("serverBusy")).toBool());

    // A satellite without a key is left out even if handed in a list model.
    auto rows = house.rows.connections().value();
    dish::composer::ConnectionRow keyless;
    keyless.id = "mid:keyless";
    keyless.label = "Keyless PC";
    keyless.ip = "192.0.2.99";
    keyless.trust = dish::reducer::SatelliteTrust::NotPaired;
    keyless.remembered = true;
    rows.push_back(keyless);
    satellites.setRows(rows);
    CHECK(each(saved(false), "label") == QStringList{"Study PC", "Den PC"});
}

TEST_CASE("card assembly: built-in handheld bound controllers use localized display names on both "
          "Satellite and Moonlight PC Detail pages (B1)",
          "[maps][connections][assembly][i18n]") {
    House house;
    house.moonlight.applyDiscoverySweep({hostAt(QStringLiteral("Den PC"), kDenAddress)});
    house.moonlight.rememberProvenTrust(kDenHost);

    ControllerSlot deck;
    deck.id = QStringLiteral("sdl:deck");
    deck.name = QStringLiteral("Steam Virtual Gamepad");
    deck.hostBuiltIn = true;
    deck.builtInKind = dish::models::BuiltInPadKind::SteamDeck;
    deck.boundConnectionId = kStudyPc;

    ControllerSlot handheld;
    handheld.id = QStringLiteral("sdl:ally");
    handheld.name = QStringLiteral("Xbox 360 Controller");
    handheld.hostBuiltIn = true;
    handheld.builtInKind = dish::models::BuiltInPadKind::Handheld;

    house.moonlight.bindSlot(handheld.id, kDenHost, dish::models::kMoonlightDeviceAuto, false,
                             false, false, false, false);

    auto ctx = house.lookup();
    ctx.slotList = {deck, handheld};

    const QVariantMap satPage = dish::qml::buildPcDetailFor(kStudyPc, ctx);
    const QVariantList satBound = satPage.value(QStringLiteral("boundControllers")).toList();
    REQUIRE(satBound.size() == 1);
    CHECK(satBound.front().toMap().value(QStringLiteral("name")).toString() ==
          QStringLiteral("This Steam Deck's controls"));

    const QVariantMap mlPage = dish::qml::buildPcDetailFor(kDenHost, ctx);
    const QVariantList mlBound = mlPage.value(QStringLiteral("boundControllers")).toList();
    REQUIRE(mlBound.size() == 1);
    CHECK(mlBound.front().toMap().value(QStringLiteral("name")).toString() ==
          QStringLiteral("This handheld's controls"));
}
