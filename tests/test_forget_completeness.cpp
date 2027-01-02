// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Cross-client hardening (X-18): "Forget this PC" must erase EVERY piece of
// per-PC stored state across both Satellite and Moonlight (remembered row +
// MAC/hostname, pairing key / pinned cert, standing bindings, screen grants,
// per-PC and per-game stream settings, touchpad mode pick, emulate overrides,
// Wake-on-LAN state, and cached artwork/offline library files) while leaving
// unrelated PCs untouched.

#include "FakeWifiEffects.h"
#include "InstalledCatalog.h"
#include "IsolatedModel.h"
#include "Models/Models.h"
#include "Models/MoonlightHost.h"
#include "Network/ConnectionStore.h"
#include "Network/MoonlightManager.h"
#include "QSettingsFixture.h"
#include "app/AppModel.h"
#include "composer/AppLibraryCoordinator.h"
#include "composer/AudioVideoSettingsController.h"
#include "composer/ConnectionCoordinator.h"
#include "composer/PowerLifecycleBridge.h"
#include "qml/AppViewModel.h"
#include "qml/ConnectionsViewModel.h"
#include "repository/MoonlightHostRepository.h"
#include "repository/SettingsKeys.h"
#include "source/library/AppArtworkCache.h"
#include "source/store/StreamQuickSettingsStore.h"

#include <catch2/catch_test_macros.hpp>

#include <QBuffer>
#include <QColor>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QSettings>
#include <QString>
#include <QTemporaryDir>

#include <memory>

namespace {

QByteArray tinyPng() {
    QImage img(4, 4, QImage::Format_RGBA8888);
    img.fill(QColor(10, 20, 30));
    QByteArray out;
    QBuffer buf(&out);
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "PNG");
    return out;
}

bool anySettingsKeyMentions(const QSettings& settings, const QString& needle) {
    for (const QString& k : settings.allKeys()) {
        if (k.contains(needle, Qt::CaseInsensitive)) { return true; }
    }
    return false;
}

} // namespace

