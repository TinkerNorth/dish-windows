// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/PlayViewMaps.h"

#include "Network/MoonlightSession.h"
#include "Network/WifiConnection.h"
#include "core/library/FallbackArt.h"
#include "core/model/Protocol.h"
#include "core/moonlight/HostVendor.h"
#include "core/screen/StreamDiagnostics.h"
#include "qml/ConnectionMaps.h"
#include "qml/MultiStreamMaps.h"

#include <QDateTime>
#include <QLocale>
#include <QUrl>

namespace dish::qml {

namespace {

QString cardStatusToken(dish::screen::CardStatus s) {
    switch (s) {
    case dish::screen::CardStatus::StoppedResponding:
        return QStringLiteral("stoppedResponding");
    case dish::screen::CardStatus::NotConnected:
        return QStringLiteral("notConnected");
    case dish::screen::CardStatus::Connecting:
        return QStringLiteral("connecting");
    case dish::screen::CardStatus::PcBusy:
        return QStringLiteral("pcBusy");
    case dish::screen::CardStatus::PcConnectionLost:
        return QStringLiteral("connectionLost");
    case dish::screen::CardStatus::Offline:
        return QStringLiteral("offline");
    case dish::screen::CardStatus::NeedsPairing:
        return QStringLiteral("needsPairing");
    case dish::screen::CardStatus::IdentityChanged:
        return QStringLiteral("identityChanged");
    case dish::screen::CardStatus::UpdateSatellite:
        return QStringLiteral("updateSatellite");
    case dish::screen::CardStatus::UpdateDish:
        return QStringLiteral("updateDish");
    case dish::screen::CardStatus::ScreenOffOnPc:
        return QStringLiteral("screenOffOnPc");
    case dish::screen::CardStatus::ScreenNotSupported:
        return QStringLiteral("screenNotSupported");
    case dish::screen::CardStatus::ScreenNotAvailable:
        return QStringLiteral("screenNotAvailable");
    case dish::screen::CardStatus::NeedsSatelliteForScreen:
        return QStringLiteral("needsSatelliteForScreen");
    case dish::screen::CardStatus::Starting:
        return QStringLiteral("starting");
    case dish::screen::CardStatus::ShowingHere:
        return QStringLiteral("showingHere");
    case dish::screen::CardStatus::OnCastTarget:
        return QStringLiteral("onCastTarget");
    case dish::screen::CardStatus::OnAnotherDevice:
        return QStringLiteral("onAnotherDevice");
    case dish::screen::CardStatus::CouldNotStart:
        return QStringLiteral("couldNotStart");
    case dish::screen::CardStatus::CouldNotShowScreen:
        return QStringLiteral("couldNotShowScreen");
    case dish::screen::CardStatus::CastTargetGone:
        return QStringLiteral("castTargetGone");
    case dish::screen::CardStatus::StreamConnectionLost:
        return QStringLiteral("streamConnectionLost");
    case dish::screen::CardStatus::Stopped:
        return QStringLiteral("stopped");
    case dish::screen::CardStatus::AdminStopped:
        return QStringLiteral("adminStopped");
    case dish::screen::CardStatus::AppClosed:
        return QStringLiteral("appClosed");
    case dish::screen::CardStatus::Ready:
        return QStringLiteral("ready");
    }
    return QStringLiteral("ready");
}

QString cardMarkToken(dish::screen::CardMark m) {
    switch (m) {
    case dish::screen::CardMark::Triangle:
        return QStringLiteral("triangle");
    case dish::screen::CardMark::Ring:
        return QStringLiteral("ring");
    case dish::screen::CardMark::Spinner:
        return QStringLiteral("spinner");
    case dish::screen::CardMark::Dot:
        return QStringLiteral("dot");
    case dish::screen::CardMark::Cross:
        return QStringLiteral("cross");
    }
    return QStringLiteral("ring");
}

QString cardToneToken(dish::screen::CardTone t) {
    switch (t) {
    case dish::screen::CardTone::Muted:
        return QStringLiteral("muted");
    case dish::screen::CardTone::Primary:
        return QStringLiteral("primary");
    case dish::screen::CardTone::Success:
        return QStringLiteral("success");
    case dish::screen::CardTone::Warning:
        return QStringLiteral("warning");
    case dish::screen::CardTone::Error:
        return QStringLiteral("error");
    }
    return QStringLiteral("primary");
}

QString cardFixToken(dish::screen::CardFix f) {
    switch (f) {
    case dish::screen::CardFix::None:
        return {};
    case dish::screen::CardFix::TryAgain:
        return QStringLiteral("tryAgain");
    case dish::screen::CardFix::ReconnectNow:
        return QStringLiteral("reconnectNow");
    case dish::screen::CardFix::PairAgain:
        return QStringLiteral("pairAgain");
    case dish::screen::CardFix::PairAgainTonal:
        return QStringLiteral("pairAgainTonal");
    case dish::screen::CardFix::HowToUpdate:
        return QStringLiteral("howToUpdate");
    case dish::screen::CardFix::UpdateDish:
        return QStringLiteral("updateDish");
    }
    return {};
}

reducer::PlayMenuFix playMenuFixOf(dish::screen::CardFix f) {
    switch (f) {
    case dish::screen::CardFix::None:
        return reducer::PlayMenuFix::None;
    case dish::screen::CardFix::TryAgain:
        return reducer::PlayMenuFix::TryAgain;
    case dish::screen::CardFix::ReconnectNow:
        return reducer::PlayMenuFix::ReconnectNow;
    case dish::screen::CardFix::PairAgain:
    case dish::screen::CardFix::PairAgainTonal:
        return reducer::PlayMenuFix::PairAgain;
    case dish::screen::CardFix::HowToUpdate:
        return reducer::PlayMenuFix::HowToUpdate;
    case dish::screen::CardFix::UpdateDish:
        return reducer::PlayMenuFix::UpdateDish;
    }
    return reducer::PlayMenuFix::None;
}

QString playContextActionToken(reducer::PlayContextAction a) {
    switch (a) {
    case reducer::PlayContextAction::Open:
        return QStringLiteral("open");
    case reducer::PlayContextAction::ShowHere:
        return QStringLiteral("showHere");
    case reducer::PlayContextAction::SoundHere:
        return QStringLiteral("soundHere");
    case reducer::PlayContextAction::SoundWithScreen:
        return QStringLiteral("soundWithScreen");
    case reducer::PlayContextAction::Stop:
        return QStringLiteral("stop");
    case reducer::PlayContextAction::ReconnectNow:
        return QStringLiteral("reconnectNow");
    case reducer::PlayContextAction::PairAgain:
        return QStringLiteral("pairAgain");
    case reducer::PlayContextAction::TryAgain:
        return QStringLiteral("tryAgain");
    case reducer::PlayContextAction::HowToUpdate:
        return QStringLiteral("howToUpdate");
    case reducer::PlayContextAction::UpdateDish:
        return QStringLiteral("updateDish");
    }
    return {};
}

QString screenSectionStateToken(dish::screen::ScreenSectionState s) {
    switch (s) {
    case dish::screen::ScreenSectionState::Allowed:
        return QStringLiteral("allowed");
    case dish::screen::ScreenSectionState::ScreenOffOnPc:
        return QStringLiteral("screenOffOnPc");
    case dish::screen::ScreenSectionState::ScreenNotSupported:
        return QStringLiteral("screenNotSupported");
    case dish::screen::ScreenSectionState::ScreenNotAvailable:
        return QStringLiteral("screenNotAvailable");
    case dish::screen::ScreenSectionState::NeedsSatelliteForScreen:
        return QStringLiteral("needsSatelliteForScreen");
    case dish::screen::ScreenSectionState::NotAvailable:
        return QStringLiteral("notAvailable");
    }
    return QStringLiteral("notAvailable");
}

QString pillSoundActionToken(dish::screen::PillSoundAction a) {
    switch (a) {
    case dish::screen::PillSoundAction::None:
        return QStringLiteral("none");
    case dish::screen::PillSoundAction::Mute:
        return QStringLiteral("mute");
    case dish::screen::PillSoundAction::Unmute:
        return QStringLiteral("unmute");
    case dish::screen::PillSoundAction::SoundWithScreen:
        return QStringLiteral("soundWithScreen");
    case dish::screen::PillSoundAction::SoundHere:
        return QStringLiteral("soundHere");
    case dish::screen::PillSoundAction::SoundNotSupported:
        return QStringLiteral("soundNotSupported");
    }
    return QStringLiteral("none");
}

dish::screen::TelemetryAudioState telemetryAudioStateFor(const composer::PlayWindowView& snap) {
    if (!snap.hostSoundSupported) { return dish::screen::TelemetryAudioState::NoSound; }
    if (snap.userLocalSoundMuted) { return dish::screen::TelemetryAudioState::Off; }
    if (snap.audioOn == dish::screen::PlaceKind::Self &&
        snap.audioRoute != dish::screen::AudioRoute::None) {
        return dish::screen::TelemetryAudioState::On;
    }
    if (snap.audioRoute == dish::screen::AudioRoute::None) {
        return dish::screen::TelemetryAudioState::Off;
    }
    if (snap.audioOn == dish::screen::PlaceKind::Other ||
        snap.audioOn == dish::screen::PlaceKind::Cast) {
        return dish::screen::TelemetryAudioState::Elsewhere;
    }
    return dish::screen::TelemetryAudioState::Off;
}

QString telemetryAudioToken(dish::screen::TelemetryAudioState s) {
    switch (s) {
    case dish::screen::TelemetryAudioState::On:
        return QStringLiteral("on");
    case dish::screen::TelemetryAudioState::Off:
        return QStringLiteral("off");
    case dish::screen::TelemetryAudioState::Elsewhere:
        return QStringLiteral("elsewhere");
    case dish::screen::TelemetryAudioState::NoSound:
        return QStringLiteral("noSound");
    }
    return QStringLiteral("noSound");
}

dish::screen::PcLinkStatus pcLinkStatusFor(const composer::ConnectionRow& row) {
    if (row.compat == reducer::ProtocolCompat::SatelliteUpdateRequired) {
        return dish::screen::PcLinkStatus::UpdateSatellite;
    }
    if (row.compat == reducer::ProtocolCompat::DishUpdateRequired) {
        return dish::screen::PcLinkStatus::UpdateDish;
    }
    if (row.identityChanged) { return dish::screen::PcLinkStatus::IdentityChanged; }
    if (row.serverBusy) { return dish::screen::PcLinkStatus::PcBusy; }
    switch (row.live) {
    case reducer::UiLinkState::Connected:
        return dish::screen::PcLinkStatus::Connected;
    case reducer::UiLinkState::Unstable:
        return dish::screen::PcLinkStatus::Faltering;
    case reducer::UiLinkState::Connecting:
        return dish::screen::PcLinkStatus::Connecting;
    case reducer::UiLinkState::Ready:
        return dish::screen::PcLinkStatus::NotConnected;
    case reducer::UiLinkState::Stale:
        return dish::screen::PcLinkStatus::NeedsPairing;
    case reducer::UiLinkState::Saved:
        if (row.lastCloseReason >= 0) { return dish::screen::PcLinkStatus::ConnectionLost; }
        return dish::screen::PcLinkStatus::Offline;
    case reducer::UiLinkState::Found:
        return dish::screen::PcLinkStatus::NeedsPairing;
    }
    return dish::screen::PcLinkStatus::Offline;
}

dish::screen::ScreenGrantInput screenGrantInputFor(const net::WifiConnection* conn) {
    dish::screen::ScreenGrantInput g;
    if (conn == nullptr) { return g; }
    g.protocolSpeaksScreen = conn->settledProtocolVersion() >= proto::kProtocolVersionScreen;
    g.hostScreenSupported = conn->hostScreenSupported();
    g.hostSoundSupported = conn->hostSoundSupported();
    g.grantAsked = conn->screenGrantAsked();
    g.granted = conn->screenGranted();
    g.denyReason = conn->screenDenyReason().toStdString();
    return g;
}

dish::screen::ScreenStateInput screenStateInputFor(const composer::PcScreenView& snap) {
    dish::screen::ScreenStateInput st;
    st.holdsViewer = snap.holdsViewer;
    st.localPictureEnding = snap.localPictureEnding;
    if (!snap.hasLiveState) { return st; }

    const models::ScreenStateDto& dto = snap.liveState;
    if (dto.app.has_value()) {
        st.currentAppId = dto.app->id.toStdString();
        st.currentAppState = dish::screen::parseAppRunState(dto.app->state.toStdString());
    }
    st.videoOn = dish::screen::parsePlaceKind(dto.video.on.toStdString());
    st.castTargetName = dto.video.name.toStdString();
    st.castSentBy = dish::screen::parseSentBy(dto.video.sentBy.toStdString());
    st.audioOn = dish::screen::parsePlaceKind(dto.audio.on.toStdString());
    st.audioRoute = dish::screen::parseAudioRoute(dto.audio.route.toStdString());
    if (dto.ended.has_value()) {
        st.hasEnded = true;
        st.endedWhat = dish::screen::parseEndedWhat(dto.ended->what.toStdString());
        st.endedReason = dish::screen::endReasonFromName(dto.ended->reason.toStdString());
    }
    return st;
}

QString pipelineDisplayToken(dish::screen::PipelineDisplayKind kind) {
    switch (kind) {
    case dish::screen::PipelineDisplayKind::VirtualDisplay:
        return QStringLiteral("virtualDisplay");
    case dish::screen::PipelineDisplayKind::PhysicalMonitor:
        return QStringLiteral("physicalMonitor");
    case dish::screen::PipelineDisplayKind::Unknown:
        break;
    }
    return {};
}

QString pipelineDynamicRangeToken(dish::screen::PipelineDynamicRange range) {
    switch (range) {
    case dish::screen::PipelineDynamicRange::Hdr10:
        return QStringLiteral("hdr10");
    case dish::screen::PipelineDynamicRange::Sdr:
        return QStringLiteral("sdr");
    case dish::screen::PipelineDynamicRange::Unknown:
        break;
    }
    return {};
}

QString pipelineSoundToken(dish::screen::PipelineSoundKind kind) {
    switch (kind) {
    case dish::screen::PipelineSoundKind::VirtualSound:
        return QStringLiteral("virtualSound");
    case dish::screen::PipelineSoundKind::SharedSpeakers:
        return QStringLiteral("sharedSpeakers");
    case dish::screen::PipelineSoundKind::Unknown:
        break;
    }
    return {};
}

dish::screen::HostPipelineInput hostPipelineInputFor(const net::WifiConnection* conn,
                                                     const composer::PcScreenView& snap,
                                                     bool hostSoundSupported) {
    dish::screen::HostPipelineInput in;
    in.capsHostSoundSupported = hostSoundSupported;
    if (conn != nullptr) {
        const auto& scr = conn->hostScreenCapabilities();
        const auto& snd = conn->hostSoundCapabilities();
        in.capsDisplayStrategyActive = scr.strategyActive.toStdString();
        in.capsDisplayStrategyConfigured = scr.strategyConfigured.toStdString();
        in.capsHdrMode = scr.hdrMode.toStdString();
        in.capsHdr10Supported = scr.hdr10Supported;
        in.capsHdrActive = scr.hdrActive;
        in.capsSoundStrategyActive = snd.strategyActive.toStdString();
        in.capsSoundStrategyConfigured = snd.strategyConfigured.toStdString();
        in.capsSoftwareEncoder = scr.softwareEncoder;
        in.hasHostMetadata = scr.hasStrategyMetadata || snd.hasStrategyMetadata;
    }
    if (snap.hasLiveState && snap.liveState.stream.has_value()) {
        const auto& stream = *snap.liveState.stream;
        if (stream.video.has_value()) {
            in.streamDisplayMode = stream.video->displayMode.toStdString();
            in.streamHdr = stream.video->hdr.toStdString();
        }
        if (stream.audio.has_value()) {
            in.streamSoundStrategy = stream.audio->soundStrategy.toStdString();
        }
        if (stream.telemetry.has_value()) {
            const auto& t = *stream.telemetry;
            if (!t.displayMode.isEmpty()) { in.streamDisplayMode = t.displayMode.toStdString(); }
            if (!t.strategyActive.isEmpty()) {
                in.streamStrategyActive = t.strategyActive.toStdString();
            }
            if (!t.hdr.isEmpty()) { in.streamHdr = t.hdr.toStdString(); }
            if (!t.soundStrategyActive.isEmpty()) {
                in.streamSoundStrategy = t.soundStrategyActive.toStdString();
            }
            if (t.hasSoftwareEncoder) { in.streamSoftwareEncoder = t.softwareEncoder; }
        }
    }
    return in;
}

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
    m[QStringLiteral("playtimeText")] =
        QString::fromStdString(dish::library::formatPlaytimeMinutes(e.playtimeMinutes));
    m[QStringLiteral("sizeOnDiskBytes")] = static_cast<qulonglong>(e.sizeOnDiskBytes);
    m[QStringLiteral("sizeText")] =
        QString::fromStdString(dish::library::formatInstallSizeBytes(e.sizeOnDiskBytes));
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

QVariantMap buildMoonlightPlayWindowState(const MoonlightPlayWindowInput& in) {
    QVariantMap out;
    out[QStringLiteral("open")] = true;
    out[QStringLiteral("pcId")] = in.pcId;
    out[QStringLiteral("pcLabel")] = in.pcLabel;
    out[QStringLiteral("appId")] = in.appId;
    out[QStringLiteral("appKind")] = QStringLiteral("game");
    out[QStringLiteral("appName")] = in.appName.isEmpty() ? in.pcLabel : in.appName;

    const bool isLive = in.phase.has_value() && (*in.phase == moonlight::SessionPhase::Streaming ||
                                                 *in.phase == moonlight::SessionPhase::Faltering);
    const int vidW = in.hasFrame ? in.frameWidth
                                 : (in.session != nullptr ? in.session->activeAnnounce().width : 0);
    const int vidH = in.hasFrame
                         ? in.frameHeight
                         : (in.session != nullptr ? in.session->activeAnnounce().height : 0);
    const int liveFps = in.counters.shownPerSecond;
    const int vidFps =
        liveFps > 0 ? liveFps : (in.session != nullptr ? in.session->activeAnnounce().fps : 60);
    const bool hdrActive =
        in.hasFrame ? in.frameHdr10 : (in.session != nullptr && in.session->activeAnnounce().hdr10);
    const auto decodeUs = static_cast<qulonglong>(in.counters.decodeUs);
    const auto bitsPerSecond = static_cast<qulonglong>(in.counters.bitsPerSecond);
    const QString codec = in.session != nullptr
                              ? QString::fromStdString(in.session->activeVideoCodec())
                              : QStringLiteral("h264");
    const int channels = in.displayAudioChannels > 0 ? in.displayAudioChannels : 2;

    out[QStringLiteral("appStarting")] = !isLive || !in.hasFrame;
    out[QStringLiteral("hasFirstFrame")] = in.hasFrame;
    out[QStringLiteral("viewerStalled")] =
        in.phase.has_value() && *in.phase == moonlight::SessionPhase::Faltering;
    out[QStringLiteral("cannotCapture")] = false;
    out[QStringLiteral("closingApp")] = false;
    out[QStringLiteral("stillRunningTransient")] = false;
    out[QStringLiteral("appStillRunning")] = false;
    out[QStringLiteral("stillRunningAppId")] = QString();
    out[QStringLiteral("stillRunningAppName")] = QString();
    out[QStringLiteral("soundFailedTransient")] = false;
    out[QStringLiteral("soundOffTransient")] = false;
    out[QStringLiteral("applyingSettings")] = false;
    out[QStringLiteral("switchingSettings")] = in.switchingSettings;
    out[QStringLiteral("mutedLocally")] = in.soundMuted;
    out[QStringLiteral("userLocalSoundMuted")] = in.soundMuted;
    out[QStringLiteral("hostSoundSupported")] = true;
    out[QStringLiteral("isSatellite")] = false;
    out[QStringLiteral("audioReceiving")] = isLive && !in.soundMuted;
    out[QStringLiteral("soundPlaying")] = isLive && !in.soundMuted;
    out[QStringLiteral("soundChannels")] = channels;
    out[QStringLiteral("soundCapturedChannels")] = 0;
    out[QStringLiteral("soundRecovering")] = false;
    out[QStringLiteral("soundStrategyLockedByHost")] = false;
    out[QStringLiteral("soundOutputDeviceName")] = QString();
    out[QStringLiteral("soundOutputDeviceChannels")] = channels;
    out[QStringLiteral("v8AudioRoute")] =
        in.soundMuted ? QStringLiteral("off") : QStringLiteral("with_stream");
    out[QStringLiteral("v8AudioSource")] = QStringLiteral("system_default");
    out[QStringLiteral("pillSoundAction")] =
        in.soundMuted ? QStringLiteral("unmute") : QStringLiteral("mute");
    out[QStringLiteral("soundAction")] = QStringLiteral("audioStream");
    out[QStringLiteral("showCloseApp")] = true;
    out[QStringLiteral("pictureFigures")] =
        QString::fromStdString(dish::screen::formatPictureFigures(vidW, vidH, vidFps, decodeUs));
    out[QStringLiteral("hdrActive")] = hdrActive;

    dish::screen::TelemetryHudInput hudIn{};
    hudIn.width = vidW;
    hudIn.height = vidH;
    hudIn.fps = vidFps;
    hudIn.codec = codec.toStdString();
    hudIn.captureStrategy = "gamestream";
    hudIn.decodeUs = decodeUs;
    hudIn.latencyUs = decodeUs;
    hudIn.bitsPerSecond = bitsPerSecond;
    hudIn.audio = in.soundMuted ? dish::screen::TelemetryAudioState::Off
                                : dish::screen::TelemetryAudioState::On;
    const auto hudLines = dish::screen::formatTelemetryHud(hudIn);

    out[QStringLiteral("videoWidth")] = vidW;
    out[QStringLiteral("videoHeight")] = vidH;
    out[QStringLiteral("videoFps")] = vidFps;
    out[QStringLiteral("codec")] = codec;
    out[QStringLiteral("captureStrategy")] = QStringLiteral("gamestream");
    out[QStringLiteral("latencyUs")] = static_cast<qulonglong>(decodeUs);
    out[QStringLiteral("roundTripUs")] = static_cast<qulonglong>(0ULL);
    out[QStringLiteral("decodeUs")] = static_cast<qulonglong>(decodeUs);
    out[QStringLiteral("bitsPerSecond")] = static_cast<qulonglong>(bitsPerSecond);
    out[QStringLiteral("hasLossSample")] = false;
    out[QStringLiteral("lossPercent")] = 0.0;
    out[QStringLiteral("audioTelemetryState")] =
        in.soundMuted ? QStringLiteral("muted") : QStringLiteral("on");
    out[QStringLiteral("telemetryLine1")] = QString::fromStdString(hudLines.resolutionFps);
    out[QStringLiteral("telemetryLine2")] = QString::fromStdString(hudLines.codecStrategy);
    out[QStringLiteral("telemetryLine3")] = QString::fromStdString(hudLines.latency);
    out[QStringLiteral("telemetryLine4")] = QString::fromStdString(hudLines.bitrateLossAudio);
    out[QStringLiteral("telemetryCompact")] = QStringLiteral("%1 · %2").arg(
        QString::fromStdString(hudLines.resolutionFps), QString::fromStdString(hudLines.latency));
    out[QStringLiteral("telemetryHudMode")] = in.telemetryHudMode;
    out[QStringLiteral("sessionInputMode")] = in.sessionInputMode;
    out[QStringLiteral("pointerLocked")] = in.pointerLocked;
    out[QStringLiteral("framePacingMode")] = in.framePacingMode;
    out[QStringLiteral("switchableApps")] = in.switchableApps;
    out[QStringLiteral("canSyncClipboard")] = in.canSyncClipboard;
    out[QStringLiteral("reconfigureNotice")] = QString();
    out[QStringLiteral("multiStream")] = false;
    out[QStringLiteral("myRole")] = QStringLiteral("admin");
    out[QStringLiteral("myStreamId")] = QString();
    out[QStringLiteral("myInputPolicy")] = QStringLiteral("interactive");
    out[QStringLiteral("myInputPolicyLabel")] =
        inputPolicyDisplayLabel(QStringLiteral("interactive"));
    out[QStringLiteral("activeViewerCount")] = 1;
    dish::screen::StreamDiagnosticInput diagIn{};
    diagIn.viewerStalled = in.phase.has_value() && *in.phase == moonlight::SessionPhase::Faltering;
    const auto diag = dish::screen::classifyStreamDiagnostic(diagIn);
    out[QStringLiteral("diagnosticCode")] =
        QString::fromLatin1(diag.code.data(), static_cast<qsizetype>(diag.code.size()));
    out[QStringLiteral("diagnosticAction")] = static_cast<int>(diag.primaryAction);
    return out;
}

QVariantMap buildSatellitePlayWindowState(const SatellitePlayWindowInput& in) {
    QVariantMap out;
    const auto& snap = in.snap;
    out[QStringLiteral("open")] = snap.open;
    out[QStringLiteral("pcId")] = snap.pcId;
    out[QStringLiteral("pcLabel")] = in.pcLabel;
    out[QStringLiteral("appId")] = snap.appId;
    out[QStringLiteral("appKind")] = snap.appKind;
    out[QStringLiteral("appName")] = snap.appName;
    out[QStringLiteral("appStarting")] = snap.appStarting;
    out[QStringLiteral("hasFirstFrame")] = snap.hasFirstFrame;
    out[QStringLiteral("viewerStalled")] = snap.viewerStalled;
    out[QStringLiteral("cannotCapture")] = snap.cannotCapture;
    out[QStringLiteral("closingApp")] = snap.closingApp;
    out[QStringLiteral("stillRunningTransient")] = snap.stillRunningTransient;
    out[QStringLiteral("appStillRunning")] = snap.appStillRunning;
    out[QStringLiteral("stillRunningAppId")] = snap.stillRunningAppId;
    out[QStringLiteral("stillRunningAppName")] = snap.stillRunningAppName;
    out[QStringLiteral("soundFailedTransient")] = snap.soundFailedTransient;
    out[QStringLiteral("soundOffTransient")] = snap.soundOffTransient;
    out[QStringLiteral("applyingSettings")] = snap.applyingSettings;
    out[QStringLiteral("switchingSettings")] = snap.switchingSettings;
    out[QStringLiteral("reconfigureNotice")] = snap.reconfigureNotice;
    out[QStringLiteral("mutedLocally")] = snap.mutedLocally || snap.userLocalSoundMuted;
    out[QStringLiteral("userLocalSoundMuted")] = snap.userLocalSoundMuted;
    out[QStringLiteral("hostSoundSupported")] = snap.hostSoundSupported;
    out[QStringLiteral("isSatellite")] = true;
    out[QStringLiteral("audioReceiving")] = snap.audioReceiving;
    out[QStringLiteral("soundPlaying")] = snap.soundPlaying;
    out[QStringLiteral("soundChannels")] = snap.soundChannels;
    out[QStringLiteral("soundCapturedChannels")] = snap.soundCapturedChannels;
    const int effChannels = snap.soundChannels > 0 ? snap.soundChannels : 2;
    const int defaultOpusKbps =
        effChannels >= 8 ? 320 : (effChannels >= 6 ? 256 : (effChannels == 1 ? 80 : 128));
    out[QStringLiteral("soundBitrateKbps")] =
        snap.soundBitrateKbps > 0 ? snap.soundBitrateKbps : defaultOpusKbps;
    out[QStringLiteral("soundStrategyActive")] = snap.soundStrategyActive;
    out[QStringLiteral("soundStrategyLockedByHost")] = snap.soundStrategyLockedByHost;
    out[QStringLiteral("soundRecovering")] = snap.soundRecovering;
    out[QStringLiteral("soundOutputDeviceName")] = snap.soundOutputDeviceName;
    out[QStringLiteral("soundOutputDeviceChannels")] = snap.soundOutputDeviceChannels;
    out[QStringLiteral("v8AudioRoute")] = snap.v8AudioRoute;
    out[QStringLiteral("v8AudioSource")] =
        snap.v8AudioSource.isEmpty() ? QStringLiteral("system_default") : snap.v8AudioSource;
    out[QStringLiteral("hostSoundPeriodMs")] = snap.hostSoundPeriodMs;
    out[QStringLiteral("soundWaitingFrames")] = snap.soundWaitingFrames;
    out[QStringLiteral("soundWantedFrames")] = snap.soundWantedFrames;
    out[QStringLiteral("soundEnginePeriodFrames")] = snap.soundEnginePeriodFrames;
    out[QStringLiteral("soundUsedAudioClient3")] = snap.soundUsedAudioClient3;
    out[QStringLiteral("soundUnderruns")] = snap.soundUnderruns;
    out[QStringLiteral("audioPlace")] = snap.audioPlace;
    out[QStringLiteral("audioCastName")] = snap.audioCastName;
    out[QStringLiteral("audioRoute")] =
        snap.audioRoute == dish::screen::AudioRoute::None
            ? QStringLiteral("none")
            : (snap.audioRoute == dish::screen::AudioRoute::Device ? QStringLiteral("device")
                                                                   : QStringLiteral("picture"));
    const auto menu = dish::screen::derivePlayPillMenu(
        snap.audioRoute, snap.audioOn, snap.hostSoundSupported, /*isFullScreen=*/false,
        snap.appId.toStdString(), snap.appKind.toStdString(), snap.mutedLocally);
    out[QStringLiteral("pillSoundAction")] = pillSoundActionToken(menu.soundAction);
    out[QStringLiteral("soundAction")] = QStringLiteral("audioStream");
    out[QStringLiteral("showCloseApp")] = menu.showCloseApp;
    out[QStringLiteral("pictureFigures")] =
        QString::fromStdString(dish::screen::formatPictureFigures(snap.videoWidth, snap.videoHeight,
                                                                  snap.videoFps, snap.latencyUs));
    out[QStringLiteral("hdrActive")] = snap.hdrActive;

    const auto audioTelemetry = telemetryAudioStateFor(snap);
    dish::screen::TelemetryHudInput hudIn{};
    hudIn.width = snap.videoWidth;
    hudIn.height = snap.videoHeight;
    hudIn.fps = snap.videoFps;
    hudIn.codec = snap.codec.toStdString();
    hudIn.captureStrategy = snap.captureStrategy.toStdString();
    hudIn.latencyUs = snap.latencyUs;
    hudIn.roundTripUs = snap.roundTripUs;
    hudIn.decodeUs = snap.decodeUs;
    hudIn.bitsPerSecond = snap.bitsPerSecond;
    hudIn.hasLossSample = snap.hasLossSample;
    hudIn.lossPercent = snap.lossPercent;
    hudIn.audio = audioTelemetry;
    const auto hudLines = dish::screen::formatTelemetryHud(hudIn);

    out[QStringLiteral("videoWidth")] = snap.videoWidth;
    out[QStringLiteral("videoHeight")] = snap.videoHeight;
    out[QStringLiteral("videoFps")] = snap.videoFps;
    out[QStringLiteral("codec")] = snap.codec;
    out[QStringLiteral("captureStrategy")] = snap.captureStrategy;
    out[QStringLiteral("latencyUs")] = static_cast<qulonglong>(snap.latencyUs);
    out[QStringLiteral("roundTripUs")] = static_cast<qulonglong>(snap.roundTripUs);
    out[QStringLiteral("decodeUs")] = static_cast<qulonglong>(snap.decodeUs);
    out[QStringLiteral("bitsPerSecond")] = static_cast<qulonglong>(snap.bitsPerSecond);
    out[QStringLiteral("hasLossSample")] = snap.hasLossSample;
    out[QStringLiteral("lossPercent")] = snap.lossPercent;
    out[QStringLiteral("audioTelemetryState")] = telemetryAudioToken(audioTelemetry);
    out[QStringLiteral("telemetryLine1")] = QString::fromStdString(hudLines.resolutionFps);
    out[QStringLiteral("telemetryLine2")] = QString::fromStdString(hudLines.codecStrategy);
    out[QStringLiteral("telemetryLine3")] = QString::fromStdString(hudLines.latency);
    out[QStringLiteral("telemetryLine4")] = QString::fromStdString(hudLines.bitrateLossAudio);
    out[QStringLiteral("telemetryCompact")] = QStringLiteral("%1 · %2").arg(
        QString::fromStdString(hudLines.resolutionFps), QString::fromStdString(hudLines.latency));
    out[QStringLiteral("telemetryHudMode")] = in.telemetryHudMode;
    out[QStringLiteral("sessionInputMode")] = in.sessionInputMode;
    out[QStringLiteral("pointerLocked")] = in.pointerLocked;
    out[QStringLiteral("framePacingMode")] = in.framePacingMode;
    out[QStringLiteral("switchableApps")] = in.switchableApps;
    out[QStringLiteral("canSyncClipboard")] = in.canSyncClipboard;
    out[QStringLiteral("multiStream")] = snap.multiStream;
    out[QStringLiteral("myRole")] = snap.myRole.isEmpty() ? QStringLiteral("guest") : snap.myRole;
    out[QStringLiteral("myStreamId")] = snap.myStreamId;
    out[QStringLiteral("myInputPolicy")] =
        snap.myInputPolicy.isEmpty() ? QStringLiteral("interactive") : snap.myInputPolicy;
    out[QStringLiteral("myInputPolicyLabel")] =
        inputPolicyDisplayLabel(out[QStringLiteral("myInputPolicy")].toString());
    out[QStringLiteral("activeViewerCount")] = snap.activeViewerCount;
    dish::screen::StreamDiagnosticInput diagIn{};
    diagIn.cannotCapture = snap.cannotCapture;
    diagIn.viewerStalled = snap.viewerStalled;
    diagIn.lossPercent = snap.hasLossSample ? snap.lossPercent : 0.0;
    const auto diag = dish::screen::classifyStreamDiagnostic(diagIn);
    out[QStringLiteral("diagnosticCode")] =
        QString::fromLatin1(diag.code.data(), static_cast<qsizetype>(diag.code.size()));
    out[QStringLiteral("diagnosticAction")] = static_cast<int>(diag.primaryAction);
    return out;
}

QVariantMap buildSatellitePlayCard(const SatellitePlayCardInput& in) {
    const QString pcId = QString::fromStdString(in.row.id);
    const auto linkStatus = pcLinkStatusFor(in.row);
    const auto grant = screenGrantInputFor(in.conn);
    const auto stIn = screenStateInputFor(in.snap);
    const auto decision = dish::screen::derivePlayCard(
        linkStatus, grant, stIn, in.snap.pendingAppId.has_value(), /*isTv=*/false);

    const QList<models::ScreenAppDto>& appsSrc =
        in.snap.hasLiveState && !in.snap.liveState.apps.isEmpty() ? in.snap.liveState.apps
                                                                  : in.snap.rememberedApps;
    const QString currentAppId = in.snap.hasLiveState && in.snap.liveState.app.has_value()
                                     ? in.snap.liveState.app->id
                                     : QString();
    const QString closingAppId = in.snap.closingApp ? in.snap.closingAppId : QString();
    const QString stillRunningAppId =
        in.snap.appStillRunning ? in.snap.stillRunningAppId : QString();

    reducer::PlayMenuState menuState;
    menuState.fix = playMenuFixOf(decision.fix);
    const bool picElsewhere = stIn.videoOn == dish::screen::PlaceKind::Cast ||
                              stIn.videoOn == dish::screen::PlaceKind::Other;
    menuState.pictureElsewhere =
        picElsewhere && linkStatus == dish::screen::PcLinkStatus::Connected && grant.granted;
    menuState.faltering = linkStatus == dish::screen::PcLinkStatus::Faltering;
    menuState.showSoundHere = decision.showSoundHere;
    menuState.soundHereEnabled = decision.soundHereEnabled;
    menuState.soundOff = decision.soundOff;
    menuState.hostSoundSupported = grant.hostSoundSupported;
    menuState.showStop = decision.showStop;
    menuState.stopEnabled = decision.stopEnabled;

    QVariantList menuItems;
    for (const auto& mi : reducer::derivePlayContextMenu(menuState)) {
        QVariantMap row;
        row[QStringLiteral("id")] = playContextActionToken(mi.action);
        row[QStringLiteral("group")] = static_cast<int>(mi.group);
        row[QStringLiteral("destructive")] = mi.destructive;
        menuItems.append(row);
    }

    QVariantMap card;
    card[QStringLiteral("id")] = pcId;
    card[QStringLiteral("label")] = QString::fromStdString(in.row.label);
    card[QStringLiteral("ip")] = QString::fromStdString(in.row.ip);
    card[QStringLiteral("udpPort")] = in.row.udpPort;
    card[QStringLiteral("status")] = cardStatusToken(decision.status);
    card[QStringLiteral("mark")] = cardMarkToken(decision.mark);
    card[QStringLiteral("tone")] = cardToneToken(decision.tone);
    card[QStringLiteral("fix")] = cardFixToken(decision.fix);
    card[QStringLiteral("castTargetName")] = QString::fromStdString(decision.castTargetName);
    card[QStringLiteral("tilesEnabled")] = decision.tilesEnabled;
    card[QStringLiteral("showSoundHere")] = decision.showSoundHere;
    card[QStringLiteral("soundHereOn")] = decision.soundHereOn;
    card[QStringLiteral("soundHereEnabled")] = decision.soundHereEnabled;
    card[QStringLiteral("soundNotSupported")] = decision.soundNotSupported;
    card[QStringLiteral("soundOff")] = decision.soundOff;
    card[QStringLiteral("showStop")] = decision.showStop;
    card[QStringLiteral("stopEnabled")] = decision.stopEnabled;
    card[QStringLiteral("pictureSelectedApp")] = decision.pictureSelectedApp;
    card[QStringLiteral("currentAppId")] = currentAppId;
    card[QStringLiteral("videoOn")] =
        in.snap.hasLiveState ? in.snap.liveState.video.on : QStringLiteral("none");
    card[QStringLiteral("audioOn")] =
        in.snap.hasLiveState ? in.snap.liveState.audio.on : QStringLiteral("none");
    card[QStringLiteral("audioRoute")] =
        in.snap.hasLiveState ? in.snap.liveState.audio.route : QStringLiteral("picture");
    card[QStringLiteral("castingLive")] =
        in.snap.hasLiveState && in.snap.liveState.video.on == QLatin1String("cast");
    card[QStringLiteral("castTargetId")] =
        in.snap.hasLiveState ? in.snap.liveState.video.target : QString();
    card[QStringLiteral("overlayMode")] = in.snap.tvOverlayMode;
    card[QStringLiteral("playDestinationKind")] = in.playDestination.value(QStringLiteral("kind"));
    card[QStringLiteral("playDestinationTargetId")] =
        in.playDestination.value(QStringLiteral("targetId"));
    card[QStringLiteral("playDestinationLabel")] =
        in.playDestination.value(QStringLiteral("label"));
    card[QStringLiteral("activeControllerCount")] = in.activeControllerCount;
    card[QStringLiteral("maxControllers")] = in.maxControllers;
    card[QStringLiteral("multiStream")] = in.snap.hasLiveState && in.snap.liveState.multiStream;
    card[QStringLiteral("activeViewerCount")] = in.multiStreamInfo.activeViewerCount;
    card[QStringLiteral("primaryCta")] = streamCtaToken(in.multiStreamInfo.primaryCta);
    card[QStringLiteral("secondaryCta")] = streamCtaToken(in.multiStreamInfo.secondaryCta);
    card[QStringLiteral("showBareStopButton")] = in.multiStreamInfo.showBareStopButton;
    card[QStringLiteral("myRole")] = in.snap.hasLiveState ? in.snap.liveState.myRole : QString();
    QString otherViewerName;
    if (in.snap.hasLiveState) {
        for (const auto& s : in.snap.liveState.streams) {
            if (!s.isSelf && !s.deviceName.isEmpty()) {
                otherViewerName = s.deviceName;
                break;
            }
        }
    }
    card[QStringLiteral("otherActiveViewerName")] = otherViewerName;
    card[QStringLiteral("protocolKind")] = QStringLiteral("satellite");
    card[QStringLiteral("vendorToken")] = QStringLiteral("satellite");
    card[QStringLiteral("vendorDisplayName")] = QStringLiteral("Dish Satellite");
    card[QStringLiteral("canWake")] = in.canWake;
    card[QStringLiteral("apps")] =
        buildAppRows(pcId, appsSrc, currentAppId, decision.pictureSelectedApp, closingAppId,
                     stillRunningAppId, in.customizedApps);
    card[QStringLiteral("contextMenuItems")] = menuItems;
    return card;
}

QVariantMap buildMoonlightPlayCard(const MoonlightPlayCardInput& in) {
    const auto& row = in.row;
    const bool isLive = isMoonlightRowLive(in.sessionToken, row);
    const auto vendorEnum = dish::moonlight::parseVendorWireToken(row.vendorToken.toStdString());
    const QString vendorDisplay =
        QString::fromUtf8(dish::moonlight::vendorDisplayName(vendorEnum).data());

    QVariantList appRows;
    auto makeMoonlightTile = [&](const QString& id, const QString& title, bool hdr) {
        const bool isDesk = title.compare(QLatin1String("Desktop"), Qt::CaseInsensitive) == 0;
        const bool isRunningHere =
            isLive && ((in.moonlightPlayOpen && in.moonlightPlayHostId == row.id &&
                        in.moonlightPlayAppId == id) ||
                       (!in.preferredAppId.isEmpty() && in.preferredAppId == id));
        QVariantMap appRow;
        appRow[QStringLiteral("id")] = id;
        appRow[QStringLiteral("name")] = title.isEmpty() ? id : title;
        appRow[QStringLiteral("kind")] =
            isDesk ? QStringLiteral("desktop") : QStringLiteral("game");
        appRow[QStringLiteral("glyph")] =
            appGlyphFor(id, isDesk ? QStringLiteral("desktop") : QStringLiteral("game"));
        appRow[QStringLiteral("running")] = isRunningHere;
        appRow[QStringLiteral("selected")] = isRunningHere;
        appRow[QStringLiteral("closing")] = false;
        appRow[QStringLiteral("stillRunning")] = false;
        appRow[QStringLiteral("closable")] = isRunningHere && !isDesk;
        appRow[QStringLiteral("isDesktop")] = isDesk;
        appRow[QStringLiteral("hasArt")] = true;
        appRow[QStringLiteral("artCoverUrl")] =
            buildArtProviderUrl(row.id, QStringLiteral("cover"), id, QString());
        appRow[QStringLiteral("hdrSupported")] = hdr;
        appRow[QStringLiteral("hasCustomSettings")] = in.customizedApps.contains(id);
        appRow[QStringLiteral("fallbackMonogram")] = QString::fromStdString(
            dish::library::deterministicFallbackMonogram(title.toStdString()));
        appRow[QStringLiteral("fallbackAccentIndex")] =
            dish::library::deterministicFallbackAccentIndex(id.toStdString());
        return appRow;
    };

    if (!in.cachedApps.isEmpty()) {
        for (const auto& a : in.cachedApps) {
            if (!in.preferredAppId.isEmpty() && a.id == in.preferredAppId) {
                appRows.append(makeMoonlightTile(a.id, a.title, a.hdrSupported));
                break;
            }
        }
        for (const auto& a : in.cachedApps) {
            if (!in.preferredAppId.isEmpty() && a.id == in.preferredAppId) { continue; }
            appRows.append(makeMoonlightTile(a.id, a.title, a.hdrSupported));
        }
    } else if (!in.preferredAppId.isEmpty()) {
        appRows.append(makeMoonlightTile(
            in.preferredAppId,
            in.preferredAppName.isEmpty() ? in.preferredAppId : in.preferredAppName, false));
    }

    QVariantMap card;
    card[QStringLiteral("id")] = row.id;
    card[QStringLiteral("label")] = row.name.isEmpty() ? row.ip : row.name;
    card[QStringLiteral("ip")] = row.ip;
    card[QStringLiteral("udpPort")] = 47989;
    card[QStringLiteral("protocolKind")] = QStringLiteral("moonlight");
    card[QStringLiteral("vendorToken")] =
        row.vendorToken.isEmpty() ? QStringLiteral("sunshine") : row.vendorToken;
    card[QStringLiteral("vendorDisplayName")] = vendorDisplay;
    card[QStringLiteral("status")] =
        isLive ? QStringLiteral("showingHere")
               : (row.discovered ? QStringLiteral("ready") : QStringLiteral("offline"));
    card[QStringLiteral("mark")] =
        isLive ? QStringLiteral("live")
               : (row.discovered ? QStringLiteral("ready") : QStringLiteral("offline"));
    card[QStringLiteral("tone")] =
        isLive ? QStringLiteral("success")
               : (row.discovered ? QStringLiteral("primary") : QStringLiteral("muted"));
    card[QStringLiteral("fix")] = QString();
    card[QStringLiteral("castTargetName")] = QString();
    card[QStringLiteral("tilesEnabled")] = true;
    card[QStringLiteral("showSoundHere")] = false;
    card[QStringLiteral("soundHereOn")] = false;
    card[QStringLiteral("soundHereEnabled")] = false;
    card[QStringLiteral("soundNotSupported")] = false;
    card[QStringLiteral("soundOff")] = false;
    card[QStringLiteral("showStop")] = isLive;
    card[QStringLiteral("stopEnabled")] = isLive;
    card[QStringLiteral("pictureSelectedApp")] = isLive;
    card[QStringLiteral("currentAppId")] = isLive ? row.appName : QString();
    card[QStringLiteral("videoOn")] = isLive ? QStringLiteral("self") : QStringLiteral("none");
    card[QStringLiteral("castingLive")] = false;
    card[QStringLiteral("playDestinationKind")] = QStringLiteral("this_device");
    card[QStringLiteral("playDestinationTargetId")] = QString();
    card[QStringLiteral("playDestinationLabel")] = in.thisDeviceLabel;
    card[QStringLiteral("activeControllerCount")] = in.activeControllerCount;
    card[QStringLiteral("maxControllers")] = in.maxControllers;
    card[QStringLiteral("multiStream")] = false;
    card[QStringLiteral("canWake")] = in.canWake;
    card[QStringLiteral("apps")] = appRows;
    card[QStringLiteral("contextMenuItems")] = QVariantList{};
    return card;
}

QVariantMap buildPcScreenDetail(const PcScreenDetailInput& in) {
    QVariantMap out;
    const QString pcId = QString::fromStdString(in.row.id);
    const auto linkStatus = pcLinkStatusFor(in.row);
    const auto grant = screenGrantInputFor(in.conn);
    const auto stIn = screenStateInputFor(in.snap);
    const auto cardDec = dish::screen::derivePlayCard(
        linkStatus, grant, stIn, in.snap.pendingAppId.has_value(), /*isTv=*/false);
    const auto secDec =
        dish::screen::deriveScreenSection(linkStatus, grant, !in.snap.rememberedApps.isEmpty(),
                                          in.snap.pendingAppId.has_value(), cardDec.status);

    const QList<models::ScreenAppDto>& appsSrc =
        in.snap.hasLiveState && !in.snap.liveState.apps.isEmpty() ? in.snap.liveState.apps
                                                                  : in.snap.rememberedApps;
    const QString currentAppId = in.snap.hasLiveState && in.snap.liveState.app.has_value()
                                     ? in.snap.liveState.app->id
                                     : QString();
    const QString closingAppId = in.snap.closingApp ? in.snap.closingAppId : QString();
    const QString stillRunningAppId =
        in.snap.appStillRunning ? in.snap.stillRunningAppId : QString();

    QVariantList targets;
    targets.reserve(in.snap.castTargets.size());
    for (const auto& t : in.snap.castTargets) {
        QVariantMap row;
        row[QStringLiteral("id")] = t.id;
        row[QStringLiteral("kind")] = t.kind;
        row[QStringLiteral("name")] = t.name;
        row[QStringLiteral("model")] = t.model;
        targets.append(row);
    }

    const bool showingHere = in.playWindowSnap.open && in.playWindowSnap.pcId == pcId;

    out[QStringLiteral("visible")] = true;
    out[QStringLiteral("sectionState")] = screenSectionStateToken(secDec.state);
    out[QStringLiteral("showFullControls")] = secDec.showFullControls;
    out[QStringLiteral("showRememberedApps")] = secDec.showRememberedApps;
    out[QStringLiteral("showPendingStart")] = secDec.showPendingStart;
    out[QStringLiteral("showStatusUnderAllowed")] = secDec.showStatusUnderAllowed;
    out[QStringLiteral("cardStatus")] = cardStatusToken(cardDec.status);
    out[QStringLiteral("cardMark")] = cardMarkToken(cardDec.mark);
    out[QStringLiteral("cardTone")] = cardToneToken(cardDec.tone);
    out[QStringLiteral("castTargetName")] =
        in.snap.hasLiveState ? in.snap.liveState.video.name : QString();
    out[QStringLiteral("castTargetId")] =
        in.snap.hasLiveState ? in.snap.liveState.video.target : QString();
    out[QStringLiteral("castSentBy")] =
        in.snap.hasLiveState ? in.snap.liveState.video.sentBy : QString();
    out[QStringLiteral("videoOn")] =
        in.snap.hasLiveState ? in.snap.liveState.video.on : QStringLiteral("none");
    out[QStringLiteral("audioOn")] =
        in.snap.hasLiveState ? in.snap.liveState.audio.on : QStringLiteral("none");
    out[QStringLiteral("audioRoute")] =
        in.snap.hasLiveState ? in.snap.liveState.audio.route : QStringLiteral("picture");
    out[QStringLiteral("hostSoundSupported")] = grant.hostSoundSupported;
    out[QStringLiteral("showingHere")] = showingHere;
    out[QStringLiteral("pictureFigures")] =
        showingHere ? QString::fromStdString(dish::screen::formatPictureFigures(
                          in.playWindowSnap.videoWidth, in.playWindowSnap.videoHeight,
                          in.playWindowSnap.videoFps, in.playWindowSnap.latencyUs))
                    : QString();
    const auto pipelineDec = dish::screen::deriveHostPipeline(
        hostPipelineInputFor(in.conn, in.snap, grant.hostSoundSupported));
    out[QStringLiteral("hostPipelineVisible")] = pipelineDec.visible;
    out[QStringLiteral("hostPipelineDisplay")] = pipelineDisplayToken(pipelineDec.displayKind);
    out[QStringLiteral("hostPipelineHdr")] = pipelineDynamicRangeToken(pipelineDec.dynamicRange);
    out[QStringLiteral("hostPipelineSound")] = pipelineSoundToken(pipelineDec.soundKind);
    out[QStringLiteral("hostPipelineSoftwareEncoder")] = pipelineDec.softwareEncoder;
    out[QStringLiteral("apps")] =
        buildAppRows(pcId, appsSrc, currentAppId, cardDec.pictureSelectedApp, closingAppId,
                     stillRunningAppId, in.customizedApps);
    out[QStringLiteral("castTargets")] = targets;
    out[QStringLiteral("castSearching")] = in.snap.castTargetsSearching;
    return out;
}

} // namespace dish::qml
