// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/PowerLifecycleBridge.h"

#include "composer/MediaPipelineSupervisor.h"
#include "composer/MultiStreamController.h"
#include "composer/ScreenSessionRegistry.h"
#include "core/net/WakeOnLan.h"
#include "core/screen/ScreenDecisions.h"
#include "source/screen/CastTargetPoller.h"
#include "source/screen/IScreenControlTransport.h"
#include "source/system/SleepMonitor.h"

#include <QPointer>

#include <memory>
#include <utility>

namespace dish::composer {

PowerLifecycleBridge::PowerLifecycleBridge(source::screen::IScreenControlTransport* transport,
                                           ScreenSessionRegistry* registry,
                                           MediaPipelineSupervisor* media,
                                           MultiStreamController* multiStream,
                                           source::screen::CastTargetPoller* castPoller,
                                           source::SleepMonitor* sleepMonitor, ports::IClock* clock,
                                           ports::ITimerScheduler* scheduler, QObject* parent)
    : QObject(parent), transport_(transport), registry_(registry), media_(media),
      multiStream_(multiStream), castPoller_(castPoller), sleepMonitor_(sleepMonitor),
      clock_(clock), scheduler_(scheduler) {
    if (sleepMonitor_ != nullptr) {
        QObject::connect(sleepMonitor_, &source::SleepMonitor::sessionLockedChanged, this,
                         [this](bool locked) {
                             if (locked) {
                                 onSessionLocked();
                             } else {
                                 onSessionUnlocked();
                             }
                         });
    }
    if (registry_ != nullptr) {
        QObject::connect(registry_, &ScreenSessionRegistry::pcBecameLiveGranted, this,
                         &PowerLifecycleBridge::tryResumePendingSleepSession);
    }
}

PowerLifecycleBridge::~PowerLifecycleBridge() {
    if (scheduler_ != nullptr && quitFlushTimer_ != ports::kInvalidTimerHandle) {
        scheduler_->cancel(quitFlushTimer_);
        quitFlushTimer_ = ports::kInvalidTimerHandle;
    }
    for (auto& [key, rec] : wakeSessions_) { cancelWakeTimer(rec); }
    wakeSessions_.clear();
}

void PowerLifecycleBridge::onSessionLocked() { emit releaseDesktopInputRequested(); }

void PowerLifecycleBridge::onSessionUnlocked() {
    // Releasing held input on unlock guarantees no stale modifier state survives Win+L.
    emit releaseDesktopInputRequested();
}

void PowerLifecycleBridge::pauseForSleep() {
    if (shutDown_ || media_ == nullptr || multiStream_ == nullptr || registry_ == nullptr) {
        return;
    }
    const QString pcId = !media_->activeViewerPcId().isEmpty()
                             ? media_->activeViewerPcId()
                             : (media_->playWindowOpen() ? media_->playWindowPcId() : QString());
    if (pcId.isEmpty()) { return; }

    sleepResumePcId_ = pcId;
    sleepResumeHadPicture_ = media_->activeHasPicture() || media_->playWindowOpen();
    sleepResumeHadSound_ = media_->activeHasSound();
    bool hasLiveV8Stream =
        (multiStream_->activeV8PcId() == pcId && !multiStream_->activeV8StreamId().isEmpty());
    if (!hasLiveV8Stream) {
        if (const auto* entry = registry_->findEntry(pcId);
            entry != nullptr && entry->liveState.has_value() &&
            !entry->liveState->myStreamId.isEmpty()) {
            hasLiveV8Stream = true;
        }
    }
    sleepResumeWasV8_ = registry_->speaksMultiStreamV8(pcId) && hasLiveV8Stream;
    sleepResumeRequestedAtMs_ = 0;

    if (sleepResumeWasV8_) {
        multiStream_->leaveStreamV8(pcId, /*stopApp=*/false);
    } else if (media_->playWindowOpen()) {
        multiStream_->closePlayWindow();
    } else if (media_->activeHasSound()) {
        multiStream_->stopBackgroundSound();
    }
    if (media_->activeViewerPcId() == pcId) {
        multiStream_->clearV8SessionState();
        media_->stopActiveViewer(/*closePlayWin=*/true);
    }
}

void PowerLifecycleBridge::resumeFromSleep() {
    if (shutDown_ || sleepResumePcId_.isEmpty()) { return; }
    sleepResumeRequestedAtMs_ = clock_ != nullptr ? clock_->nowMs() : 1;
    tryResumePendingSleepSession(sleepResumePcId_);
}

void PowerLifecycleBridge::tryResumePendingSleepSession(const QString& pcId) {
    if (shutDown_ || sleepResumePcId_.isEmpty() || sleepResumePcId_ != pcId ||
        sleepResumeRequestedAtMs_ <= 0 || transport_ == nullptr || registry_ == nullptr ||
        multiStream_ == nullptr) {
        return;
    }
    const std::int64_t now = clock_ != nullptr ? clock_->nowMs() : sleepResumeRequestedAtMs_;
    if ((now - sleepResumeRequestedAtMs_) > kSleepResumeWindowMs) {
        sleepResumePcId_.clear();
        sleepResumeRequestedAtMs_ = 0;
        return;
    }
    if (!transport_->pcIsLiveAndGranted(pcId)) { return; }

    const bool hadPicture = sleepResumeHadPicture_;
    const bool hadSound = sleepResumeHadSound_;
    const bool wasV8 = sleepResumeWasV8_;
    sleepResumePcId_.clear();
    sleepResumeHadPicture_ = false;
    sleepResumeHadSound_ = false;
    sleepResumeWasV8_ = false;
    sleepResumeRequestedAtMs_ = 0;

    if (hadPicture) {
        if (wasV8 && registry_->speaksMultiStreamV8(pcId)) {
            multiStream_->createStreamV8(pcId, QStringLiteral("join"), QString(), QString());
        } else {
            multiStream_->showHere(pcId);
        }
    } else if (hadSound) {
        multiStream_->setSoundHere(pcId, true);
    }
}

void PowerLifecycleBridge::prepareQuitStopScreen(std::function<void()> onDone) {
    if (shutDown_) {
        if (onDone) { onDone(); }
        return;
    }
    shutDown_ = true;

    const QString targetPcId =
        media_ != nullptr
            ? (!media_->activeViewerPcId().isEmpty()
                   ? media_->activeViewerPcId()
                   : (media_->playWindowOpen() ? media_->playWindowPcId() : QString()))
            : QString();

    QString quitV8StreamId;
    if (!targetPcId.isEmpty() && registry_ != nullptr &&
        registry_->speaksMultiStreamV8(targetPcId)) {
        if (multiStream_ != nullptr && multiStream_->activeV8PcId() == targetPcId &&
            !multiStream_->activeV8StreamId().isEmpty()) {
            quitV8StreamId = multiStream_->activeV8StreamId();
        } else if (const auto* entry = registry_->findEntry(targetPcId);
                   entry != nullptr && entry->liveState.has_value()) {
            quitV8StreamId = entry->liveState->myStreamId;
        }
    }

    dish::screen::ScreenDeltaWrite stopDelta;
    if (transport_ != nullptr && registry_ != nullptr && media_ != nullptr &&
        !targetPcId.isEmpty() && transport_->pcIsLiveAndGranted(targetPcId)) {
        auto ctx = registry_->writeContextFor(targetPcId, media_->holdsViewerFor(targetPcId),
                                              media_->activeStreamId());
        if ((media_->activeViewerPcId() == targetPcId && media_->activeHasPicture()) ||
            (media_->playWindowOpen() && media_->playWindowPcId() == targetPcId)) {
            ctx.videoOn = dish::screen::PlaceKind::Self;
        }
        if (media_->activeViewerPcId() == targetPcId && media_->activeHasSound() &&
            !media_->activeHasPicture()) {
            ctx.audioOn = dish::screen::PlaceKind::Self;
            ctx.audioRoute = dish::screen::AudioRoute::Device;
        }
        stopDelta = dish::screen::writeForUserAct(dish::screen::UserAct::AnotherPcTookMedia, ctx);
    }

    if (multiStream_ != nullptr) {
        multiStream_->markShuttingDown();
        multiStream_->clearV8SessionState();
    }
    if (castPoller_ != nullptr) { castPoller_->stop(); }
    if (registry_ != nullptr) { registry_->stop(); }
    if (media_ != nullptr) { media_->closeForQuit(); }

    const auto dispatchWithTimeout = [&](auto sendFn) {
        if (!onDone) {
            sendFn({});
            return;
        }
        struct QuitFlushState {
            bool completed = false;
            std::function<void()> cb;
        };
        QPointer<PowerLifecycleBridge> self(this);
        auto state = std::make_shared<QuitFlushState>();
        state->cb = std::move(onDone);
        const auto finish = [self, state]() {
            if (self == nullptr || state->completed) { return; }
            state->completed = true;
            if (self->scheduler_ != nullptr &&
                self->quitFlushTimer_ != ports::kInvalidTimerHandle) {
                self->scheduler_->cancel(self->quitFlushTimer_);
                self->quitFlushTimer_ = ports::kInvalidTimerHandle;
            }
            auto cb = std::move(state->cb);
            if (cb) { cb(); }
        };
        if (!sendFn(finish)) {
            finish();
            return;
        }
        if (scheduler_ != nullptr) {
            if (quitFlushTimer_ != ports::kInvalidTimerHandle) {
                scheduler_->cancel(quitFlushTimer_);
            }
            quitFlushTimer_ = scheduler_->scheduleOnce(kQuitFlushTimeoutMs, finish);
        }
    };

    if (transport_ != nullptr && !targetPcId.isEmpty() && !quitV8StreamId.isEmpty() &&
        transport_->pcIsLiveAndGranted(targetPcId)) {
        dispatchWithTimeout([&](const std::function<void()>& finish) {
            return transport_->deleteScreenStream(
                targetPcId, quitV8StreamId, ScreenSessionRegistry::acceptLanguageHeader(),
                /*stopApp=*/false, this, [finish](const models::ScreenStateDto&) {
                    if (finish) { finish(); }
                });
        });
        return;
    }

    if (transport_ != nullptr && !targetPcId.isEmpty() && !stopDelta.empty()) {
        models::ScreenPostDto write;
        if (stopDelta.video.has_value()) { write.video = QString::fromStdString(*stopDelta.video); }
        if (stopDelta.audio.has_value()) { write.audio = QString::fromStdString(*stopDelta.audio); }
        dispatchWithTimeout([&](const std::function<void()>& finish) {
            return transport_->postScreenAction(
                targetPcId, ScreenSessionRegistry::acceptLanguageHeader(), write, this,
                [finish](const models::ScreenStateDto&) {
                    if (finish) { finish(); }
                });
        });
        return;
    }

    if (onDone) { onDone(); }
}

QString PowerLifecycleBridge::macAddressForPc(const QString& pcId) const {
    if (pcId.isEmpty() || !hostPower_.macAddressForPc) { return {}; }
    return hostPower_.macAddressForPc(pcId);
}

bool PowerLifecycleBridge::canWakePc(const QString& pcId) const {
    return dish::net::parseMacAddress(macAddressForPc(pcId).toStdString()).has_value();
}

void PowerLifecycleBridge::cancelWakeTimer(WakeRecord& rec) {
    if (scheduler_ != nullptr && rec.timer != ports::kInvalidTimerHandle) {
        scheduler_->cancel(rec.timer);
        rec.timer = ports::kInvalidTimerHandle;
    }
}

void PowerLifecycleBridge::pollWakingHost(const QString& pcId) {
    const bool isMoon = hostPower_.isMoonlightHost && hostPower_.isMoonlightHost(pcId);
    if (isMoon) {
        if (hostPower_.probeMoonlightHost) { hostPower_.probeMoonlightHost(pcId); }
    } else if (hostPower_.reconnectSatellite) {
        hostPower_.reconnectSatellite(pcId);
    }
}

void PowerLifecycleBridge::scheduleWakeTick(const QString& pcId, std::uint64_t token) {
    if (scheduler_ == nullptr) { return; }
    auto it = wakeSessions_.find(pcId.toStdString());
    if (it == wakeSessions_.end()) { return; }
    cancelWakeTimer(it->second);
    QPointer<PowerLifecycleBridge> self(this);
    it->second.timer =
        scheduler_->scheduleOnce(dish::net::kWakePollIntervalMs, [self, pcId, token] {
            if (self != nullptr) { self->onWakeTick(pcId, token); }
        });
}

void PowerLifecycleBridge::onWakeTick(const QString& pcId, std::uint64_t token) {
    auto it = wakeSessions_.find(pcId.toStdString());
    if (it == wakeSessions_.end()) { return; }
    it->second.timer = ports::kInvalidTimerHandle;
    const std::int64_t nowMs = clock_ != nullptr ? clock_->nowMs() : 0;
    const auto outcome = it->second.state.onTick(nowMs, token);
    switch (outcome.action) {
    case dish::net::WakeTickAction::Ignore:
        return;
    case dish::net::WakeTickAction::Poll:
        if (outcome.phaseChanged) { emit wakeStateChanged(pcId); }
        pollWakingHost(pcId);
        // Re-check: pollWakingHost may have settled the host synchronously in tests.
        if (const auto after = wakeSessions_.find(pcId.toStdString());
            after != wakeSessions_.end() && after->second.state.attemptToken == token &&
            dish::net::isWakeActive(after->second.state.phase)) {
            scheduleWakeTick(pcId, token);
        }
        return;
    case dish::net::WakeTickAction::TimedOut:
        emit wakeStateChanged(pcId);
        emit wakeTimedOut(pcId);
        return;
    }
}

bool PowerLifecycleBridge::wakePc(const QString& pcId, const QString& queuedAppId) {
    const QString mac = macAddressForPc(pcId);
    if (mac.isEmpty() || !hostPower_.sendWakeOnLan) { return false; }
    const QString lastIp = hostPower_.lastIpForPc ? hostPower_.lastIpForPc(pcId) : QString();
    const bool sent = hostPower_.sendWakeOnLan(mac.toStdString(), lastIp.toStdString());
    if (!sent) { return false; }

    auto& rec = wakeSessions_[pcId.toStdString()];
    cancelWakeTimer(rec);
    const std::int64_t nowMs = clock_ != nullptr ? clock_->nowMs() : 0;
    const std::optional<std::string> appOpt =
        queuedAppId.isEmpty() ? std::nullopt
                              : std::optional<std::string>(queuedAppId.toStdString());
    const std::uint64_t token = rec.state.start(nowMs, appOpt);
    emit wakeStateChanged(pcId);
    pollWakingHost(pcId);
    if (const auto after = wakeSessions_.find(pcId.toStdString());
        after != wakeSessions_.end() && after->second.state.attemptToken == token &&
        dish::net::isWakeActive(after->second.state.phase)) {
        scheduleWakeTick(pcId, token);
    }
    return true;
}

void PowerLifecycleBridge::cancelWakePc(const QString& pcId) {
    if (pcId.isEmpty()) { return; }
    auto it = wakeSessions_.find(pcId.toStdString());
    if (it == wakeSessions_.end()) { return; }
    cancelWakeTimer(it->second);
    const bool changed = it->second.state.cancel();
    if (changed) { emit wakeStateChanged(pcId); }
}

void PowerLifecycleBridge::notifyPcOnline(const QString& pcId) {
    if (pcId.isEmpty()) { return; }
    auto it = wakeSessions_.find(pcId.toStdString());
    if (it == wakeSessions_.end()) { return; }
    cancelWakeTimer(it->second);
    const auto outcome = it->second.state.onPcOnline();
    if (outcome.phaseChanged) { emit wakeStateChanged(pcId); }
    if (outcome.launchAppId.has_value() && hostPower_.launchQueuedApp) {
        hostPower_.launchQueuedApp(pcId, QString::fromStdString(*outcome.launchAppId));
    }
}

void PowerLifecycleBridge::forgetPc(const QString& pcId) {
    if (pcId.isEmpty()) { return; }
    auto it = wakeSessions_.find(pcId.toStdString());
    if (it == wakeSessions_.end()) { return; }
    cancelWakeTimer(it->second);
    const bool changed = it->second.state.onPcForgotten();
    wakeSessions_.erase(it);
    if (changed) { emit wakeStateChanged(pcId); }
}

dish::net::WakePhase PowerLifecycleBridge::wakePhase(const QString& pcId) const noexcept {
    const auto it = wakeSessions_.find(pcId.toStdString());
    if (it == wakeSessions_.end()) { return dish::net::WakePhase::Idle; }
    return it->second.state.phase;
}

void PowerLifecycleBridge::putPcToSleep(const QString& pcId,
                                        std::function<void(bool ok)> onResult) {
    if (pcId.isEmpty()) { return; }
    if (hostPower_.isMoonlightHost && hostPower_.isMoonlightHost(pcId)) { return; }
    if (!hostPower_.requestSatelliteSleep) { return; }
    QPointer<PowerLifecycleBridge> self(this);
    hostPower_.requestSatelliteSleep(
        pcId, [self, cb = std::move(onResult)](int httpStatus, bool reachable, const QString&) {
            if (self == nullptr) { return; }
            const bool ok = reachable && httpStatus >= 200 && httpStatus < 300;
            if (cb) { cb(ok); }
        });
}

} // namespace dish::composer