TEST_CASE("Forget Satellite PC erases all per-PC settings, bindings, overrides, and caches (X-18)",
          "[forget][privacy][x18]") {
    dish::test::ensureApp();
    QTemporaryDir artDir;
    REQUIRE(artDir.isValid());

    dish::test::FakeWifiEffects wifiFx;
    auto model = dish::test::isolatedModel(wifiFx);
    auto avSettings = dish::test::makeSharedSettings();

    // Seed two satellites: pcA (will be forgotten) and pcB (must survive untouched).
    dish::models::DiscoveredServer pcA;
    pcA.machineId = QStringLiteral("sat-forget-a");
    pcA.name = QStringLiteral("Forget Me PC");
    pcA.ip = QStringLiteral("192.0.2.41");
    pcA.hostname = QStringLiteral("forget-a.local");
    pcA.macAddress = QStringLiteral("AA:BB:CC:DD:EE:01");
    const QString idA = pcA.id();

    dish::models::DiscoveredServer pcB;
    pcB.machineId = QStringLiteral("sat-keep-b");
    pcB.name = QStringLiteral("Keep Me PC");
    pcB.ip = QStringLiteral("192.0.2.42");
    pcB.macAddress = QStringLiteral("AA:BB:CC:DD:EE:02");
    const QString idB = pcB.id();

    for (const auto& pc : {pcA, pcB}) {
        model->store()->remember(pc);
        model->store()->setSharedKey(QString(64, QLatin1Char('a')), pc.id());
        model->store()->facade().pins().put(pc.ip, QStringLiteral("pin-") + pc.machineId);
        model->store()->screenGrants().put(pc.id(),
                                           dish::models::RememberedScreenGrant{pc.id(), true, {}});
        model->touchpadModeStore()->setMode(pc.id().toStdString(), "mouse");
        model->typeStore()->setType(pc.id().toStdString(), "sdl:0", 1);
    }

    // Seed per-PC, legacy quick, and per-game stream settings + artwork + offline library cache.
    dish::composer::AudioVideoSettingsController av(
        dish::source::GlobalStreamSettingsStore(avSettings),
        dish::source::PerPcStreamSettingsStore(avSettings),
        dish::source::PerGameStreamSettingsStore(avSettings),
        [](void*) { return dish::screen::DisplayProbeInfo{}; });
    dish::screen::StreamSettingsOverrides ov;
    ov.maxBitrateKbps = 45000;
    av.savePerPcSettings(idA, ov);
    av.savePerGameSettings(idA, QStringLiteral("steam:100"), ov);
    av.savePerPcSettings(idB, ov);
    av.savePerGameSettings(idB, QStringLiteral("steam:200"), ov);
    avSettings->setValue(QStringLiteral("stream_quick_settings/") + idA,
                         QByteArrayLiteral(R"({"maxBitrateKbps":30000})"));

    auto artCache = std::make_shared<dish::source::library::AppArtworkCache>(artDir.path());
    dish::composer::AppLibraryCoordinator lib;
    lib.setOfflineStore(artCache);
    REQUIRE(artCache
                ->storeImageBytes(idA, QStringLiteral("steam:100"), QStringLiteral("cover"),
                                  tinyPng(), QStringLiteral("e1"), QSize(16, 16))
                .has_value());
    REQUIRE(artCache
                ->storeImageBytes(idB, QStringLiteral("steam:200"), QStringLiteral("cover"),
                                  tinyPng(), QStringLiteral("e2"), QSize(16, 16))
                .has_value());
    dish::models::ScreenAppDto app;
    app.id = QStringLiteral("steam:100");
    app.name = QStringLiteral("Game");
    dish::models::ScreenLibraryDto libDto;
    libDto.apps = {app};
    lib.storeSatelliteLibrary(idA, libDto);
    lib.storeSatelliteLibrary(idB, libDto);

    // Forget pcA via the exact same chain AppViewModelWiring runs.
    model->connections()->forgetConnection(idA);
    av.forgetPc(idA);
    model->forgetPerPcState(idA);
    lib.purgeConnection(idA);

    // Zero surviving state for pcA.
    CHECK_FALSE(model->store()->sharedKey(idA).has_value());
    CHECK_FALSE(model->store()->facade().pins().get(pcA.ip).has_value());
    CHECK_FALSE(model->store()->screenGrants().get(idA).has_value());
    CHECK(model->wifi()->macAddressFor(idA).isEmpty());
    CHECK_FALSE(model->touchpadModeStore()->modeFor(idA.toStdString()).has_value());
    CHECK_FALSE(model->typeStore()->typeFor(idA.toStdString(), "sdl:0").has_value());
    CHECK_FALSE(av.perPcSettings(idA, {}).hasOverrides);
    CHECK(av.customizedAppIdsForPc(idA).isEmpty());
    CHECK_FALSE(anySettingsKeyMentions(*avSettings, QStringLiteral("sat-forget-a")));
    CHECK_FALSE(
        artCache
            ->lookupDisk(idA, QStringLiteral("steam:100"), QStringLiteral("cover"), QSize(16, 16))
            .has_value());
    CHECK_FALSE(lib.hasSatelliteLibrary(idA));

    // Unrelated pcB remains completely intact.
    CHECK(model->store()->sharedKey(idB).has_value());
    CHECK(model->store()->facade().pins().get(pcB.ip).has_value());
    CHECK(model->touchpadModeStore()->modeFor(idB.toStdString()) ==
          std::optional<std::string>("mouse"));
    CHECK(av.perPcSettings(idB, {}).hasOverrides);
    CHECK(av.customizedAppIdsForPc(idB).contains(QStringLiteral("steam:200")));
    CHECK(artCache
              ->lookupDisk(idB, QStringLiteral("steam:200"), QStringLiteral("cover"), QSize(16, 16))
              .has_value());
}

