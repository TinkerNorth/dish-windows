// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/ScreenStateMerger.h"

#include "source/screen/CastTargetPoller.h"

#include <algorithm>

namespace dish::composer::screen_merge {

QString appDisplayNameFor(const QList<models::ScreenAppDto>& liveApps,
                          const QList<models::ScreenAppDto>& rememberedApps, const QString& appId) {
    for (const auto& app : liveApps) {
        if (app.id == appId && !app.name.isEmpty()) { return app.name; }
    }
    for (const auto& app : rememberedApps) {
        if (app.id == appId && !app.name.isEmpty()) { return app.name; }
    }
    return appId;
}

models::ScreenStateDto enrichSelfIdentity(const models::ScreenStateDto& state,
                                          const QString& selfDeviceId) {
    models::ScreenStateDto enriched = state;
    if (selfDeviceId.isEmpty()) { return enriched; }
    for (auto& st : enriched.streams) {
        if (st.deviceId == selfDeviceId) {
            st.isSelf = true;
            if (enriched.myStreamId.isEmpty()) { enriched.myStreamId = st.streamId; }
            if (enriched.myRole.isEmpty()) { enriched.myRole = st.role; }
            if (enriched.myInputPolicy.isEmpty()) { enriched.myInputPolicy = st.inputPolicy; }
        }
    }
    for (auto& r : enriched.roster) {
        if (r.deviceId == selfDeviceId) { r.isSelf = true; }
    }
    return enriched;
}

void reconcileClosingAndStillRunning(ScreenPcEntry& entry, const models::ScreenStateDto& state) {
    if (entry.closingApp && !entry.closingAppId.isEmpty()) {
        bool stillRunning = false;
        bool serverMarkedStillRunning = false;
        QString matchedName;
        for (const auto& app : state.apps) {
            if (app.id == entry.closingAppId) {
                matchedName = app.name;
                stillRunning = app.running;
                if (app.running && app.closeState == QLatin1String("stillRunning")) {
                    serverMarkedStillRunning = true;
                }
                break;
            }
        }
        if (!stillRunning) {
            entry.closingApp = false;
            entry.closingAppId.clear();
            entry.closingStartedMs = 0;
            entry.stillRunningAppId.clear();
            entry.stillRunningAppName.clear();
        } else if (serverMarkedStillRunning) {
            const QString closedId = entry.closingAppId;
            entry.closingApp = false;
            entry.closingAppId.clear();
            entry.closingStartedMs = 0;
            entry.stillRunningAppId = closedId;
            entry.stillRunningAppName =
                matchedName.isEmpty()
                    ? appDisplayNameFor(state.apps, entry.rememberedApps, closedId)
                    : matchedName;
        }
    }

    if (!entry.stillRunningAppId.isEmpty()) {
        bool stillRunning = false;
        for (const auto& app : state.apps) {
            if (app.id == entry.stillRunningAppId && app.running) {
                stillRunning = true;
                if (!app.name.isEmpty()) { entry.stillRunningAppName = app.name; }
                break;
            }
        }
        if (!stillRunning) {
            entry.stillRunningAppId.clear();
            entry.stillRunningAppName.clear();
        }
    } else if (!entry.closingApp) {
        for (const auto& app : state.apps) {
            if (app.running && app.closeState == QLatin1String("stillRunning")) {
                entry.stillRunningAppId = app.id;
                entry.stillRunningAppName = app.name.isEmpty() ? app.id : app.name;
                break;
            }
        }
    }
}

dish::screen::SoundEndingNotice extractNewSoundEndingNotice(ScreenPcEntry& entry,
                                                            const models::ScreenStateDto& state) {
    if (!state.ended.has_value()) { return dish::screen::SoundEndingNotice::None; }
    const auto endedWhat = dish::screen::parseEndedWhat(state.ended->what.toStdString());
    if (endedWhat != dish::screen::EndedWhat::Sound ||
        state.ended->epoch == entry.lastSeenSoundEndedEpoch) {
        return dish::screen::SoundEndingNotice::None;
    }
    entry.lastSeenSoundEndedEpoch = state.ended->epoch;
    const auto reason = dish::screen::endReasonFromName(state.ended->reason.toStdString());
    return dish::screen::soundEndingNoticeFor(endedWhat, reason, /*isTv=*/false);
}

bool mergeDisplaysDto(models::ScreenStateDto& st, const models::ScreenDisplaysDto& dto) {
    bool moved = false;
    const auto assign = [&](auto& field, const auto& val) {
        if (field != val) {
            field = val;
            moved = true;
        }
    };
    assign(st.displays, dto.displays);
    assign(st.canCreateVirtualDisplay, dto.canCreateVirtualDisplay);
    assign(st.hasUnusedPhysicalDisplay, dto.hasUnusedPhysicalDisplay);
    assign(st.canStartSeparateScreen, dto.canStartSeparateScreen);
    assign(st.virtualDisplayUnavailableReason, dto.virtualDisplayUnavailableReason);
    assign(st.separateScreenReason, dto.separateScreenReason);
    assign(st.virtualDisplayDriver, dto.virtualDisplayDriver);
    if (!st.capacity.has_value()) { st.capacity = models::ScreenMultiStreamCapacityDto{}; }
    assign(st.capacity->maxVirtualDisplays, dto.maxVirtualDisplays);
    assign(st.capacity->activeVirtualDisplays, dto.activeVirtualDisplays);
    assign(st.capacity->supportsVirtualDisplays, dto.supportsVirtualDisplays);
    assign(st.capacity->canCreateVirtualDisplay, dto.canCreateVirtualDisplay);
    assign(st.capacity->hasUnusedPhysicalDisplay, dto.hasUnusedPhysicalDisplay);
    assign(st.capacity->canStartSeparateScreen, dto.canStartSeparateScreen);
    assign(st.capacity->virtualDisplayUnavailableReason, dto.virtualDisplayUnavailableReason);
    assign(st.capacity->separateScreenReason, dto.separateScreenReason);
    return moved;
}

void mergeRosterDto(models::ScreenStateDto& st, const models::ScreenStreamsListDto& dto,
                    const QString& selfDeviceId) {
    st.multiStream = true;
    st.streams = dto.streams;
    // Unconditionally replace roster so leaving viewers never persist as ghosts (B8).
    st.roster = dto.roster;
    st.sessions = dto.sessions;
    if (!dto.displays.isEmpty()) { st.displays = dto.displays; }
    if (!dto.callerRole.isEmpty()) { st.myRole = dto.callerRole; }
    if (!st.capacity.has_value()) { st.capacity = models::ScreenMultiStreamCapacityDto{}; }
    st.capacity->panicMutedGuests = dto.panicMutedGuests;
    const int nextCount = std::max({dto.activeViewerCount, static_cast<int>(dto.roster.size()),
                                    static_cast<int>(dto.streams.size())});
    st.activeViewerCount = nextCount;
    st.capacity->activeViewerCount = nextCount;
    st.capacity->activeStreams = static_cast<int>(dto.streams.size());
    if (!selfDeviceId.isEmpty()) {
        for (auto& s : st.streams) {
            if (s.deviceId == selfDeviceId) {
                s.isSelf = true;
                st.myStreamId = s.streamId;
                if (!s.role.isEmpty()) { st.myRole = s.role; }
                if (!s.inputPolicy.isEmpty()) { st.myInputPolicy = s.inputPolicy; }
            }
        }
        for (auto& r : st.roster) {
            if (r.deviceId == selfDeviceId) { r.isSelf = true; }
        }
    }
}

PcScreenView buildPcScreenView(const QString& pcId, const ScreenPcEntry* entry, bool holdsViewer,
                               const source::screen::CastTargetPoller* castPoller) {
    PcScreenView snap;
    snap.pcId = pcId;
    if (entry == nullptr) { return snap; }
    snap.visibleInSession = entry->visibleInSession;
    snap.hasLiveState = entry->liveState.has_value();
    if (entry->liveState.has_value()) { snap.liveState = *entry->liveState; }
    snap.rememberedApps = entry->rememberedApps;
    snap.pendingAppId = entry->pendingAppId;
    snap.localPictureEnding = entry->localPictureEnding;
    snap.closingApp = entry->closingApp;
    snap.closingAppId = entry->closingAppId;
    snap.appStillRunning = !entry->stillRunningAppId.isEmpty();
    snap.stillRunningAppId = entry->stillRunningAppId;
    snap.stillRunningAppName = entry->stillRunningAppName;
    snap.holdsViewer = holdsViewer;
    if (castPoller != nullptr) {
        snap.castTargets = castPoller->targetsFor(pcId);
        snap.castTargetsSearching = castPoller->searchingFor(pcId);
        snap.tvOverlayMode =
            entry->liveState.has_value() && !entry->liveState->overlayMode.isEmpty()
                ? entry->liveState->overlayMode
                : castPoller->tvOverlayModeFor(pcId);
    } else if (entry->liveState.has_value() && !entry->liveState->overlayMode.isEmpty()) {
        snap.tvOverlayMode = entry->liveState->overlayMode;
    }
    return snap;
}

dish::screen::ScreenWriteContext buildWriteContext(const ScreenPcEntry* entry, bool holdsViewer,
                                                   std::uint32_t activeStreamId) {
    dish::screen::ScreenWriteContext ctx;
    if (entry != nullptr && entry->liveState.has_value()) {
        const models::ScreenStateDto& st = *entry->liveState;
        ctx.hasCurrentApp = st.app.has_value() && !st.app->id.isEmpty();
        ctx.videoOn = dish::screen::parsePlaceKind(st.video.on.toStdString());
        ctx.audioOn = dish::screen::parsePlaceKind(st.audio.on.toStdString());
        ctx.audioRoute = dish::screen::parseAudioRoute(st.audio.route.toStdString());
    }
    ctx.holdsViewer = holdsViewer;
    if (ctx.holdsViewer) { ctx.activeStreamId = activeStreamId; }
    return ctx;
}

bool expireClosingApps(QHash<QString, ScreenPcEntry>& entries, std::int64_t curMs) {
    bool moved = false;
    for (ScreenPcEntry& entry : entries) {
        if (entry.closingApp &&
            dish::screen::ScreenTransientClock::isCloseAppTimedOut(entry.closingStartedMs, curMs)) {
            const QString timedOutAppId = entry.closingAppId;
            const QList<models::ScreenAppDto> liveApps =
                entry.liveState.has_value() ? entry.liveState->apps : QList<models::ScreenAppDto>{};
            entry.closingApp = false;
            entry.closingAppId.clear();
            entry.closingStartedMs = 0;
            entry.stillRunningAppId = timedOutAppId;
            entry.stillRunningAppName =
                appDisplayNameFor(liveApps, entry.rememberedApps, timedOutAppId);
            moved = true;
        }
    }
    return moved;
}

bool expireLocalEndings(QHash<QString, ScreenPcEntry>& entries, std::int64_t curMs) {
    bool expired = false;
    for (auto& entry : entries) {
        if (entry.localPictureEnding.has_value() &&
            dish::screen::ScreenTransientClock::isLocalEndingExpired(entry.localEndingSetMs,
                                                                     curMs)) {
            entry.localPictureEnding.reset();
            entry.localEndingSetMs = 0;
            expired = true;
        }
    }
    return expired;
}

std::int64_t earliestEntryDeadlineMs(const QHash<QString, ScreenPcEntry>& entries,
                                     std::int64_t restartRetryMs) {
    std::int64_t earliest = restartRetryMs > 0 ? restartRetryMs : 0;
    const auto consider = [&](std::int64_t deadlineMs) {
        if (deadlineMs <= 0) { return; }
        earliest = (earliest == 0) ? deadlineMs : std::min(earliest, deadlineMs);
    };
    for (const auto& entry : entries) {
        if (entry.closingApp) {
            consider(entry.closingStartedMs + dish::screen::kCloseAppStillRunningTimeoutMs);
        }
        if (entry.localPictureEnding.has_value()) {
            consider(entry.localEndingSetMs + dish::screen::kLocalEndingExpiryMs);
        }
    }
    return earliest;
}

} // namespace dish::composer::screen_merge
