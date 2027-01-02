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
#include "composer/DesktopRemoteInputCoordinator.h"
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

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>

namespace dish::composer {
class AppLibraryCoordinator;
class AudioVideoSettingsController;
class MediaPipelineSupervisor;
class MultiStreamController;
} // namespace dish::composer

namespace dish::source {
class UiPreferenceStore;
} // namespace dish::source

namespace dish::net {
class MoonlightSession;
class SatelliteClient;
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
QString formatPlaytimeMinutes(std::uint32_t minutes);
QString formatInstallSizeBytes(std::uint64_t bytes);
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
    QString wakePhase = QStringLiteral("idle");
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
    QString wakePhase = QStringLiteral("idle");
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

composer::RemoteInputTransport makePlayRemoteInputTransport(
    std::function<bool()> isMoonlightActive, net::MoonlightManager* moonlight,
    composer::MultiStreamController* multiStream,
    std::function<std::shared_ptr<net::SatelliteClient>(const QString&)> satelliteClient);

QVariantMap buildPlayDestinationMap(const QString& pcId, bool isMoonlight, const QString& kind,
                                    const QString& targetId, const QString& label,
                                    const QString& thisDeviceLabel,
                                    const composer::MultiStreamController* multiStream);

enum class PlayCtaSideEffect : std::uint8_t {
    None,
    PlayApp,
    ShowHere,
    RaiseWindow,
    RefreshDisplays,
};

struct PlayCtaOutcome {
    QVariantMap result;
    PlayCtaSideEffect effect = PlayCtaSideEffect::None;
    bool alsoRaiseWindow = false;
};

PlayCtaOutcome decidePlayOrJoinOutcome(dish::reducer::StreamCtaKind primary, const QString& pcId,
                                       const QString& appId, const QString& currentAppId);

struct PlayCardsAssemblyInput {
    std::vector<composer::ConnectionRow> satRows;
    const composer::MultiStreamController* multiStream = nullptr;
    const net::MoonlightManager* moonlight = nullptr;
    const composer::AppLibraryCoordinator* library = nullptr;
    const composer::AudioVideoSettingsController* avSettings = nullptr;
    bool moonlightPlayOpen = false;
    QString moonlightPlayHostId;
    QString moonlightPlayAppId;
    QString thisDeviceLabel;
    std::function<const net::WifiConnection*(const QString&)> wifiConnection;
    std::function<QVariantMap(const QString&)> playDestinationFor;
    std::function<int(const QString&)> hostBoundSlotCount;
    std::function<int(const QString&)> hostSlotCapacityFor;
    std::function<QString(const QString&)> macAddressForPc;
    std::function<bool(const QString&)> canWakePc;
    std::function<QString(const QString&)> wakePhaseForPc;
    std::function<QString(const QString&, const QString&)> moonlightSessionState;
};

QVariantList buildAllPlayCards(const PlayCardsAssemblyInput& in);

struct PlayWindowStateAssemblyInput {
    bool moonlightPlayOpen = false;
    QString moonlightPlayHostId;
    QString moonlightPlayAppId;
    QString moonlightPlayAppName;
    bool moonlightSwitchingSettings = false;
    bool moonlightSoundMuted = false;
    QString sessionInputMode;
    bool pointerLocked = false;
    QString framePacingMode;
    const net::MoonlightManager* moonlight = nullptr;
    const composer::MediaPipelineSupervisor* mediaSupervisor = nullptr;
    const composer::MultiStreamController* multiStream = nullptr;
    const composer::AudioVideoSettingsController* avSettings = nullptr;
    const source::UiPreferenceStore* uiPrefs = nullptr;
    std::function<const net::WifiConnection*(const QString&)> wifiConnection;
    std::function<QVariantList(const QString&)> allAppsForPc;
};

QVariantMap buildPlayWindowStateFor(const PlayWindowStateAssemblyInput& in);
QString resolveMoonlightLaunchTitle(const QString& pcId, const QString& appId,
                                    const composer::AppLibraryCoordinator* library,
                                    const net::MoonlightManager* moonlight);
QVariantMap buildPcScreenDetailFor(
    const QString& pcId, const std::vector<composer::ConnectionRow>& satRows,
    const composer::MultiStreamController* multiStream,
    const composer::AudioVideoSettingsController* avSettings,
    const std::function<const net::WifiConnection*(const QString&)>& wifiConnection);
bool isMoonlightPlayPhaseEnded(const std::optional<moonlight::SessionPhase>& phase) noexcept;
dish::screen::ResolvedStreamSettings prepareMoonlightLaunchSettings(
    const QString& pcId, const QString& appId, composer::MediaPipelineSupervisor* mediaSupervisor,
    composer::MultiStreamController* multiStream,
    composer::AudioVideoSettingsController* avSettings,
    const std::function<dish::screen::HostStreamCapabilities(const QString&)>& hostCapabilitiesFor);

namespace detail {
QString cardStatusToken(dish::screen::CardStatus s);
QString cardMarkToken(dish::screen::CardMark m);
QString cardToneToken(dish::screen::CardTone t);
dish::screen::PcLinkStatus pcLinkStatusFor(const composer::ConnectionRow& row);
dish::screen::ScreenGrantInput screenGrantInputFor(const net::WifiConnection* conn);
dish::screen::ScreenStateInput screenStateInputFor(const composer::PcScreenView& snap);
} // namespace detail

} // namespace dish::qml
