// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include "Models/Models.h"
#include "source/screen/ScreenSessionCoordinator.h"

#include <QList>
#include <QString>
#include <QTimer>

#include <cstdint>
#include <functional>
#include <utility>

namespace dish::source::screen {

class ScreenSessionCoordinatorTestAccess {
  public:
    static void setClock(ScreenSessionCoordinator& c, std::function<std::int64_t()> fn) {
        c.clockMsOverride_ = std::move(fn);
    }
    static void fireTransientTimeout(ScreenSessionCoordinator& c) { c.onTransientTimerTimeout(); }
    static bool transientTimerActive(const ScreenSessionCoordinator& c) {
        return c.transientTimer_->isActive();
    }
    static void triggerAudioSystemStopped(ScreenSessionCoordinator& c, const QString& pcId,
                                          std::uint32_t streamId,
                                          ScreenAudioOutput::StopCause cause) {
        c.onAudioSystemStopped(pcId, streamId, cause);
    }
    static void simulateRestartedEnd(ScreenSessionCoordinator& c, const QString& pcId,
                                     std::uint32_t endedStreamId) {
        const std::int64_t curMs = c.nowMs();
        c.stopActiveViewer(/*closePlayWin=*/false);
        c.awaitingRestartPcId_ = pcId;
        c.awaitingRestartOldStreamId_ = endedStreamId;
        c.restartRetryCount_ = 0;
        c.nextRestartRetryMs_ = curMs + 250LL;
        c.scheduleNextTransient(curMs);
        c.requestScreenState(pcId);
    }
    static std::uint32_t activeStreamId(const ScreenSessionCoordinator& c) {
        return c.activeStreamId_;
    }
    static bool activeHasPicture(const ScreenSessionCoordinator& c) { return c.activeHasPicture_; }
    static bool activeHasSound(const ScreenSessionCoordinator& c) { return c.activeHasSound_; }
    static QString awaitingRestartPcId(const ScreenSessionCoordinator& c) {
        return c.awaitingRestartPcId_;
    }
    static QString smtcPausedPcId(const ScreenSessionCoordinator& c) { return c.smtcPausedPcId_; }
    static bool ensureViewer(ScreenSessionCoordinator& c) { return c.ensureViewer(); }
    static QString viewerTagHex(const ScreenSessionCoordinator& c) {
        return c.viewer_ ? QString::fromStdString(c.viewer_->tagHex()) : QString();
    }
    static bool viewerSoundReady(const ScreenSessionCoordinator& c) {
        return c.viewer_ != nullptr && c.viewer_->read().soundReady;
    }
    static void setCastTargets(ScreenSessionCoordinator& c, const QString& pcId,
                               const QList<models::CastTargetDto>& targets) {
        c.entries_[pcId].castTargets = targets;
    }
};

} // namespace dish::source::screen
