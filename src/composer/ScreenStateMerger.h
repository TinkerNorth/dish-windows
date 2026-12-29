// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure stateless reconciliation helpers for ScreenSessionRegistry:
// self-stream enrichment, closing/stillRunning app tracking, deduplicated
// sound-ending notice extraction, and display/roster DTO merges.

#pragma once

#include "Models/ScreenModels.h"
#include "composer/MultiStreamTypes.h"
#include "core/screen/ScreenDecisions.h"
#include "core/screen/ScreenTransientClock.h"

#include <QHash>
#include <QList>
#include <QString>

namespace dish::source::screen {
class CastTargetPoller;
} // namespace dish::source::screen

namespace dish::composer::screen_merge {

QString appDisplayNameFor(const QList<models::ScreenAppDto>& liveApps,
                          const QList<models::ScreenAppDto>& rememberedApps, const QString& appId);

models::ScreenStateDto enrichSelfIdentity(const models::ScreenStateDto& state,
                                          const QString& selfDeviceId);

void reconcileClosingAndStillRunning(ScreenPcEntry& entry, const models::ScreenStateDto& state);

dish::screen::SoundEndingNotice extractNewSoundEndingNotice(ScreenPcEntry& entry,
                                                            const models::ScreenStateDto& state);

bool mergeDisplaysDto(models::ScreenStateDto& target, const models::ScreenDisplaysDto& dto);

void mergeRosterDto(models::ScreenStateDto& target, const models::ScreenStreamsListDto& dto,
                    const QString& selfDeviceId);

PcScreenView buildPcScreenView(const QString& pcId, const ScreenPcEntry* entry, bool holdsViewer,
                               const source::screen::CastTargetPoller* castPoller);

dish::screen::ScreenWriteContext buildWriteContext(const ScreenPcEntry* entry, bool holdsViewer,
                                                   std::uint32_t activeStreamId);

bool expireClosingApps(QHash<QString, ScreenPcEntry>& entries, std::int64_t curMs);
bool expireLocalEndings(QHash<QString, ScreenPcEntry>& entries, std::int64_t curMs);
std::int64_t earliestEntryDeadlineMs(const QHash<QString, ScreenPcEntry>& entries,
                                     std::int64_t restartRetryMs);

} // namespace dish::composer::screen_merge
