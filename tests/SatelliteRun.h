// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// One run of Dish as far as its satellites go: the store, the manager, the hub
// and the rows, wired as AppModel wires them, over a scripted REST API and
// virtual time. The settings outlive the run, so a second one is a restart.

#pragma once

#include "FakeSatelliteRest.h"
#include "FakeWifiEffects.h"
#include "InstalledCatalog.h"
#include "Models/Models.h"
#include "Network/ConnectionHub.h"
#include "Network/ConnectionStore.h"
#include "Network/HTTPClient.h"
#include "Network/WifiConnectionManager.h"
#include "QSettingsFixture.h"
#include "RecordingHttpServer.h"
#include "composer/ConnectionCoordinator.h"

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QList>
#include <QSettings>
#include <QString>

#include <memory>
#include <utility>

namespace dish::test {

inline const QString kSessionsRoute = QStringLiteral("/api/connections");
inline const QString kPairRoute = QStringLiteral("/api/pair");
inline const QByteArray kSessionGrant = R"({"connectionId":"conn_1","token":"00000001",)"
                                        R"("sessionSalt":"0102030405060708","epoch":1})";
inline const QString kPairingKeyHex = QString(64, QLatin1Char('1'));

inline models::DiscoveredServer satelliteNamed(const QString& name, const QString& machineId,
                                               const QString& ip) {
    models::DiscoveredServer pc;
    pc.name = name;
    pc.machineId = machineId;
    pc.ip = ip;
    return pc;
}

class SatelliteRun {
  public:
    explicit SatelliteRun(std::shared_ptr<QSettings> kept = freshSettings())
        : settings(std::move(kept)),
          store(std::make_unique<QSettings>(settings->fileName(), QSettings::IniFormat)),
          rest(new FakeSatelliteRest),
          manager(&store, new net::HTTPClient(rest, nullptr), effects.effects(), nullptr),
          hub(&manager, &store), rows(&manager, &hub) {}

    static std::shared_ptr<QSettings> freshSettings() {
        ensureApp();
        return makeSharedSettings();
    }

    void settle() {
        REQUIRE(spinUntilReady([this] { return rest->allAnswered(); }));
    }
    void scanSees(const QList<models::DiscoveredServer>& found) {
        manager.startDiscovery();
        effects.finishScans(found);
        settle();
    }

    const std::shared_ptr<QSettings> settings; // the last owner removes the file
    net::ConnectionStore store;
    FakeWifiEffects effects;
    FakeSatelliteRest* rest; // the manager's HTTP client owns it
    net::WifiConnectionManager manager;
    net::ConnectionHub hub;
    composer::ConnectionCoordinator rows;
};

} // namespace dish::test
