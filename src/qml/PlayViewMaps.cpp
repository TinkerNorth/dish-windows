// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/PlayViewMaps.h"

#include "Network/MoonlightControlChannel.h"
#include "Network/MoonlightSession.h"
#include "Network/SatelliteClient.h"
#include "Network/WifiConnection.h"
#include "composer/AppLibraryCoordinator.h"
#include "composer/AudioVideoSettingsController.h"
#include "composer/MediaPipelineSupervisor.h"
#include "composer/MultiStreamController.h"
#include "source/screen/DisplayProbe.h"
#include "source/store/UiPreferenceStore.h"
#include "core/library/FallbackArt.h"
#include "core/model/Protocol.h"
#include "core/moonlight/HostVendor.h"
#include "core/screen/StreamDiagnostics.h"
#include "qml/ConnectionMaps.h"
#include "qml/MultiStreamMaps.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QLocale>
#include <QUrl>

#include <cmath>

namespace dish::qml {

namespace {

QString formatLastPlayedRelative(qint64 epochSec) {
    if (epochSec <= 0) { return {}; }
    const QDateTime dt = QDateTime::fromSecsSinceEpoch(epochSec);
    if (!dt.isValid()) { return {}; }
    return QLocale::system().toString(dt.date(), QLocale::ShortFormat);
}

} // namespace

QVariantMap moonlightCountersToVariantMap(const composer::MoonlightMediaCountersView& c) {
    if (!c.valid) { return {}; }
    QVariantMap out;
    out[QStringLiteral("decodeUs")] = static_cast<qulonglong>(c.decodeUs);
    out[QStringLiteral("bitsPerSecond")] = static_cast<qulonglong>(c.bitsPerSecond);
    out[QStringLiteral("shownPerSecond")] = c.shownPerSecond;
    return out;
}

QVariantMap extractPlayStatsFields(const QVariantMap& playState, const QString& pcId) {
    if (!pcId.isEmpty() && playState.value(QStringLiteral("pcId")).toString() != pcId) {
        return {};
    }
    QVariantMap out;
    for (const char* key : {"videoWidth",
                            "videoHeight",
                            "videoFps",
                            "codec",
                            "captureStrategy",
                            "latencyUs",
                            "roundTripUs",
                            "decodeUs",
                            "bitsPerSecond",
                            "hasLossSample",
                            "lossPercent",
                            "audioTelemetryState",
                            "telemetryLine1",
                            "telemetryLine2",
                            "telemetryLine3",
                            "telemetryLine4",
                            "telemetryCompact",
                            "pictureFigures",
                            "soundPlaying",
                            "soundChannels",
                            "soundCapturedChannels",
                            "soundBitrateKbps",
                            "soundStrategyActive",
                            "soundStrategyLockedByHost",
                            "soundRecovering",
                            "soundOutputDeviceName",
                            "soundOutputDeviceChannels",
                            "soundWaitingFrames",
                            "soundWantedFrames",
                            "soundEnginePeriodFrames",
                            "soundUsedAudioClient3",
                            "soundUnderruns",
                            "hdrActive"}) {
        const QString k = QString::fromLatin1(key);
        out[k] = playState.value(k);
    }
    return out;
}

QString playEscapeActionToken(dish::screen::PlayEscapeAction a) {
    switch (a) {
    case dish::screen::PlayEscapeAction::CloseDialog:
        return QStringLiteral("closeDialog");
    case dish::screen::PlayEscapeAction::DismissOverlay:
        return QStringLiteral("dismissOverlay");
    case dish::screen::PlayEscapeAction::ExitFullScreen:
        return QStringLiteral("exitFullScreen");
    case dish::screen::PlayEscapeAction::SummonOverlay:
        return QStringLiteral("summonOverlay");
    }
    return QStringLiteral("summonOverlay");
}

QString appGlyphFor(const QString& id, const QString& kind) {
    if (kind == QLatin1String("desktop") || id == QLatin1String("desktop")) {
        return QStringLiteral("app-desktop");
    }
    if (kind == QLatin1String("steamBigPicture") || id == QLatin1String("steam-big-picture") ||
        id == QLatin1String("steamBigPicture")) {
        return QStringLiteral("app-big-picture");
    }
    if (kind == QLatin1String("playnite") || kind == QLatin1String("library") ||
        id == QLatin1String("playnite")) {
        return QStringLiteral("app-library");
    }
    return QStringLiteral("app-generic");
}

QString buildArtProviderUrl(const QString& pcId, const QString& variant, const QString& appId,
                            const QString& etag) {
    if (pcId.isEmpty() || appId.isEmpty()) { return {}; }
    QString url = QStringLiteral("image://app-art/%1/%2/%3")
                      .arg(QString::fromUtf8(QUrl::toPercentEncoding(pcId)), variant,
                           QString::fromUtf8(QUrl::toPercentEncoding(appId)));
    if (!etag.isEmpty()) {
        url += QStringLiteral("?etag=") + QString::fromUtf8(QUrl::toPercentEncoding(etag));
    }
    return url;
}

QString libraryAppActionToken(reducer::LibraryAppContextAction action) {
    switch (action) {
    case reducer::LibraryAppContextAction::Play:
        return QStringLiteral("play");
    case reducer::LibraryAppContextAction::GameSettings:
        return QStringLiteral("gameSettings");
    case reducer::LibraryAppContextAction::CloseApp:
        return QStringLiteral("closeApp");
    case reducer::LibraryAppContextAction::ForceClose:
        return QStringLiteral("forceClose");
    }
    return QStringLiteral("play");
}

bool moonlightStreamOptionsDiffer(const net::MoonlightStreamOptions& a,
                                  const net::MoonlightStreamOptions& b) noexcept {
    return a.width != b.width || a.height != b.height || a.fps != b.fps ||
           a.refreshRateX100 != b.refreshRateX100 || a.bitrateKbps != b.bitrateKbps ||
           a.audioChannels != b.audioChannels || a.hdr10 != b.hdr10 || a.chroma444 != b.chroma444 ||
           a.virtualDisplay != b.virtualDisplay || a.doubleRefresh != b.doubleRefresh ||
           a.preferredCodec != b.preferredCodec;
}

QVariantList buildAppRows(const QString& pcId, const QList<models::ScreenAppDto>& apps,
                          const QString& currentAppId, bool pictureSelectedApp,
                          const QString& closingAppId, const QString& stillRunningAppId,
                          const QSet<QString>& customizedApps) {
    QVariantList out;
    out.reserve(apps.size());
    for (const auto& app : apps) {
        const bool isDesktop =
            app.kind == QLatin1String("desktop") || app.id == QLatin1String("desktop");
        const bool isSelected =
            pictureSelectedApp && !currentAppId.isEmpty() && app.id == currentAppId;
        const bool isStillRunning = !isDesktop && app.running &&
                                    (app.closeState == QLatin1String("stillRunning") ||
                                     (!stillRunningAppId.isEmpty() && app.id == stillRunningAppId));
        const bool isClosing =
            !isStillRunning && (app.closing || (!closingAppId.isEmpty() && app.id == closingAppId));
        const bool hasCover = app.art.cover.available || app.hasArt;
        const QString coverEtag = !app.art.cover.etag.isEmpty() ? app.art.cover.etag : app.artEtag;
        QVariantMap item;
        item[QStringLiteral("id")] = app.id;
        item[QStringLiteral("kind")] = app.kind;
        item[QStringLiteral("name")] = app.name;
        item[QStringLiteral("glyph")] = appGlyphFor(app.id, app.kind);
        item[QStringLiteral("source")] = app.source;
        item[QStringLiteral("category")] = app.category;
        item[QStringLiteral("running")] = !isDesktop && app.running;
        item[QStringLiteral("closing")] = isClosing;
        item[QStringLiteral("stillRunning")] = isStillRunning;
        item[QStringLiteral("closeState")] =
            isStillRunning ? QStringLiteral("stillRunning")
                           : (isClosing ? QStringLiteral("closing") : QString());
        item[QStringLiteral("selected")] = isSelected;
        item[QStringLiteral("isDesktop")] = isDesktop;
        item[QStringLiteral("canClose")] = !isDesktop && app.running && !isClosing;
        item[QStringLiteral("canForceClose")] = isStillRunning;
        item[QStringLiteral("hasArt")] = hasCover;
        item[QStringLiteral("artCoverUrl")] =
            hasCover ? buildArtProviderUrl(pcId, QStringLiteral("cover"), app.id, coverEtag)
                     : QString();
        item[QStringLiteral("hdrSupported")] = app.hdrSupported;
        item[QStringLiteral("hasCustomSettings")] = customizedApps.contains(app.id);
        item[QStringLiteral("fallbackMonogram")] = QString::fromStdString(
            dish::library::deterministicFallbackMonogram(app.name.toStdString()));
        item[QStringLiteral("fallbackAccentIndex")] =
            dish::library::deterministicFallbackAccentIndex(app.id.toStdString());
        out.append(item);
    }
    return out;
}

QString formatPlaytimeMinutes(std::uint32_t minutes) {
    if (minutes == 0U) { return {}; }
    const QLocale loc;
    if (minutes < 60U) {
        return QCoreApplication::translate("dish::qml::PlayViewMaps", "%1 min")
            .arg(loc.toString(minutes));
    }
    const double hours = static_cast<double>(minutes) / 60.0;
    const QString value = hours >= 100.0
                              ? loc.toString(static_cast<qulonglong>(std::llround(hours)))
                              : loc.toString(hours, 'f', 1);
    return QCoreApplication::translate("dish::qml::PlayViewMaps", "%1 h").arg(value);
}

QString formatInstallSizeBytes(std::uint64_t bytes) {
    if (bytes == 0ULL) { return {}; }
    return QLocale().formattedDataSize(static_cast<qint64>(bytes), 1);
}

QVariantMap libraryEntryToVariantMap(const QString& pcId, const dish::library::LibraryAppEntry& e) {
    const QString appId = QString::fromStdString(e.id);
    const QString name = QString::fromStdString(e.name);
    const bool isDesktop = (e.id == "desktop" || e.kind == "desktop" || e.category == "desktop");
    QStringList genreList;
    genreList.reserve(static_cast<qsizetype>(e.genres.size()));
    for (const auto& g : e.genres) { genreList.append(QString::fromStdString(g)); }

    QVariantMap m;
    m[QStringLiteral("id")] = appId;
    m[QStringLiteral("name")] = name;
    m[QStringLiteral("sortTitle")] = QString::fromStdString(e.sortTitle);
    m[QStringLiteral("kind")] = QString::fromStdString(e.kind);
    m[QStringLiteral("glyph")] = appGlyphFor(appId, QString::fromStdString(e.kind));
    m[QStringLiteral("source")] = QString::fromStdString(e.source);
    m[QStringLiteral("category")] = QString::fromStdString(e.category);
    m[QStringLiteral("running")] = !isDesktop && e.running;
    m[QStringLiteral("closing")] = e.closing;
    m[QStringLiteral("stillRunning")] = e.stillRunning;
    m[QStringLiteral("closable")] = !isDesktop && e.closable;
    m[QStringLiteral("canClose")] = !isDesktop && e.running && e.closable && !e.closing;
    m[QStringLiteral("canForceClose")] = !isDesktop && e.stillRunning;
    m[QStringLiteral("isDesktop")] = isDesktop;
    m[QStringLiteral("installed")] = e.installed;
    m[QStringLiteral("favorite")] = e.favorite;
    m[QStringLiteral("hdrSupported")] = e.hdrSupported;
    m[QStringLiteral("hasCustomSettings")] = e.hasCustomSettings;
    m[QStringLiteral("lastPlayedEpochSec")] = static_cast<qlonglong>(e.lastPlayedEpochSec);
    m[QStringLiteral("lastPlayedText")] = formatLastPlayedRelative(e.lastPlayedEpochSec);
    m[QStringLiteral("playtimeMinutes")] = static_cast<int>(e.playtimeMinutes);
    m[QStringLiteral("playtimeText")] = formatPlaytimeMinutes(e.playtimeMinutes);
    m[QStringLiteral("sizeOnDiskBytes")] = static_cast<qulonglong>(e.sizeOnDiskBytes);
    m[QStringLiteral("sizeText")] = formatInstallSizeBytes(e.sizeOnDiskBytes);
    m[QStringLiteral("releaseYear")] = e.releaseYear;
    m[QStringLiteral("genres")] = genreList;
    m[QStringLiteral("hasCoverArt")] = e.hasCoverArt;
    m[QStringLiteral("artCoverUrl")] =
        e.hasCoverArt ? buildArtProviderUrl(pcId, QStringLiteral("cover"), appId,
                                            QString::fromStdString(e.coverEtag))
                      : QString();
    m[QStringLiteral("hasHeroArt")] = e.hasHeroArt;
    m[QStringLiteral("artHeroUrl")] = e.hasHeroArt
                                          ? buildArtProviderUrl(pcId, QStringLiteral("hero"), appId,
                                                                QString::fromStdString(e.heroEtag))
                                          : QString();
    m[QStringLiteral("hasLogoArt")] = e.hasLogoArt;
    m[QStringLiteral("artLogoUrl")] = e.hasLogoArt
                                          ? buildArtProviderUrl(pcId, QStringLiteral("logo"), appId,
                                                                QString::fromStdString(e.logoEtag))
                                          : QString();
    m[QStringLiteral("hasIconArt")] = e.hasIconArt;
    m[QStringLiteral("artIconUrl")] = e.hasIconArt
                                          ? buildArtProviderUrl(pcId, QStringLiteral("icon"), appId,
                                                                QString::fromStdString(e.iconEtag))
                                          : QString();
    m[QStringLiteral("fallbackMonogram")] =
        QString::fromStdString(dish::library::deterministicFallbackMonogram(e.name));
    m[QStringLiteral("fallbackAccentIndex")] =
        dish::library::deterministicFallbackAccentIndex(e.id);
    m[QStringLiteral("sessionModeHint")] = QString::fromStdString(e.sessionModeHint);
    return m;
}

composer::RemoteInputTransport makePlayRemoteInputTransport(
    std::function<bool()> isMoonlightActive, net::MoonlightManager* moonlight,
    composer::MultiStreamController* multiStream,
    std::function<std::shared_ptr<net::SatelliteClient>(const QString&)> satelliteClient) {
    composer::RemoteInputTransport rt;
    rt.isMoonlightActive = std::move(isMoonlightActive);
    rt.sendMoonlightKey = [moonlight](bool down, std::uint16_t vk, std::uint8_t mlMods) {
        if (moonlight == nullptr) { return; }
        if (auto ctrl = moonlight->activeMediaControlChannel();
            ctrl != nullptr && ctrl->isConnected()) {
            ctrl->sendKeyboardEvent(down, vk, mlMods, 0U);
        }
    };
    rt.sendMoonlightUtf8Text = [moonlight](const std::uint8_t* data, std::size_t len) {
        if (moonlight == nullptr) { return; }
        if (auto ctrl = moonlight->activeMediaControlChannel();
            ctrl != nullptr && ctrl->isConnected()) {
            ctrl->sendUtf8Text(data, len);
        }
    };
    rt.sendMoonlightMouseAbs = [moonlight](std::int16_t x, std::int16_t y, std::int16_t refW,
                                           std::int16_t refH) {
        if (moonlight == nullptr) { return; }
        if (auto ctrl = moonlight->activeMediaControlChannel();
            ctrl != nullptr && ctrl->isConnected()) {
            ctrl->sendMouseMoveAbs(x, y, refW, refH);
        }
    };
    rt.sendMoonlightMouseButton = [moonlight](bool down, std::uint8_t mlBtn) {
        if (moonlight == nullptr) { return; }
        if (auto ctrl = moonlight->activeMediaControlChannel();
            ctrl != nullptr && ctrl->isConnected()) {
            ctrl->sendMouseButton(down, mlBtn);
        }
    };
    rt.sendMoonlightScrollV = [moonlight](std::int16_t clicks) {
        if (moonlight == nullptr) { return; }
        if (auto ctrl = moonlight->activeMediaControlChannel();
            ctrl != nullptr && ctrl->isConnected()) {
            ctrl->sendMouseScrollV(clicks);
        }
    };
    rt.sendMoonlightScrollH = [moonlight](std::int16_t clicks) {
        if (moonlight == nullptr) { return; }
        if (auto ctrl = moonlight->activeMediaControlChannel();
            ctrl != nullptr && ctrl->isConnected()) {
            ctrl->sendMouseScrollH(clicks);
        }
    };
    const auto activeSatClient =
        [multiStream,
         satelliteClient = std::move(satelliteClient)]() -> std::shared_ptr<net::SatelliteClient> {
        if (multiStream == nullptr || !satelliteClient) { return {}; }
        const auto snap = multiStream->playWindowView();
        return (snap.open && !snap.pcId.isEmpty()) ? satelliteClient(snap.pcId) : nullptr;
    };
    rt.sendSatelliteKey = [activeSatClient](const proto7::KeyboardEvent& ev) {
        if (auto client = activeSatClient()) { client->sendKeyboard(ev); }
    };
    rt.sendSatelliteText = [activeSatClient](std::uint16_t seq, const std::uint8_t* data,
                                             std::size_t len) {
        if (auto client = activeSatClient()) { client->sendText(seq, data, len); }
    };
    rt.sendSatellitePointerAbs = [activeSatClient](const proto7::PointerAbsEvent& ev) {
        if (auto client = activeSatClient()) { client->sendPointerAbs(ev); }
    };
    rt.sendSatelliteClipboard = [activeSatClient](const proto7::ClipboardChunk& chunk) {
        if (auto client = activeSatClient()) { client->sendClipboardChunk(chunk); }
    };
    return rt;
}

QVariantMap buildPlayDestinationMap(const QString& pcId, bool isMoonlight, const QString& kind,
                                    const QString& targetId, const QString& label,
                                    const QString& thisDeviceLabel,
                                    const composer::MultiStreamController* multiStream) {
    QVariantMap out;
    if (!pcId.isEmpty() && !isMoonlight && kind == QLatin1String("cast") && !targetId.isEmpty()) {
        out[QStringLiteral("kind")] = QStringLiteral("cast");
        out[QStringLiteral("targetId")] = targetId;
        out[QStringLiteral("label")] = label.isEmpty() ? targetId : label;
        out[QStringLiteral("isNativeDish")] = false;
        if (multiStream != nullptr) {
            for (const auto& t : multiStream->snapshotFor(pcId).castTargets) {
                if (t.id == targetId) {
                    out[QStringLiteral("label")] = t.name.isEmpty() ? t.id : t.name;
                    out[QStringLiteral("isNativeDish")] = t.nativeDish;
                    break;
                }
            }
        }
        return out;
    }
    out[QStringLiteral("kind")] = QStringLiteral("this_device");
    out[QStringLiteral("targetId")] = QString();
    out[QStringLiteral("label")] = thisDeviceLabel;
    out[QStringLiteral("isNativeDish")] = false;
    return out;
}

PlayCtaOutcome decidePlayOrJoinOutcome(dish::reducer::StreamCtaKind primary, const QString& pcId,
                                       const QString& appId, const QString& currentAppId) {
    PlayCtaOutcome outcome;
    outcome.result[QStringLiteral("pcId")] = pcId;
    outcome.result[QStringLiteral("appId")] = appId;
    switch (primary) {
    case dish::reducer::StreamCtaKind::ReturnToStream:
        if (!appId.isEmpty() && currentAppId != appId) {
            outcome.result[QStringLiteral("action")] = QStringLiteral("directPlay");
            outcome.effect = PlayCtaSideEffect::PlayApp;
            outcome.alsoRaiseWindow = true;
            return outcome;
        }
        outcome.result[QStringLiteral("action")] = QStringLiteral("returnToStream");
        outcome.effect = PlayCtaSideEffect::RaiseWindow;
        return outcome;
    case dish::reducer::StreamCtaKind::JoinStream:
    case dish::reducer::StreamCtaKind::StartNewScreen:
        outcome.result[QStringLiteral("action")] = QStringLiteral("openJoinDialog");
        outcome.effect = PlayCtaSideEffect::RefreshDisplays;
        return outcome;
    case dish::reducer::StreamCtaKind::OpenRemote:
        if (!appId.isEmpty()) {
            outcome.result[QStringLiteral("action")] = QStringLiteral("directPlay");
            outcome.effect = PlayCtaSideEffect::PlayApp;
            return outcome;
        }
        outcome.result[QStringLiteral("action")] = QStringLiteral("openCompanionRemote");
        return outcome;
    case dish::reducer::StreamCtaKind::Play:
    case dish::reducer::StreamCtaKind::None:
    case dish::reducer::StreamCtaKind::LeaveStream:
    case dish::reducer::StreamCtaKind::PullHere:
    case dish::reducer::StreamCtaKind::StopCasting:
        outcome.result[QStringLiteral("action")] = QStringLiteral("directPlay");
        outcome.effect = appId.isEmpty() ? PlayCtaSideEffect::ShowHere : PlayCtaSideEffect::PlayApp;
        return outcome;
    }
    outcome.result[QStringLiteral("action")] = QStringLiteral("directPlay");
    outcome.effect = appId.isEmpty() ? PlayCtaSideEffect::ShowHere : PlayCtaSideEffect::PlayApp;
    return outcome;
}

QString resolveMoonlightLaunchTitle(const QString& pcId, const QString& appId,
                                    const composer::AppLibraryCoordinator* library,
                                    const net::MoonlightManager* moonlight) {
    QList<net::MoonlightApp> apps =
        library != nullptr ? library->moonlightApps(pcId) : QList<net::MoonlightApp>{};
    if (apps.isEmpty() && moonlight != nullptr) { apps = moonlight->cachedAppsForHost(pcId); }
    for (const auto& a : apps) {
        if (a.id == appId) { return a.title; }
    }
    if (moonlight != nullptr) {
        if (const QString running = moonlight->runningAppName(pcId); !running.isEmpty()) {
            return running;
        }
    }
    return appId;
}

bool isMoonlightPlayPhaseEnded(const std::optional<moonlight::SessionPhase>& phase) noexcept {
    return !phase.has_value() || *phase == moonlight::SessionPhase::Closed ||
           *phase == moonlight::SessionPhase::Failed || *phase == moonlight::SessionPhase::Idle;
}

dish::screen::ResolvedStreamSettings prepareMoonlightLaunchSettings(
    const QString& pcId, const QString& appId, composer::MediaPipelineSupervisor* mediaSupervisor,
    composer::MultiStreamController* multiStream,
    composer::AudioVideoSettingsController* avSettings,
    const std::function<dish::screen::HostStreamCapabilities(const QString&)>&
        hostCapabilitiesFor) {
    if (mediaSupervisor != nullptr && multiStream != nullptr) {
        if (mediaSupervisor->playWindowOpen()) { multiStream->closePlayWindow(); }
        if (!mediaSupervisor->soundAlonePcId().isEmpty()) { multiStream->stopBackgroundSound(); }
    }
    void* hwnd = mediaSupervisor != nullptr ? mediaSupervisor->targetPlayWindow() : nullptr;
    const auto display = source::screen::probeTargetDisplay(hwnd);
    if (avSettings == nullptr) { return {}; }
    avSettings->setCachedDisplayProbe(display);
    const auto caps =
        hostCapabilitiesFor ? hostCapabilitiesFor(pcId) : dish::screen::HostStreamCapabilities{};
    const auto resolved = avSettings->resolveFor(pcId, appId, display, caps, false);
    avSettings->beginSessionWithResolved(resolved);
    return resolved;
}

} // namespace dish::qml
