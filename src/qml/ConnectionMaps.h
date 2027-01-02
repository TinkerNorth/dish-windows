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
#include <QSet>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <optional>
#include <vector>

namespace dish::composer {
class ConnectionCoordinator;
} // namespace dish::composer

namespace dish::net {
class WifiConnection;
class WifiConnectionManager;
} // namespace dish::net

namespace dish::qml {
class ConnectionListModel;
} // namespace dish::qml

namespace dish::qml {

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
    QString wakePhase = QStringLiteral("idle");
};

struct SatellitePcDetailInput {
    composer::ConnectionRow row;
    int ownSlots = 0;
    QVariantList boundControllers;
    bool isRemembered = false;
    bool pairing = false;
    QString rememberedHostname;
    int rememberedHttpPort = models::kDefaultHttpPort;
    bool hostMic = false;
    bool hostSpeaker = false;
    bool hostHapticAudio = false;
    QString macAddress;
    bool canWake = false;
    QString wakePhase = QStringLiteral("idle");
};

QVariantMap buildMoonlightPcDetail(const MoonlightPcDetailInput& in);
QVariantMap buildSatellitePcDetail(const SatellitePcDetailInput& in);
QVariantMap buildDiscoveredSatellitePcDetail(const QString& pcId,
                                             const models::DiscoveredServer& target,
                                             const QString& macAddress = {}, bool canWake = false);

QVariantMap buildMoonlightPcTelemetry(const net::MoonlightHostRow& row, const QString& sessionToken,
                                      int boundSlots, const QString& appVersion);
QVariantMap buildSatellitePcTelemetry(const net::WifiConnection& conn);

QVariantMap buildSessionHeaderSummary(const QVariantList& unifiedPcs, int streamingSlotCount,
                                      bool hasActiveMoonlightSession,
                                      const QString& keepAwakeReach);

QVariantList buildPcContextMenuItems(bool paired, bool liveLink, bool connecting, bool pairing,
                                     bool needsPairing, bool serverBusy, bool isMoonlight,
                                     bool canOpenDetail);
QVariantList buildMoonlightHostRows(const QList<net::MoonlightHostRow>& rows);
QVariantList buildDiscoveredServerRows(
    const QList<models::DiscoveredServer>& discovered, const QSet<QString>& pairedRowIds,
    const std::vector<composer::ConnectionRow>& rememberedUnpaired = {},
    const QSet<QString>& pairingIds = {}, const QSet<QString>& rememberedIds = {});

struct PcDetailLookupContext {
    const composer::ConnectionCoordinator* connections = nullptr;
    const net::WifiConnectionManager* wifi = nullptr;
    const net::MoonlightManager* moonlight = nullptr;
    QList<models::ControllerSlot> slotList;
    std::function<QString(const QString&, const QString&)> moonlightSessionState;
    std::function<QString(const QString&)> moonlightTrust;
    std::function<QString(const QString&)> moonlightRunningAppName;
    std::function<QString(const QString&)> moonlightRefusalMessage;
    std::function<int(const QString&)> hostBoundSlotCount;
    std::function<QString(const QString&)> webUiUrl;
    std::function<QString(const QString&)> macAddress;
    std::function<bool(const QString&)> canWake;
    std::function<QString(const QString&)> wakePhase;
};

QVariantMap buildPcDetailFor(const QString& pcId, const PcDetailLookupContext& ctx);
QVariantList buildUnifiedPcCardsFor(const PcDetailLookupContext& ctx);
QVariantList buildSavedConnectionCardsFor(
    const ConnectionListModel& connectionModel, const net::MoonlightManager* moonlight,
    const std::function<QString(const QString&, const QString&)>& moonlightSessionState,
    bool availableOnly, const std::function<QString(const QString&)>& wakePhaseForPc = {});

} // namespace dish::qml
