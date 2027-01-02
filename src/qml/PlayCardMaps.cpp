// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/PlayViewMaps.h"

#include "Network/MoonlightControlChannel.h"
#include "Network/MoonlightSession.h"
#include "Network/SatelliteClient.h"
#include "Network/WifiConnection.h"
#include "Util/FallbackMonogram.h"
#include "composer/AppLibraryCoordinator.h"
#include "composer/AudioVideoSettingsController.h"
#include "composer/MediaPipelineSupervisor.h"
#include "composer/MultiStreamController.h"
#include "source/screen/DisplayProbe.h"
#include "source/store/UiPreferenceStore.h"
#include "core/model/Protocol.h"
#include "core/moonlight/HostVendor.h"
#include "core/screen/StreamDiagnostics.h"
#include "qml/ConnectionMaps.h"
#include "qml/MultiStreamMaps.h"

#include <QDateTime>
#include <QLocale>
#include <QUrl>

namespace dish::qml {

namespace detail {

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
    case dish::screen::CardStatus::NotPaired:
        return QStringLiteral("notPaired");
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

dish::screen::PcLinkStatus pcLinkStatusFor(const composer::ConnectionRow& row) {
    if (row.compat == reducer::ProtocolCompat::SatelliteUpdateRequired) {
        return dish::screen::PcLinkStatus::UpdateSatellite;
    }
    if (row.compat == reducer::ProtocolCompat::DishUpdateRequired) {
        return dish::screen::PcLinkStatus::UpdateDish;
    }
    if (row.identityChanged) { return dish::screen::PcLinkStatus::IdentityChanged; }
    if (row.serverBusy) { return dish::screen::PcLinkStatus::PcBusy; }
    if (row.trust == reducer::SatelliteTrust::NotPaired) {
        return dish::screen::PcLinkStatus::NotPaired;
    }
    if (row.trust == reducer::SatelliteTrust::Refused) {
        return dish::screen::PcLinkStatus::NeedsPairing;
    }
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
        return dish::screen::PcLinkStatus::NotPaired;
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

} // namespace detail

namespace {

QString cardFixToken(dish::screen::CardFix f) {
    switch (f) {
    case dish::screen::CardFix::None:
        return {};
    case dish::screen::CardFix::TryAgain:
        return QStringLiteral("tryAgain");
    case dish::screen::CardFix::ReconnectNow:
        return QStringLiteral("reconnectNow");
    case dish::screen::CardFix::Pair:
        return QStringLiteral("pair");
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
    case dish::screen::CardFix::Pair:
        return reducer::PlayMenuFix::Pair;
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
    case reducer::PlayContextAction::Pair:
        return QStringLiteral("pair");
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

} // namespace

QVariantMap buildSatellitePlayCard(const SatellitePlayCardInput& in) {
    const QString pcId = QString::fromStdString(in.row.id);
    const auto linkStatus = detail::pcLinkStatusFor(in.row);
    const auto grant = detail::screenGrantInputFor(in.conn);
    const auto stIn = detail::screenStateInputFor(in.snap);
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
    card[QStringLiteral("status")] = detail::cardStatusToken(decision.status);
    card[QStringLiteral("mark")] = detail::cardMarkToken(decision.mark);
    card[QStringLiteral("tone")] = detail::cardToneToken(decision.tone);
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
    card[QStringLiteral("wakePhase")] =
        in.wakePhase.isEmpty() ? QStringLiteral("idle") : in.wakePhase;
    // D-116 Wake-on-LAN Play card overlay (A36 Waking -> A39 Still waiting, tonal Cancel,
    // disabled tiles; TimedOut offers Try again while offline).
    if (!reducer::isLiveLink(in.row.live)) {
        if (in.wakePhase == QLatin1String("waking") ||
            in.wakePhase == QLatin1String("stillWaiting")) {
            card[QStringLiteral("status")] = in.wakePhase;
            card[QStringLiteral("mark")] = QStringLiteral("spinner");
            card[QStringLiteral("tone")] = QStringLiteral("muted");
            card[QStringLiteral("fix")] = QStringLiteral("cancelWake");
            card[QStringLiteral("tilesEnabled")] = false;
        } else if (in.wakePhase == QLatin1String("timedOut") &&
                   card[QStringLiteral("status")] == QLatin1String("offline")) {
            card[QStringLiteral("fix")] = QStringLiteral("tryAgainWake");
        }
    }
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
        appRow[QStringLiteral("fallbackMonogram")] = dish::library::fallbackMonogram(title);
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
    const bool isReachable = row.discovered || row.probeAnswered;
    card[QStringLiteral("status")] =
        isLive ? QStringLiteral("showingHere")
               : (isReachable ? QStringLiteral("ready") : QStringLiteral("offline"));
    card[QStringLiteral("mark")] =
        isLive ? QStringLiteral("live")
               : (isReachable ? QStringLiteral("ready") : QStringLiteral("offline"));
    card[QStringLiteral("tone")] =
        isLive ? QStringLiteral("success")
               : (isReachable ? QStringLiteral("primary") : QStringLiteral("muted"));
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
    card[QStringLiteral("wakePhase")] =
        in.wakePhase.isEmpty() ? QStringLiteral("idle") : in.wakePhase;
    if (!isLive && !isReachable) {
        if (in.wakePhase == QLatin1String("waking") ||
            in.wakePhase == QLatin1String("stillWaiting")) {
            card[QStringLiteral("status")] = in.wakePhase;
            card[QStringLiteral("mark")] = QStringLiteral("spinner");
            card[QStringLiteral("tone")] = QStringLiteral("muted");
            card[QStringLiteral("fix")] = QStringLiteral("cancelWake");
            card[QStringLiteral("tilesEnabled")] = false;
        } else if (in.wakePhase == QLatin1String("timedOut")) {
            card[QStringLiteral("fix")] = QStringLiteral("tryAgainWake");
            card[QStringLiteral("tilesEnabled")] = false;
        }
    }
    card[QStringLiteral("apps")] = appRows;
    card[QStringLiteral("contextMenuItems")] = QVariantList{};
    return card;
}

QVariantList buildAllPlayCards(const PlayCardsAssemblyInput& in) {
    QVariantList out;
    if (in.multiStream == nullptr) { return out; }
    for (const auto& r : in.satRows) {
        const QString pcId = QString::fromStdString(r.id);
        if (!in.multiStream->isVisibleInSession(pcId)) { continue; }
        SatellitePlayCardInput card;
        card.row = r;
        card.conn = in.wifiConnection ? in.wifiConnection(pcId) : nullptr;
        card.snap = in.multiStream->snapshotFor(pcId);
        card.multiStreamInfo = in.multiStream->multiStreamInfoFor(pcId, false);
        card.playDestination = in.playDestinationFor ? in.playDestinationFor(pcId) : QVariantMap{};
        card.activeControllerCount = in.hostBoundSlotCount ? in.hostBoundSlotCount(pcId) : 0;
        card.maxControllers = in.hostSlotCapacityFor ? in.hostSlotCapacityFor(pcId) : 16;
        card.canWake = in.canWakePc && in.canWakePc(pcId);
        card.wakePhase = in.wakePhaseForPc ? in.wakePhaseForPc(pcId) : QStringLiteral("idle");
        if (in.avSettings != nullptr) {
            card.customizedApps = in.avSettings->customizedAppIdsForPc(pcId);
        }
        out.append(buildSatellitePlayCard(card));
    }
    if (in.moonlight == nullptr) { return out; }
    QSet<QString> satIps;
    QSet<QString> satMacs;
    for (const auto& r : in.satRows) {
        if (!r.ip.empty()) { satIps.insert(QString::fromStdString(r.ip)); }
        const QString mac = in.macAddressForPc
                                ? in.macAddressForPc(QString::fromStdString(r.id)).toUpper()
                                : QString();
        if (!mac.isEmpty()) { satMacs.insert(mac); }
    }
    for (const auto& row : in.moonlight->hostRows()) {
        if (!row.paired) { continue; }
        const QString mac = row.macAddress.toUpper();
        if ((!row.ip.isEmpty() && satIps.contains(row.ip)) ||
            (!mac.isEmpty() && satMacs.contains(mac))) {
            continue;
        }
        MoonlightPlayCardInput card;
        card.row = row;
        card.sessionToken = in.moonlightSessionState ? in.moonlightSessionState(row.id, QString())
                                                     : QStringLiteral("notPaired");
        if (in.library != nullptr) { card.cachedApps = in.library->moonlightApps(row.id); }
        if (card.cachedApps.isEmpty()) {
            card.cachedApps = in.moonlight->cachedAppsForHost(row.id);
        }
        if (const auto hostInfo = in.moonlight->rememberedHostInfo(row.id); hostInfo.has_value()) {
            card.preferredAppId = hostInfo->lastAppId;
            card.preferredAppName = hostInfo->lastAppName;
        }
        card.moonlightPlayOpen = in.moonlightPlayOpen;
        card.moonlightPlayHostId = in.moonlightPlayHostId;
        card.moonlightPlayAppId = in.moonlightPlayAppId;
        card.thisDeviceLabel = in.thisDeviceLabel;
        card.activeControllerCount = in.hostBoundSlotCount ? in.hostBoundSlotCount(row.id) : 0;
        card.maxControllers = in.hostSlotCapacityFor ? in.hostSlotCapacityFor(row.id) : 4;
        card.canWake = in.canWakePc && in.canWakePc(row.id);
        card.wakePhase = in.wakePhaseForPc ? in.wakePhaseForPc(row.id) : QStringLiteral("idle");
        if (in.avSettings != nullptr) {
            card.customizedApps = in.avSettings->customizedAppIdsForPc(row.id);
        }
        out.append(buildMoonlightPlayCard(card));
    }
    return out;
}

} // namespace dish::qml
