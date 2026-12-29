// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/MultiStreamController.h"

#include "Models/Models.h"
#include "source/screen/ScreenSessionCoordinator.h"

#include <QSet>

namespace dish::composer {

MultiStreamController::MultiStreamController(source::screen::ScreenSessionCoordinator* coordinator,
                                             QObject* parent)
    : QObject(parent), coordinator_(coordinator) {}

dish::reducer::MultiStreamPcState
MultiStreamController::buildReducerState(const QString& pcId, bool isMoonlightHost,
                                         bool localPlayOpen) const {
    dish::reducer::MultiStreamPcState out{};
    if (localPlayOpen) { out.phase = dish::reducer::MultiStreamPhase::LiveHere; }
    if (coordinator_ == nullptr || pcId.isEmpty() || isMoonlightHost) { return out; }

    out.speaksV8 = coordinator_->speaksMultiStreamV8(pcId);
    const auto snap = coordinator_->snapshotFor(pcId);
    out.screenGranted = snap.visibleInSession;
    if (!snap.hasLiveState) { return out; }

    const auto& st = snap.liveState;
    const auto cap = st.capacity.value_or(models::ScreenMultiStreamCapacityDto{});
    out.callerRole = dish::reducer::parseCallerRole(st.myRole.toStdString());
    if (st.video.on == QLatin1String("self")) {
        out.legacyVideoOn = dish::reducer::LegacyVideoOn::Self;
    } else if (st.video.on == QLatin1String("other")) {
        out.legacyVideoOn = dish::reducer::LegacyVideoOn::Other;
    } else if (st.video.on == QLatin1String("cast")) {
        out.legacyVideoOn = dish::reducer::LegacyVideoOn::Cast;
    }
    if (st.video.on == QLatin1String("cast")) {
        out.phase = dish::reducer::MultiStreamPhase::Casting;
    } else if (localPlayOpen || st.video.on == QLatin1String("self") || !st.myStreamId.isEmpty()) {
        out.phase = dish::reducer::MultiStreamPhase::LiveHere;
    } else if (st.video.on == QLatin1String("other") || st.otherActiveVideoStreams > 0 ||
               cap.otherActiveVideoStreams > 0) {
        out.phase = dish::reducer::MultiStreamPhase::LiveElsewhere;
    }

    if (!st.myStreamId.isEmpty()) {
        dish::reducer::ActiveV8Stream own{};
        own.streamId = st.myStreamId.toStdString();
        own.hasVideo = localPlayOpen || st.video.on == QLatin1String("self");
        own.hasAudio = st.audio.on == QLatin1String("self");
        out.ownStream = std::move(own);
    }

    out.maxStreams = static_cast<std::uint32_t>(std::max(1, cap.maxStreams));
    out.maxVirtualDisplays = static_cast<std::uint32_t>(std::max(0, cap.maxVirtualDisplays));
    out.activeVirtualDisplays = static_cast<std::uint32_t>(std::max(0, cap.activeVirtualDisplays));
    out.activeStreamCount = static_cast<std::uint32_t>(std::max(
        0, st.capacity.has_value() ? cap.activeStreams : static_cast<int>(st.streams.size())));
    out.activeViewerCount = static_cast<std::uint32_t>(
        std::max(0, st.activeViewerCount > 0 ? st.activeViewerCount : cap.activeViewerCount));
    out.activeVideoStreams = static_cast<std::uint32_t>(
        std::max(0, st.activeVideoStreams > 0 ? st.activeVideoStreams : cap.activeVideoStreams));
    out.otherActiveVideoStreams = static_cast<std::uint32_t>(
        std::max(0, st.otherActiveVideoStreams > 0 ? st.otherActiveVideoStreams
                                                   : cap.otherActiveVideoStreams));
    out.canJoinActiveStream = st.canJoinActiveStream || cap.canJoinActiveStream;
    out.canCreateVirtualDisplay = st.canCreateVirtualDisplay || cap.canCreateVirtualDisplay;
    out.hasUnusedPhysicalDisplay = st.hasUnusedPhysicalDisplay || cap.hasUnusedPhysicalDisplay;
    out.canStartSeparateScreen = st.canStartSeparateScreen || cap.canStartSeparateScreen;
    out.separateScreenReason =
        (!st.separateScreenReason.isEmpty() ? st.separateScreenReason : cap.separateScreenReason)
            .toStdString();
    out.virtualDisplayUnavailableReason =
        (!st.virtualDisplayUnavailableReason.isEmpty() ? st.virtualDisplayUnavailableReason
                                                       : cap.virtualDisplayUnavailableReason)
            .toStdString();
    out.panicMutedGuests = cap.panicMutedGuests;

    if (st.virtualDisplayDriver.has_value()) {
        const auto& v = *st.virtualDisplayDriver;
        out.vdd.installed = v.installed;
        out.vdd.id = v.id.toStdString();
        out.vdd.version = v.version.toStdString();
        out.vdd.bundledVersion = v.bundledVersion.toStdString();
        out.vdd.versionState = v.versionState.toStdString();
        out.vdd.inDriverEncode = v.inDriverEncode;
        out.vdd.maxRefreshHz = v.maxRefreshHz;
        out.vdd.maxDisplays = v.maxDisplays;
    }

    for (const auto& d : st.displays) {
        dish::reducer::DisplayInventoryEntry entry{};
        entry.displayId = d.id.toStdString();
        entry.label = d.label.toStdString();
        entry.kind = d.isVirtual ? "virtual" : "physical";
        entry.width = d.width;
        entry.height = d.height;
        entry.refreshHz = d.refreshHz;
        entry.hdr = d.hdr10;
        entry.attachCount = d.attachCount;
        entry.isPrimary = d.primary;
        out.displays.push_back(std::move(entry));
    }
    for (const auto& s : st.sessions) {
        dish::reducer::DisplaySessionSummary sess{};
        sess.displayId = s.displayId.toStdString();
        sess.displayLabel = s.displayLabel.toStdString();
        sess.displayKind = s.displayKind.toStdString();
        sess.activeAppId = s.activeAppId.toStdString();
        sess.activeAppName = s.activeAppName.toStdString();
        sess.activeAppState = s.activeAppState.toStdString();
        sess.viewerCount = static_cast<std::uint32_t>(std::max(0, s.viewerCount));
        sess.joinable = s.joinable;
        sess.isOwn = s.isOwn;
        sess.hasAudio = s.hasAudio;
        sess.includesCast = s.includesCast;
        sess.castTargetName = s.castTargetName.toStdString();
        out.sessions.push_back(std::move(sess));
    }
    return out;
}

dish::reducer::MultiStreamCtaProjection
MultiStreamController::deriveCtaFor(const QString& pcId, bool isMoonlightHost,
                                    bool localPlayOpen) const {
    return dish::reducer::derivePlayCta(buildReducerState(pcId, isMoonlightHost, localPlayOpen),
                                        isMoonlightHost);
}

namespace {

QString ctaToken(dish::reducer::StreamCtaKind k) {
    switch (k) {
    case dish::reducer::StreamCtaKind::Play:
        return QStringLiteral("play");
    case dish::reducer::StreamCtaKind::JoinStream:
        return QStringLiteral("joinStream");
    case dish::reducer::StreamCtaKind::StartNewScreen:
        return QStringLiteral("startNewScreen");
    case dish::reducer::StreamCtaKind::ReturnToStream:
        return QStringLiteral("returnToStream");
    case dish::reducer::StreamCtaKind::LeaveStream:
        return QStringLiteral("leaveStream");
    case dish::reducer::StreamCtaKind::OpenRemote:
        return QStringLiteral("openRemote");
    case dish::reducer::StreamCtaKind::PullHere:
        return QStringLiteral("pullHere");
    case dish::reducer::StreamCtaKind::StopCasting:
        return QStringLiteral("stopCasting");
    case dish::reducer::StreamCtaKind::None:
        break;
    }
    return {};
}

QVariantMap defaultMultiStreamInfo() {
    QVariantMap out;
    out[QStringLiteral("supported")] = false;
    out[QStringLiteral("activeStreams")] = 0;
    out[QStringLiteral("activeViewerCount")] = 0;
    out[QStringLiteral("primaryCta")] = QStringLiteral("play");
    out[QStringLiteral("secondaryCta")] = QString();
    out[QStringLiteral("showBareStopButton")] = true;
    out[QStringLiteral("maxStreams")] = 1;
    out[QStringLiteral("maxVirtualDisplays")] = 0;
    out[QStringLiteral("activeVirtualDisplays")] = 0;
    out[QStringLiteral("supportsVirtualDisplays")] = false;
    out[QStringLiteral("canCreateVirtualDisplay")] = false;
    out[QStringLiteral("hasUnusedPhysicalDisplay")] = false;
    out[QStringLiteral("canStartSeparateScreen")] = false;
    out[QStringLiteral("virtualDisplayUnavailableReason")] = QString();
    out[QStringLiteral("separateScreenReason")] = QString();
    out[QStringLiteral("virtualDisplayDriver")] = QVariantMap{
        {QStringLiteral("installed"), false},
        {QStringLiteral("version"), QString()},
        {QStringLiteral("bundledVersion"), QString()},
        {QStringLiteral("versionState"), QStringLiteral("notInstalled")},
        {QStringLiteral("ready"), false},
    };
    // Least-privilege default: NEVER fabricate "admin" when unknown!
    out[QStringLiteral("myRole")] = QStringLiteral("guest");
    out[QStringLiteral("myStreamId")] = QString();
    out[QStringLiteral("myInputPolicy")] = QStringLiteral("interactive");
    out[QStringLiteral("myInputPolicyLabel")] =
        models::inputPolicyDisplayLabel(QStringLiteral("interactive"));
    out[QStringLiteral("displays")] = QVariantList{};
    out[QStringLiteral("sessions")] = QVariantList{};
    out[QStringLiteral("streams")] = QVariantList{};
    out[QStringLiteral("roster")] = QVariantList{};
    out[QStringLiteral("hasOtherActiveViewer")] = false;
    out[QStringLiteral("otherActiveViewerName")] = QString();
    out[QStringLiteral("otherActiveStreamId")] = QString();
    out[QStringLiteral("otherActiveDisplayId")] = QString();
    return out;
}

QVariantList buildDisplaysList(const models::ScreenStateDto& st) {
    QVariantList displays;
    for (const auto& d : st.displays) {
        QVariantMap m;
        m[QStringLiteral("id")] = d.id;
        m[QStringLiteral("label")] = d.label;
        m[QStringLiteral("width")] = d.width;
        m[QStringLiteral("height")] = d.height;
        m[QStringLiteral("refreshHz")] = d.refreshHz;
        m[QStringLiteral("hdr10")] = d.hdr10;
        m[QStringLiteral("primary")] = d.primary;
        m[QStringLiteral("isVirtual")] = d.isVirtual;
        m[QStringLiteral("attachCount")] = d.attachCount;
        m[QStringLiteral("ownerDeviceId")] = d.ownerDeviceId;
        m[QStringLiteral("ownerStreamId")] = d.ownerStreamId;
        displays.append(m);
    }
    return displays;
}

QVariantList buildSessionsList(const models::ScreenStateDto& st) {
    QVariantList sessions;
    for (const auto& s : st.sessions) {
        QVariantMap m;
        m[QStringLiteral("displayId")] = s.displayId;
        m[QStringLiteral("displayLabel")] = s.displayLabel;
        m[QStringLiteral("displayKind")] = s.displayKind;
        m[QStringLiteral("activeAppId")] = s.activeAppId;
        m[QStringLiteral("activeAppName")] = s.activeAppName;
        m[QStringLiteral("activeAppState")] = s.activeAppState;
        m[QStringLiteral("viewerCount")] = s.viewerCount;
        m[QStringLiteral("joinable")] = s.joinable;
        m[QStringLiteral("isOwn")] = s.isOwn;
        m[QStringLiteral("hasAudio")] = s.hasAudio;
        m[QStringLiteral("includesCast")] = s.includesCast;
        m[QStringLiteral("castTargetName")] = s.castTargetName;
        sessions.append(m);
    }
    return sessions;
}

void populateStreamsFields(QVariantMap& out, const models::ScreenStateDto& st,
                           const dish::reducer::MultiStreamPcState& rState) {
    QVariantList streams;
    QString otherName;
    QString otherStreamId;
    QString otherDisplayId;
    for (const auto& s : st.streams) {
        QVariantMap m;
        m[QStringLiteral("streamId")] = s.streamId;
        m[QStringLiteral("deviceId")] = s.deviceId;
        m[QStringLiteral("deviceName")] = s.deviceName;
        m[QStringLiteral("role")] = s.role;
        m[QStringLiteral("displayId")] = s.displayId;
        m[QStringLiteral("displayLabel")] = s.displayLabel;
        m[QStringLiteral("isVirtualDisplay")] = s.isVirtualDisplay;
        m[QStringLiteral("inputPolicy")] = s.inputPolicy;
        m[QStringLiteral("inputPolicyLabel")] = models::inputPolicyDisplayLabel(s.inputPolicy);
        m[QStringLiteral("audioRoute")] = s.audioRoute;
        m[QStringLiteral("isSelf")] = s.isSelf;
        m[QStringLiteral("appId")] = s.appId;
        m[QStringLiteral("appName")] = s.appName;
        streams.append(m);
        if (!s.isSelf && otherName.isEmpty()) {
            otherName = s.deviceName;
            otherStreamId = s.streamId;
            otherDisplayId = s.displayId;
        }
    }
    if (otherDisplayId.isEmpty()) {
        otherDisplayId = QString::fromStdString(dish::reducer::findJoinableDisplayId(rState));
    }
    out[QStringLiteral("streams")] = streams;
    out[QStringLiteral("hasOtherActiveViewer")] = dish::reducer::hasOtherActiveViewer(rState);
    out[QStringLiteral("otherActiveViewerName")] = otherName;
    out[QStringLiteral("otherActiveStreamId")] = otherStreamId;
    out[QStringLiteral("otherActiveDisplayId")] = otherDisplayId;
}

QVariantList buildRosterList(const models::ScreenStateDto& st, bool isAdmin) {
    QVariantList roster;
    for (const auto& r : st.roster) {
        if (!isAdmin && !r.isSelf) { continue; }
        QVariantMap m;
        m[QStringLiteral("deviceId")] = r.deviceId;
        m[QStringLiteral("deviceName")] = r.deviceName;
        m[QStringLiteral("role")] = r.role;
        m[QStringLiteral("streamId")] = r.streamId;
        m[QStringLiteral("inputPolicy")] = r.inputPolicy;
        m[QStringLiteral("inputPolicyLabel")] = models::inputPolicyDisplayLabel(r.inputPolicy);
        m[QStringLiteral("inputPaused")] = r.inputPaused;
        m[QStringLiteral("isSelf")] = r.isSelf;
        m[QStringLiteral("controllersBound")] = r.controllersBound;
        roster.append(m);
    }
    return roster;
}

} // namespace

QVariantMap MultiStreamController::multiStreamInfoFor(const QString& pcId,
                                                      bool isMoonlightHost) const {
    QVariantMap out = defaultMultiStreamInfo();
    if (coordinator_ == nullptr || pcId.isEmpty() || isMoonlightHost) { return out; }
    const auto snap = coordinator_->snapshotFor(pcId);
    out[QStringLiteral("supported")] = coordinator_->speaksMultiStreamV8(pcId);
    if (!snap.hasLiveState) { return out; }

    const auto& st = snap.liveState;
    const auto cap = st.capacity.value_or(models::ScreenMultiStreamCapacityDto{});
    const auto rState = buildReducerState(pcId, isMoonlightHost, snap.holdsViewer);
    const auto cta = dish::reducer::derivePlayCta(rState, isMoonlightHost);
    const bool videoActive =
        (st.video.on == QLatin1String("self") || st.video.on == QLatin1String("other") ||
         st.video.on == QLatin1String("cast"));
    const int viewerCount =
        std::max({static_cast<int>(rState.activeViewerCount), static_cast<int>(st.roster.size()),
                  static_cast<int>(st.streams.size()), videoActive ? 1 : 0});

    out[QStringLiteral("activeStreams")] = static_cast<int>(rState.activeStreamCount);
    out[QStringLiteral("activeViewerCount")] = viewerCount;
    out[QStringLiteral("primaryCta")] = ctaToken(cta.primary);
    out[QStringLiteral("secondaryCta")] = ctaToken(cta.secondary);
    out[QStringLiteral("showBareStopButton")] = cta.showBareStopButton;
    out[QStringLiteral("maxStreams")] = static_cast<int>(rState.maxStreams);
    out[QStringLiteral("maxVirtualDisplays")] = static_cast<int>(rState.maxVirtualDisplays);
    out[QStringLiteral("activeVirtualDisplays")] = static_cast<int>(rState.activeVirtualDisplays);
    out[QStringLiteral("supportsVirtualDisplays")] = cap.supportsVirtualDisplays;
    out[QStringLiteral("canCreateVirtualDisplay")] = rState.canCreateVirtualDisplay;
    out[QStringLiteral("hasUnusedPhysicalDisplay")] = rState.hasUnusedPhysicalDisplay;
    out[QStringLiteral("canStartSeparateScreen")] = rState.canStartSeparateScreen;
    out[QStringLiteral("virtualDisplayUnavailableReason")] =
        QString::fromStdString(rState.virtualDisplayUnavailableReason);
    out[QStringLiteral("separateScreenReason")] =
        QString::fromStdString(rState.separateScreenReason);
    out[QStringLiteral("virtualDisplayDriver")] = QVariantMap{
        {QStringLiteral("installed"), rState.vdd.installed},
        {QStringLiteral("version"), QString::fromStdString(rState.vdd.version)},
        {QStringLiteral("bundledVersion"), QString::fromStdString(rState.vdd.bundledVersion)},
        {QStringLiteral("versionState"), rState.vdd.versionState.empty()
                                             ? QStringLiteral("notInstalled")
                                             : QString::fromStdString(rState.vdd.versionState)},
        {QStringLiteral("ready"), dish::reducer::isVirtualDisplayDriverReady(rState.vdd)},
    };

    const bool isAdmin = (rState.callerRole == dish::reducer::CallerRole::Admin);
    const QString policy =
        st.myInputPolicy.isEmpty() ? QStringLiteral("interactive") : st.myInputPolicy;
    out[QStringLiteral("myRole")] = isAdmin ? QStringLiteral("admin") : QStringLiteral("guest");
    out[QStringLiteral("myStreamId")] = st.myStreamId;
    out[QStringLiteral("myInputPolicy")] = policy;
    out[QStringLiteral("myInputPolicyLabel")] = models::inputPolicyDisplayLabel(policy);
    out[QStringLiteral("displays")] = buildDisplaysList(st);
    out[QStringLiteral("sessions")] = buildSessionsList(st);
    populateStreamsFields(out, st, rState);
    out[QStringLiteral("roster")] = buildRosterList(st, isAdmin);
    return out;
}

QVariantList MultiStreamController::dedupedCastTargetsFor(const QString& pcId,
                                                          bool isMoonlightHost) const {
    QVariantList out;
    if (coordinator_ == nullptr || pcId.isEmpty() || isMoonlightHost) { return out; }
    const auto snap = coordinator_->snapshotFor(pcId);

    QList<models::CastTargetDto> nativeTargets;
    QList<models::CastTargetDto> castTargets;
    for (const auto& t : snap.castTargets) {
        if (t.nativeDish || t.kind == QLatin1String("dish_tv")) {
            // ERR-WIRE-11: exclude offline Native Dish TVs from PlayDestinationSheet.
            if (t.nativeDish && !t.nativeDishOnline) { continue; }
            nativeTargets.append(t);
        } else {
            castTargets.append(t);
        }
    }

    QSet<QString> claimedIps;
    QSet<QString> claimedNames;
    for (const auto& t : nativeTargets) {
        if (!t.ip.isEmpty()) { claimedIps.insert(t.ip.trimmed().toLower()); }
        if (!t.name.isEmpty()) { claimedNames.insert(t.name.trimmed().toLower()); }
        QVariantMap row;
        row[QStringLiteral("id")] = t.id;
        row[QStringLiteral("kind")] = QStringLiteral("dish_tv");
        row[QStringLiteral("name")] = t.name.isEmpty() ? t.id : t.name;
        row[QStringLiteral("model")] = t.model;
        row[QStringLiteral("nativeDish")] = true;
        row[QStringLiteral("online")] = t.nativeDishOnline;
        row[QStringLiteral("capabilityTier")] = t.capabilityTier;
        out.append(row);
    }
    for (const auto& t : castTargets) {
        const QString ipKey = t.ip.trimmed().toLower();
        const QString nameKey = t.name.trimmed().toLower();
        if ((!ipKey.isEmpty() && claimedIps.contains(ipKey)) ||
            (!nameKey.isEmpty() && claimedNames.contains(nameKey))) {
            continue;
        }
        QVariantMap row;
        row[QStringLiteral("id")] = t.id;
        row[QStringLiteral("kind")] = t.kind.isEmpty() ? QStringLiteral("chromecast") : t.kind;
        row[QStringLiteral("name")] = t.name.isEmpty() ? t.id : t.name;
        row[QStringLiteral("model")] = t.model;
        row[QStringLiteral("nativeDish")] = false;
        row[QStringLiteral("online")] = true;
        row[QStringLiteral("capabilityTier")] = t.capabilityTier;
        out.append(row);
    }
    return out;
}

void MultiStreamController::refreshDisplays(const QString& pcId) {
    if (coordinator_ != nullptr) { coordinator_->refreshDisplays(pcId); }
}

void MultiStreamController::refreshRoster(const QString& pcId) {
    if (coordinator_ != nullptr) { coordinator_->refreshRosterV8(pcId); }
}

void MultiStreamController::joinSharedStream(const QString& pcId, const QString& displayId,
                                             const QString& targetStreamId) {
    if (coordinator_ != nullptr) {
        // Satellite rejects `app` on `attach`/`join`; never send appId here.
        coordinator_->createStreamV8(pcId, QStringLiteral("attach"), displayId, targetStreamId,
                                     QString());
    }
}

void MultiStreamController::startVirtualDisplayStream(const QString& pcId, const QString& appId) {
    if (coordinator_ != nullptr) {
        coordinator_->createStreamV8(pcId, QStringLiteral("create_virtual"), QString(), QString(),
                                     appId);
    }
}

void MultiStreamController::startPhysicalDisplayStream(const QString& pcId,
                                                       const QString& displayId,
                                                       const QString& appId) {
    if (coordinator_ != nullptr) {
        coordinator_->createStreamV8(pcId, QStringLiteral("attach"), displayId, QString(), appId);
    }
}

void MultiStreamController::takeoverStreamAdmin(const QString& pcId, const QString& appId) {
    if (coordinator_ != nullptr) {
        coordinator_->createStreamV8(pcId, QStringLiteral("takeover"), QString(), QString(), appId);
    }
}

void MultiStreamController::leaveOwnStream(const QString& pcId) {
    if (coordinator_ != nullptr) { coordinator_->leaveStreamV8(pcId, /*stopApp=*/false); }
}

void MultiStreamController::setViewerInputPolicy(const QString& pcId, const QString& streamId,
                                                 const QString& inputPolicy) {
    if (coordinator_ != nullptr) {
        coordinator_->setStreamInputPolicyV8(pcId, streamId, inputPolicy);
    }
}

void MultiStreamController::setRosterPanicMute(const QString& pcId, bool paused) {
    if (coordinator_ != nullptr) { coordinator_->setRosterPanicMuteV8(pcId, paused); }
}

void MultiStreamController::removeViewerFromStream(const QString& pcId, const QString& streamId) {
    if (coordinator_ != nullptr) { coordinator_->removeViewerStreamV8(pcId, streamId); }
}

void MultiStreamController::setAudioRoute(const QString& pcId, const QString& v8Route,
                                          const QString& audioSource) {
    if (coordinator_ != nullptr) { coordinator_->setAudioRouteV8(pcId, v8Route, audioSource); }
}

} // namespace dish::composer
