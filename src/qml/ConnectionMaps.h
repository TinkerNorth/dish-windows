// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Stateless QML projection helpers for Satellite and Moonlight PC cards,
// details, telemetry, and session header summaries (Layer-L7).

#pragma once

#include "Models/Models.h"
#include "Models/MoonlightHost.h"
#include "Network/MoonlightManager.h"
#include "composer/ConnectionsComposer.h"

#include <QList>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <optional>

namespace dish::net {
class WifiConnection;
} // namespace dish::net

namespace dish::qml {

QString dotColorToken(models::LinkState state);
QString glyphToken(models::LinkState state);
bool isMoonlightRowLive(const QString& sessionToken, const net::MoonlightHostRow& row);
QString normalizedMoonlightLinkState(bool isLive, const net::MoonlightHostRow& row);
QString moonlightHostLabel(const QList<net::MoonlightHostRow>& rows, const QString& hostId);

struct MoonlightPcDetailInput {
    net::MoonlightHostRow row;
    QString sessionToken;
    QString trustToken;
    QString runningAppName;
    QString refusalMessage;
    int ownSlots = 0;
    std::optional<models::MoonlightHost> remembered;
    QVariantList boundControllers;
    QString webUiUrl;
    QString macAddress;
    bool canWake = false;
};

struct SatellitePcDetailInput {
    composer::ConnectionRow row;
    int ownSlots = 0;
    QVariantList boundControllers;
    bool isRemembered = false;
    QString rememberedHostname;
    int rememberedHttpPort = models::kDefaultHttpPort;
    bool hostMic = false;
    bool hostSpeaker = false;
    bool hostHapticAudio = false;
    bool hasPersistedPairing = false;
    QString macAddress;
    bool canWake = false;
};

QVariantMap buildMoonlightPcDetail(const MoonlightPcDetailInput& in);
QVariantMap buildSatellitePcDetail(const SatellitePcDetailInput& in);
QVariantMap buildDiscoveredSatellitePcDetail(const QString& pcId,
                                             const models::DiscoveredServer& target);

QVariantMap buildMoonlightPcTelemetry(const net::MoonlightHostRow& row, const QString& sessionToken,
                                      int boundSlots, const QString& appVersion);
QVariantMap buildSatellitePcTelemetry(const net::WifiConnection& conn);

QVariantMap buildSessionHeaderSummary(const QVariantList& unifiedPcs, int streamingSlotCount,
                                      bool hasActiveMoonlightSession,
                                      const QString& keepAwakeReach);

} // namespace dish::qml
