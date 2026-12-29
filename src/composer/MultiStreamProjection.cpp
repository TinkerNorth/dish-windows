// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/MultiStreamProjection.h"

#include <QSet>

#include <algorithm>
#include <utility>

namespace dish::composer::multistream_proj {

dish::reducer::MultiStreamPcState buildReducerState(const PcScreenView& snap, bool speaksV8,
                                                    bool isMoonlightHost, bool localPlayOpen) {
    dish::reducer::MultiStreamPcState out{};
    if (localPlayOpen) { out.phase = dish::reducer::MultiStreamPhase::LiveHere; }
    if (isMoonlightHost) { return out; }

    out.speaksV8 = speaksV8;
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

MultiStreamInfoView buildMultiStreamInfo(const PcScreenView& snap, bool speaksV8,
                                         bool isMoonlightHost) {
    MultiStreamInfoView out;
    if (isMoonlightHost) { return out; }
    out.supported = speaksV8;
    if (!snap.hasLiveState) { return out; }

    const auto& st = snap.liveState;
    const auto cap = st.capacity.value_or(models::ScreenMultiStreamCapacityDto{});
    const auto rState = buildReducerState(snap, speaksV8, isMoonlightHost, snap.holdsViewer);
    const auto cta = dish::reducer::derivePlayCta(rState, isMoonlightHost);
    const bool videoActive =
        (st.video.on == QLatin1String("self") || st.video.on == QLatin1String("other") ||
         st.video.on == QLatin1String("cast"));

    out.activeStreams = static_cast<int>(rState.activeStreamCount);
    out.activeViewerCount =
        std::max({static_cast<int>(rState.activeViewerCount), static_cast<int>(st.roster.size()),
                  static_cast<int>(st.streams.size()), videoActive ? 1 : 0});
    out.primaryCta = cta.primary;
    out.secondaryCta = cta.secondary;
    out.showBareStopButton = cta.showBareStopButton;
    out.maxStreams = static_cast<int>(rState.maxStreams);
    out.maxVirtualDisplays = static_cast<int>(rState.maxVirtualDisplays);
    out.activeVirtualDisplays = static_cast<int>(rState.activeVirtualDisplays);
    out.supportsVirtualDisplays = cap.supportsVirtualDisplays;
    out.canCreateVirtualDisplay = rState.canCreateVirtualDisplay;
    out.hasUnusedPhysicalDisplay = rState.hasUnusedPhysicalDisplay;
    out.canStartSeparateScreen = rState.canStartSeparateScreen;
    out.virtualDisplayUnavailableReason =
        QString::fromStdString(rState.virtualDisplayUnavailableReason);
    out.separateScreenReason = QString::fromStdString(rState.separateScreenReason);
    out.virtualDisplayDriver.installed = rState.vdd.installed;
    out.virtualDisplayDriver.version = QString::fromStdString(rState.vdd.version);
    out.virtualDisplayDriver.bundledVersion = QString::fromStdString(rState.vdd.bundledVersion);
    out.virtualDisplayDriver.versionState = rState.vdd.versionState.empty()
                                                ? QStringLiteral("notInstalled")
                                                : QString::fromStdString(rState.vdd.versionState);
    out.virtualDisplayDriver.ready = dish::reducer::isVirtualDisplayDriverReady(rState.vdd);

    const bool isAdmin = (rState.callerRole == dish::reducer::CallerRole::Admin);
    out.myRole = isAdmin ? QStringLiteral("admin") : QStringLiteral("guest");
    out.myStreamId = st.myStreamId;
    out.myInputPolicy =
        st.myInputPolicy.isEmpty() ? QStringLiteral("interactive") : st.myInputPolicy;

    for (const auto& d : st.displays) {
        out.displays.push_back(MultiStreamDisplayView{
            d.id, d.label, d.width, d.height, d.refreshHz, d.hdr10, d.primary, d.isVirtual,
            d.attachCount, d.ownerDeviceId, d.ownerStreamId});
    }
    for (const auto& s : st.sessions) {
        out.sessions.push_back(
            MultiStreamSessionView{s.displayId, s.displayLabel, s.displayKind, s.activeAppId,
                                   s.activeAppName, s.activeAppState, s.viewerCount, s.joinable,
                                   s.isOwn, s.hasAudio, s.includesCast, s.castTargetName});
    }
    for (const auto& s : st.streams) {
        out.streams.push_back(MultiStreamStreamView{
            s.streamId, s.deviceId, s.deviceName, s.role, s.displayId, s.displayLabel,
            s.isVirtualDisplay, s.inputPolicy, s.audioRoute, s.isSelf, s.appId, s.appName});
        if (!s.isSelf && out.otherActiveViewerName.isEmpty()) {
            out.otherActiveViewerName = s.deviceName;
            out.otherActiveStreamId = s.streamId;
            out.otherActiveDisplayId = s.displayId;
        }
    }
    if (out.otherActiveDisplayId.isEmpty()) {
        out.otherActiveDisplayId =
            QString::fromStdString(dish::reducer::findJoinableDisplayId(rState));
    }
    out.hasOtherActiveViewer = dish::reducer::hasOtherActiveViewer(rState);

    for (const auto& r : st.roster) {
        if (!isAdmin && !r.isSelf) { continue; }
        out.roster.push_back(MultiStreamRosterView{r.deviceId, r.deviceName, r.role, r.streamId,
                                                   r.inputPolicy, r.inputPaused, r.isSelf,
                                                   r.controllersBound});
    }
    return out;
}

std::vector<CastTargetView> dedupeCastTargets(const PcScreenView& snap, bool isMoonlightHost) {
    std::vector<CastTargetView> out;
    if (isMoonlightHost) { return out; }

    QList<models::CastTargetDto> nativeTargets;
    QList<models::CastTargetDto> castTargets;
    for (const auto& t : snap.castTargets) {
        if (t.nativeDish || t.kind == QLatin1String("dish_tv")) {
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
        out.push_back(CastTargetView{t.id, QStringLiteral("dish_tv"),
                                     t.name.isEmpty() ? t.id : t.name, t.model, true,
                                     t.nativeDishOnline, t.capabilityTier});
    }
    for (const auto& t : castTargets) {
        const QString ipKey = t.ip.trimmed().toLower();
        const QString nameKey = t.name.trimmed().toLower();
        if ((!ipKey.isEmpty() && claimedIps.contains(ipKey)) ||
            (!nameKey.isEmpty() && claimedNames.contains(nameKey))) {
            continue;
        }
        out.push_back(CastTargetView{t.id, t.kind.isEmpty() ? QStringLiteral("chromecast") : t.kind,
                                     t.name.isEmpty() ? t.id : t.name, t.model, false, true,
                                     t.capabilityTier});
    }
    return out;
}

models::ScreenQuickSettingsPostDto
buildQuickSettingsPostDto(const dish::screen::ResolvedStreamSettings& r, bool includeAllExplicit,
                          bool audioOnly) {
    models::ScreenQuickSettingsPostDto qs;
    if (!audioOnly) {
        if (includeAllExplicit || r.resolution != "auto") {
            qs.maxWidth = (r.resolution == "auto") ? 0 : r.effectiveWidth;
            qs.maxHeight = (r.resolution == "auto") ? 0 : r.effectiveHeight;
        }
        if (includeAllExplicit || r.refreshRateHz > 0) { qs.maxFps = r.refreshRateHz; }
        if (includeAllExplicit || r.maxBitrateKbps > 0) { qs.maxBitrateKbps = r.maxBitrateKbps; }
        if (includeAllExplicit || r.hdr != "auto") { qs.hdr = QString::fromStdString(r.hdr); }
        if (includeAllExplicit || r.codec != "auto") { qs.codec = QString::fromStdString(r.codec); }
        if (includeAllExplicit || r.chroma != "auto") {
            qs.chroma = QString::fromStdString(r.effectiveChroma);
        }
        if (includeAllExplicit || r.pacingMode != "auto") {
            qs.pacingMode = QString::fromStdString(r.effectivePacingMode);
        }
        if (includeAllExplicit || r.displayStrategy != "auto") {
            qs.displayStrategy = QString::fromStdString(r.displayStrategy);
        }
    }
    if (includeAllExplicit || r.audioChannels > 0) { qs.audioChannels = r.audioChannels; }
    if (includeAllExplicit || r.soundStrategy != "auto") {
        qs.soundStrategy = QString::fromStdString(r.soundStrategy);
    }
    return qs;
}

} // namespace dish::composer::multistream_proj
