// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Stateless QML boundary QVariantMap projections for Play-window state, live
// telemetry, Moonlight media counters, Play cards, PC screen detail, and
// offline app library entries (Layer-L7).

#pragma once

#include "Models/ScreenModels.h"
#include "Network/MoonlightHttpClient.h"
#include "Network/MoonlightManager.h"
#include "composer/ConnectionsComposer.h"
#include "composer/MultiStreamTypes.h"
#include "core/library/GameLibraryFilter.h"
#include "core/moonlight/MoonlightSessionMachine.h"
#include "core/reducer/CardContextMenu.h"
#include "core/screen/ScreenDecisions.h"

#include <QList>
#include <QSet>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <optional>

namespace dish::net {
class MoonlightSession;
class WifiConnection;
struct MoonlightStreamOptions;
} // namespace dish::net

namespace dish::qml {

QVariantMap moonlightCountersToVariantMap(const composer::MoonlightMediaCountersView& c);
QVariantMap extractPlayStatsFields(const QVariantMap& playState, const QString& pcId);

QString playEscapeActionToken(dish::screen::PlayEscapeAction a);
QString appGlyphFor(const QString& id, const QString& kind);
QString buildArtProviderUrl(const QString& pcId, const QString& variant, const QString& appId,
                            const QString& etag);
QString libraryAppActionToken(reducer::LibraryAppContextAction action);
bool moonlightStreamOptionsDiffer(const net::MoonlightStreamOptions& a,
                                  const net::MoonlightStreamOptions& b) noexcept;

QVariantList buildAppRows(const QString& pcId, const QList<models::ScreenAppDto>& apps,
                          const QString& currentAppId, bool pictureSelectedApp,
                          const QString& closingAppId, const QString& stillRunningAppId = QString(),
                          const QSet<QString>& customizedApps = {});
QVariantMap libraryEntryToVariantMap(const QString& pcId, const dish::library::LibraryAppEntry& e);

struct MoonlightPlayWindowInput {
    QString pcId;
    QString pcLabel;
    QString appId;
    QString appName;
    const net::MoonlightSession* session = nullptr;
    std::optional<moonlight::SessionPhase> phase;
    bool hasFrame = false;
    int frameWidth = 0;
    int frameHeight = 0;
    bool frameHdr10 = false;
    composer::MoonlightMediaCountersView counters{};
    bool switchingSettings = false;
    bool soundMuted = false;
    int displayAudioChannels = 2;
    QString telemetryHudMode;
    QString sessionInputMode;
    bool pointerLocked = false;
    QString framePacingMode;
    QVariantList switchableApps;
    bool canSyncClipboard = false;
};

struct SatellitePlayWindowInput {
    composer::PlayWindowView snap;
    QString pcLabel;
    QString telemetryHudMode;
    QString sessionInputMode;
    bool pointerLocked = false;
    QString framePacingMode;
    QVariantList switchableApps;
    bool canSyncClipboard = false;
};

struct SatellitePlayCardInput {
    composer::ConnectionRow row;
    const net::WifiConnection* conn = nullptr;
    composer::PcScreenView snap;
    composer::MultiStreamInfoView multiStreamInfo;
    QVariantMap playDestination;
    int activeControllerCount = 0;
    int maxControllers = 0;
    bool canWake = false;
    QSet<QString> customizedApps;
};

struct MoonlightPlayCardInput {
    net::MoonlightHostRow row;
    QString sessionToken;
    QList<net::MoonlightApp> cachedApps;
    QString preferredAppId;
    QString preferredAppName;
    bool moonlightPlayOpen = false;
    QString moonlightPlayHostId;
    QString moonlightPlayAppId;
    QString thisDeviceLabel;
    int activeControllerCount = 0;
    int maxControllers = 0;
    bool canWake = false;
    QSet<QString> customizedApps;
};

struct PcScreenDetailInput {
    composer::ConnectionRow row;
    const net::WifiConnection* conn = nullptr;
    composer::PcScreenView snap;
    composer::PlayWindowView playWindowSnap;
    QSet<QString> customizedApps;
};

QVariantMap buildMoonlightPlayWindowState(const MoonlightPlayWindowInput& in);
QVariantMap buildSatellitePlayWindowState(const SatellitePlayWindowInput& in);
QVariantMap buildSatellitePlayCard(const SatellitePlayCardInput& in);
QVariantMap buildMoonlightPlayCard(const MoonlightPlayCardInput& in);
QVariantMap buildPcScreenDetail(const PcScreenDetailInput& in);

} // namespace dish::qml