TEST_CASE("Forget Moonlight PC erases host, cert, bindings, stream settings, and caches (X-18)",
          "[forget][privacy][moonlight][x18]") {
    dish::test::ensureApp();
    QTemporaryDir artDir;
    REQUIRE(artDir.isValid());

    auto settings = dish::test::makeSharedSettings();
    auto avSettings = dish::test::makeSharedSettings();
    dish::repository::MoonlightHostRepository repo(settings);

    dish::models::MoonlightHost hostA;
    hostA.name = QStringLiteral("Moonlight Forget");
    hostA.ip = QStringLiteral("192.0.2.61");
    hostA.macAddress = QStringLiteral("11:22:33:44:55:61");
    hostA.paired = true;
    const QString idA = hostA.id();

    dish::models::MoonlightHost hostB;
    hostB.name = QStringLiteral("Moonlight Keep");
    hostB.ip = QStringLiteral("192.0.2.62");
    hostB.macAddress = QStringLiteral("11:22:33:44:55:62");
    hostB.paired = true;
    const QString idB = hostB.id();

    for (const auto& h : {hostA, hostB}) {
        repo.rememberHost(h);
        repo.setServerCert(h.id(), QStringLiteral("cert-") + h.ip);
        dish::models::MoonlightBinding b;
        b.slotId = QStringLiteral("sdl:") + h.ip;
        b.hostId = h.id();
        repo.rememberBinding(b);
    }

    dish::net::MoonlightManager ml(settings);
    dish::composer::AudioVideoSettingsController av(
        dish::source::GlobalStreamSettingsStore(avSettings),
        dish::source::PerPcStreamSettingsStore(avSettings),
        dish::source::PerGameStreamSettingsStore(avSettings),
        [](void*) { return dish::screen::DisplayProbeInfo{}; });
    dish::screen::StreamSettingsOverrides ov;
    ov.maxBitrateKbps = 50000;
    av.savePerPcSettings(idA, ov);
    av.savePerGameSettings(idA, QStringLiteral("101"), ov);
    av.savePerPcSettings(idB, ov);

    auto artCache = std::make_shared<dish::source::library::AppArtworkCache>(artDir.path());
    dish::composer::AppLibraryCoordinator lib;
    lib.setOfflineStore(artCache);
    REQUIRE(artCache
                ->storeImageBytes(idA, QStringLiteral("101"), QStringLiteral("cover"), tinyPng(),
                                  QStringLiteral("em1"), QSize(16, 16))
                .has_value());
    lib.storeMoonlightApps(
        idA, {dish::net::MoonlightApp{QStringLiteral("101"), QStringLiteral("Desktop"), false}});

    ml.forgetHost(idA);
    av.forgetPc(idA);
    lib.purgeConnection(idA);

    CHECK_FALSE(ml.rememberedHostInfo(idA).has_value());
    CHECK_FALSE(repo.serverCert(idA).has_value());
    CHECK(ml.bindings().size() == 1);
    CHECK(ml.bindings().first().hostId == idB);
    CHECK_FALSE(av.perPcSettings(idA, {}).hasOverrides);
    CHECK(av.customizedAppIdsForPc(idA).isEmpty());
    CHECK_FALSE(anySettingsKeyMentions(*avSettings, QStringLiteral("192.0.2.61")));
    CHECK_FALSE(
        artCache->lookupDisk(idA, QStringLiteral("101"), QStringLiteral("cover"), QSize(16, 16))
            .has_value());
    CHECK(lib.moonlightApps(idA).isEmpty());

    // Host B survives untouched.
    CHECK(ml.rememberedHostInfo(idB).has_value());
    CHECK(repo.serverCert(idB).has_value());
    CHECK(av.perPcSettings(idB, {}).hasOverrides);
}
