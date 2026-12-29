// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/ScreenSessionRegistry.h"

#include "composer/ScreenStateMerger.h"
#include "source/screen/CastTargetPoller.h"
#include "source/screen/IScreenControlTransport.h"

#include <QLocale>
#include <QPointer>
#include <QSet>
#include <QStringList>

#include <algorithm>
#include <utility>

namespace dish::composer {

ScreenSessionRegistry::ScreenSessionRegistry(source::screen::IScreenControlTransport* transport,
                                             source::screen::CastTargetPoller* castPoller,
                                             ports::IClock* clock,
                                             ports::ITimerScheduler* scheduler, QObject* parent)
    : QObject(parent), transport_(transport), castPoller_(castPoller), clock_(clock),
      scheduler_(scheduler) {
    seedRememberedGrants();
    if (transport_ != nullptr) {
        QObject::connect(transport_, &source::screen::IScreenControlTransport::poolChanged, this,
                         &ScreenSessionRegistry::syncConnectionsFromPool);
        QObject::connect(transport_, &source::screen::IScreenControlTransport::screenGrantChanged,
                         this, &ScreenSessionRegistry::onScreenGrantChanged);
        QObject::connect(transport_,
                         &source::screen::IScreenControlTransport::screenStateEpochChanged, this,
                         &ScreenSessionRegistry::onScreenStateEpochChanged);
    }
}

ScreenSessionRegistry::~ScreenSessionRegistry() { stop(); }

void ScreenSessionRegistry::stop() {
    stopped_ = true;
    clearRestartBackoff();
    if (scheduler_ != nullptr && transientTimer_ != ports::kInvalidTimerHandle) {
        scheduler_->cancel(transientTimer_);
        transientTimer_ = ports::kInvalidTimerHandle;
    }
}

QString ScreenSessionRegistry::acceptLanguageHeader() {
    const QStringList langs = QLocale::system().uiLanguages();
    if (!langs.isEmpty() && !langs.first().trimmed().isEmpty()) { return langs.first().trimmed(); }
    return QStringLiteral("en");
}

std::int64_t ScreenSessionRegistry::nowMs() const noexcept {
    return clock_ != nullptr ? clock_->nowMs() : 0;
}

std::uint64_t ScreenSessionRegistry::steadyNowUs() const noexcept {
    return clock_ != nullptr ? clock_->steadyNowUs() : 0ULL;
}

bool ScreenSessionRegistry::isVisibleInSession(const QString& pcId) const {
    const auto it = entries_.constFind(pcId);
    return it != entries_.constEnd() && it->visibleInSession;
}

bool ScreenSessionRegistry::speaksMultiStreamV8(const QString& pcId) const {
    if (transport_ == nullptr || pcId.isEmpty() || !transport_->speaksProtocolV8(pcId)) {
        return false;
    }
    const auto it = entries_.constFind(pcId);
    if (it == entries_.constEnd()) { return true; }
    const auto& liveState = it.value().liveState;
    if (!liveState.has_value()) { return true; }
    const auto& st = *liveState;
    return st.multiStream || !st.streams.isEmpty() || st.capacity.has_value();
}

const ScreenPcEntry* ScreenSessionRegistry::findEntry(const QString& pcId) const {
    const auto it = entries_.constFind(pcId);
    return it != entries_.constEnd() ? &it.value() : nullptr;
}

ScreenPcEntry* ScreenSessionRegistry::findMutableEntry(const QString& pcId) {
    auto it = entries_.find(pcId);
    return it != entries_.end() ? &it.value() : nullptr;
}

ScreenPcEntry& ScreenSessionRegistry::ensureEntry(const QString& pcId) { return entries_[pcId]; }

PcScreenView ScreenSessionRegistry::snapshotFor(const QString& pcId, bool holdsViewer) const {
    return screen_merge::buildPcScreenView(pcId, findEntry(pcId), holdsViewer, castPoller_);
}

dish::screen::ScreenWriteContext
ScreenSessionRegistry::writeContextFor(const QString& pcId, bool holdsViewer,
                                       std::uint32_t activeStreamId) const {
    return screen_merge::buildWriteContext(findEntry(pcId), holdsViewer, activeStreamId);
}

void ScreenSessionRegistry::seedRememberedGrants() {
    if (transport_ == nullptr) { return; }
    for (const auto& grant : transport_->rememberedScreenGrants()) {
        if (!grant.granted || grant.id.isEmpty()) { continue; }
        ScreenPcEntry& entry = entries_[grant.id];
        entry.visibleInSession = true;
        entry.rememberedApps = grant.apps;
    }
}

void ScreenSessionRegistry::syncConnectionsFromPool() {
    if (transport_ == nullptr || stopped_) { return; }
    bool anyChanged = false;

    const QSet<QString> knownIds = transport_->knownPcIds();
    for (auto it = entries_.begin(); it != entries_.end();) {
        if (!knownIds.contains(it.key())) {
            const QString goneId = it.key();
            if (restartBackoff_.pcId == goneId.toStdString()) { clearRestartBackoff(); }
            if (castPoller_ != nullptr) { castPoller_->clearPc(goneId); }
            it = entries_.erase(it);
            emit pcRemoved(goneId);
            anyChanged = true;
        } else {
            ++it;
        }
    }

    for (const auto& conn : transport_->connectedPcs()) {
        const QString& pcId = conn.pcId;
        const bool isLive = conn.linkPhase == source::screen::PcLinkPhase::Live;
        const bool isLinking = conn.linkPhase == source::screen::PcLinkPhase::Linking;
        const bool isFaltering = conn.linkPhase == source::screen::PcLinkPhase::Faltering;

        if (conn.screenGranted) {
            ScreenPcEntry& entry = entries_[pcId];
            if (!entry.visibleInSession) {
                entry.visibleInSession = true;
                anyChanged = true;
            }
        }
        auto entryIt = entries_.find(pcId);
        if (entryIt == entries_.end()) { continue; }
        ScreenPcEntry& entry = entryIt.value();

        if (isLive) {
            if (entry.lastSessionRevision != conn.sessionRevision) {
                entry.lastSessionRevision = conn.sessionRevision;
                entry.liveState.reset();
                entry.lastSeenSoundEndedEpoch = 0U;
                entry.orphanCleanupSent = false;
                entry.closingApp = false;
                entry.closingAppId.clear();
                entry.stillRunningAppId.clear();
                entry.stillRunningAppName.clear();
                if (conn.screenGranted) {
                    requestScreenState(pcId);
                    emit pcBecameLiveGranted(pcId);
                } else if (entry.pendingAppId.has_value()) {
                    entry.pendingAppId.reset();
                    anyChanged = true;
                }
            } else if (conn.screenGranted) {
                emit pcBecameLiveGranted(pcId);
            }
        } else if (!isLinking && !isFaltering) {
            const bool hadLive = entry.liveState.has_value() || entry.pendingAppId.has_value();
            clearPcLiveState(pcId, /*clearPending=*/true);
            if (hadLive) { anyChanged = true; }
        }
    }
    if (anyChanged) { emit changed(); }
}

void ScreenSessionRegistry::onScreenGrantChanged(const QString& pcId) {
    if (transport_ == nullptr || stopped_) { return; }
    bool granted = false;
    bool isLive = false;
    bool found = false;
    for (const auto& conn : transport_->connectedPcs()) {
        if (conn.pcId == pcId) {
            granted = conn.screenGranted;
            isLive = conn.linkPhase == source::screen::PcLinkPhase::Live;
            found = true;
            break;
        }
    }
    if (!found) { return; }
    if (granted) {
        ScreenPcEntry& entry = entries_[pcId];
        entry.visibleInSession = true;
        entry.orphanCleanupSent = false;
        if (isLive) { requestScreenState(pcId); }
    } else if (entries_.contains(pcId)) {
        clearPcLiveState(pcId, /*clearPending=*/true);
    }
    emit changed();
}

void ScreenSessionRegistry::onScreenStateEpochChanged(const QString& pcId, std::uint32_t epoch) {
    if (stopped_ || transport_ == nullptr || !transport_->pcIsLiveAndGranted(pcId)) { return; }
    if (const auto* entry = findEntry(pcId);
        entry != nullptr && entry->liveState.has_value() && entry->liveState->epoch == epoch) {
        return;
    }
    requestScreenState(pcId);
}

void ScreenSessionRegistry::requestScreenState(const QString& pcId) {
    if (transport_ == nullptr || stopped_ || !transport_->pcIsLiveAndGranted(pcId)) { return; }
    ScreenPcEntry& entry = entries_[pcId];
    if (entry.fetchInFlight) {
        entry.fetchQueued = true;
        return;
    }
    entry.fetchInFlight = true;
    entry.fetchQueued = false;

    QPointer<ScreenSessionRegistry> self(this);
    const bool sent = transport_->fetchScreenState(
        pcId, acceptLanguageHeader(), this, [self, pcId](const models::ScreenStateDto& state) {
            if (self == nullptr || self->stopped_) { return; }
            auto it = self->entries_.find(pcId);
            if (it == self->entries_.end()) { return; }
            it->fetchInFlight = false;
            const bool requeue = it->fetchQueued;
            it->fetchQueued = false;
            const auto ctx = self->playWindowContextFn_ ? self->playWindowContextFn_()
                                                        : std::pair<QString, std::uint32_t>{};
            self->applyScreenStateReply(pcId, state, ScreenWritePurpose::Generic, QString(),
                                        ctx.first, ctx.second);
            if (requeue) { self->requestScreenState(pcId); }
        });
    if (!sent) { entry.fetchInFlight = false; }
}

void ScreenSessionRegistry::refreshDisplays(const QString& pcId) {
    if (transport_ == nullptr || stopped_ || !transport_->pcIsLiveAndGranted(pcId)) { return; }
    QPointer<ScreenSessionRegistry> self(this);
    transport_->fetchScreenDisplays(pcId, this, [self, pcId](const models::ScreenDisplaysDto& dto) {
        if (self == nullptr || self->stopped_ || !dto.reachable || dto.httpStatus != 200) {
            return;
        }
        auto it = self->entries_.find(pcId);
        if (it == self->entries_.end()) { return; }
        auto& liveState = it.value().liveState;
        if (!liveState.has_value()) { liveState.emplace(); }
        if (screen_merge::mergeDisplaysDto(*liveState, dto)) { emit self->changed(); }
    });
}

void ScreenSessionRegistry::refreshRosterV8(const QString& pcId) {
    if (transport_ == nullptr || stopped_ || !transport_->pcIsLiveAndGranted(pcId) ||
        !speaksMultiStreamV8(pcId)) {
        return;
    }
    QPointer<ScreenSessionRegistry> self(this);
    transport_->fetchScreenStreams(
        pcId, this, [self, pcId](const models::ScreenStreamsListDto& dto) {
            if (self == nullptr || self->stopped_ || !dto.reachable || dto.httpStatus != 200) {
                return;
            }
            auto it = self->entries_.find(pcId);
            if (it == self->entries_.end()) { return; }
            auto& liveState = it.value().liveState;
            if (!liveState.has_value()) { liveState.emplace(); }
            const QString selfId =
                self->transport_ != nullptr ? self->transport_->deviceId() : QString();
            screen_merge::mergeRosterDto(*liveState, dto, selfId);
            emit self->changed();
        });
}

void ScreenSessionRegistry::closeApp(const QString& pcId, const QString& appId, bool force) {
    if (pcId.isEmpty() || appId.isEmpty() || stopped_ || transport_ == nullptr ||
        !transport_->pcIsLiveAndGranted(pcId)) {
        return;
    }
    const std::int64_t curMs = nowMs();
    ScreenPcEntry& entry = entries_[pcId];
    entry.closingApp = true;
    entry.closingAppId = appId;
    entry.closingStartedMs = curMs;
    if (entry.stillRunningAppId == appId || force) {
        entry.stillRunningAppId.clear();
        entry.stillRunningAppName.clear();
    }
    transients_.stillRunningUntilMs = 0;
    scheduleNextTransient();
    emit changed();

    QPointer<ScreenSessionRegistry> self(this);
    const bool sent = transport_->closeScreenApp(
        pcId, appId, acceptLanguageHeader(), force, this,
        [self, pcId, appId](const models::ScreenStateDto& state) {
            if (self == nullptr || self->stopped_) { return; }
            const auto ctx = self->playWindowContextFn_ ? self->playWindowContextFn_()
                                                        : std::pair<QString, std::uint32_t>{};
            self->applyScreenStateReply(pcId, state, ScreenWritePurpose::Generic, appId, ctx.first,
                                        ctx.second);
        });
    if (!sent) {
        entry.closingApp = false;
        entry.closingAppId.clear();
        entry.closingStartedMs = 0;
        emit changed();
    }
}

void ScreenSessionRegistry::dismissStillRunningBanner(const QString& pcId) {
    bool moved = false;
    if (transients_.stillRunningUntilMs != 0) {
        transients_.stillRunningUntilMs = 0;
        moved = true;
    }
    if (pcId.isEmpty()) {
        for (auto& entry : entries_) {
            if (!entry.stillRunningAppId.isEmpty()) {
                entry.stillRunningAppId.clear();
                entry.stillRunningAppName.clear();
                moved = true;
            }
        }
    } else if (auto it = entries_.find(pcId);
               it != entries_.end() && !it->stillRunningAppId.isEmpty()) {
        it->stillRunningAppId.clear();
        it->stillRunningAppName.clear();
        moved = true;
    }
    if (moved) { emit changed(); }
}

void ScreenSessionRegistry::cancelPendingPlay(const QString& pcId) {
    bool moved = false;
    if (pcId.isEmpty()) {
        for (auto& entry : entries_) {
            if (entry.pendingAppId.has_value()) {
                entry.pendingAppId.reset();
                moved = true;
            }
        }
    } else if (auto it = entries_.find(pcId);
               it != entries_.end() && it->pendingAppId.has_value()) {
        it->pendingAppId.reset();
        moved = true;
    }
    if (moved) { emit changed(); }
}

void ScreenSessionRegistry::setMainWindowVisible(bool visible) {
    if (mainWindowVisible_ == visible) { return; }
    mainWindowVisible_ = visible;
    if (visible && deferredSoundNotice_.has_value()) {
        const std::int64_t ageMs = nowMs() - deferredSoundNotice_->setAtMs;
        const DeferredSoundNotice pending = *deferredSoundNotice_;
        deferredSoundNotice_.reset();
        if (ageMs >= 0 && ageMs < dish::screen::kLocalEndingExpiryMs &&
            pending.notice != dish::screen::SoundEndingNotice::None) {
            const QString label =
                transport_ != nullptr ? transport_->pcLabelFor(pending.pcId) : pending.pcId;
            emit soundEndingNotice(pending.pcId, label, static_cast<int>(pending.notice));
        }
    }
}

void ScreenSessionRegistry::setReconfigureNotice(const QString& pcId, const QString& activePlayPcId,
                                                 const QString& notice) {
    if (pcId.isEmpty() || pcId != activePlayPcId) { return; }
    transients_.setReconfigureNotice(notice.toStdString(), nowMs());
    scheduleNextTransient();
    emit changed();
}

void ScreenSessionRegistry::applyScreenStateReply(
    const QString& pcId, const models::ScreenStateDto& state, ScreenWritePurpose purpose,
    const QString& requestedTarget, const QString& activePlayPcId, std::uint32_t activeStreamId) {
    auto it = entries_.find(pcId);
    if (it == entries_.end()) { return; }
    ScreenPcEntry& entry = it.value();

    const std::int64_t curMs = nowMs();
    screen_merge::expireLocalEndings(entries_, curMs);
    if (!state.reachable || state.httpStatus != 200) {
        const bool hasPic = activeHasPictureFn_ ? activeHasPictureFn_() : false;
        handleScreenErrorReply(pcId, state, purpose, requestedTarget, activePlayPcId, hasPic);
        scheduleNextTransient();
        emit changed();
        return;
    }

    const QString selfId = transport_ != nullptr ? transport_->deviceId() : QString();
    entry.liveState = screen_merge::enrichSelfIdentity(state, selfId);
    if (!state.apps.isEmpty()) { entry.rememberedApps = state.apps; }
    screen_merge::reconcileClosingAndStillRunning(entry, state);

    if (dish::screen::parsePlaceKind(state.video.on.toStdString()) !=
        dish::screen::PlaceKind::None) {
        entry.localPictureEnding.reset();
        entry.localEndingSetMs = 0;
    }

    if (const auto notice = screen_merge::extractNewSoundEndingNotice(entry, state);
        notice != dish::screen::SoundEndingNotice::None) {
        if (!activePlayPcId.isEmpty() && activePlayPcId == pcId) {
            if (notice == dish::screen::SoundEndingNotice::CouldNotPlaySound) {
                transients_.armSoundFailed(curMs);
            } else if (notice == dish::screen::SoundEndingNotice::SoundStopped) {
                transients_.armSoundOff(curMs);
            } else {
                transients_.armSoundOff(curMs);
                emitOrDeferSoundNotice(pcId, notice);
            }
        } else {
            emitOrDeferSoundNotice(pcId, notice);
        }
    }

    if (purpose == ScreenWritePurpose::ApplyQuickSettings) {
        transients_.applyingSettingsUntilMs = 0;
        if (state.stream.has_value() && state.stream->id == activeStreamId) {
            transients_.switchingSettingsUntilMs = 0;
        }
    }

    emit stateReplyReadyForReconcile(pcId, state);

    if (purpose == ScreenWritePurpose::Generic && entry.pendingAppId.has_value()) {
        const QString appId = *entry.pendingAppId;
        entry.pendingAppId.reset();
        if (transport_ != nullptr && transport_->pcIsLiveAndGranted(pcId)) {
            emit pendingPlayReady(pcId, appId);
        }
    }

    scheduleNextTransient();
    emit changed();
}

void ScreenSessionRegistry::handleScreenErrorReply(
    const QString& pcId, const models::ScreenStateDto& state, ScreenWritePurpose purpose,
    const QString& requestedTarget, const QString& activePlayPcId, bool activeHasPicture) {
    auto it = entries_.find(pcId);
    if (it == entries_.end()) { return; }
    ScreenPcEntry& entry = it.value();
    const std::int64_t curMs = nowMs();
    const QString code = state.code.value_or(QString());
    const QString error = state.error.value_or(QString());
    entry.pendingAppId.reset();

    if (state.httpStatus == 403 && code == QLatin1String("SCREEN_NOT_GRANTED")) {
        clearPcLiveState(pcId, /*clearPending=*/true);
        return;
    }
    if (state.httpStatus == 404 && error == QLatin1String("unknownTarget")) {
        const QString goneName =
            castPoller_ != nullptr ? castPoller_->evictTarget(pcId, requestedTarget) : QString();
        setLocalPictureEnding(pcId, dish::screen::EndReason::CastTargetGone);
        emit castTargetGone(pcId, requestedTarget, goneName);
        return;
    }
    if (state.httpStatus == 404 && error == QLatin1String("unknownApp")) {
        setLocalPictureEnding(pcId, dish::screen::EndReason::LaunchFailed);
        if (activePlayPcId == pcId && !activeHasPicture) { emit closePlayWindowOnError(pcId); }
        requestScreenState(pcId);
        return;
    }
    if (purpose == ScreenWritePurpose::SoundToggle) {
        if (!activePlayPcId.isEmpty() && activePlayPcId == pcId) {
            transients_.armSoundFailed(curMs);
        } else {
            emitOrDeferSoundNotice(pcId, dish::screen::SoundEndingNotice::CouldNotPlaySound);
        }
        return;
    }
    if (purpose == ScreenWritePurpose::PlayApp || purpose == ScreenWritePurpose::ShowHere ||
        purpose == ScreenWritePurpose::ShowOnCast) {
        setLocalPictureEnding(pcId, purpose == ScreenWritePurpose::PlayApp
                                        ? dish::screen::EndReason::LaunchFailed
                                        : dish::screen::EndReason::CaptureFailed);
        if (activePlayPcId == pcId && !activeHasPicture) { emit closePlayWindowOnError(pcId); }
    }
}

void ScreenSessionRegistry::setLocalPictureEnding(const QString& pcId,
                                                  dish::screen::EndReason reason) {
    ScreenPcEntry& entry = entries_[pcId];
    entry.localPictureEnding = reason;
    entry.localEndingSetMs = nowMs();
    scheduleNextTransient();
}

void ScreenSessionRegistry::clearLocalPictureEnding(const QString& pcId) {
    if (auto it = entries_.find(pcId); it != entries_.end()) {
        it->localPictureEnding.reset();
        it->localEndingSetMs = 0;
    }
}

void ScreenSessionRegistry::clearPcLiveState(const QString& pcId, bool clearPending) {
    auto it = entries_.find(pcId);
    if (it == entries_.end()) { return; }
    ScreenPcEntry& entry = it.value();
    entry.liveState.reset();
    entry.closingApp = false;
    entry.closingAppId.clear();
    entry.closingStartedMs = 0;
    entry.stillRunningAppId.clear();
    entry.stillRunningAppName.clear();
    entry.orphanCleanupSent = false;
    if (clearPending) { entry.pendingAppId.reset(); }
    if (restartBackoff_.pcId == pcId.toStdString()) { clearRestartBackoff(); }
    if (castPoller_ != nullptr) { castPoller_->clearPc(pcId); }
    emit pcLiveStateCleared(pcId);
}

void ScreenSessionRegistry::armRestartBackoff(const QString& pcId, std::uint32_t endedStreamId) {
    restartBackoff_.arm(pcId.toStdString(), endedStreamId, nowMs());
    scheduleNextTransient();
}

void ScreenSessionRegistry::clearRestartBackoff() { restartBackoff_.clear(); }

void ScreenSessionRegistry::emitOrDeferSoundNotice(const QString& pcId,
                                                   dish::screen::SoundEndingNotice notice) {
    if (notice == dish::screen::SoundEndingNotice::None) { return; }
    if (mainWindowVisible_) {
        const QString label = transport_ != nullptr ? transport_->pcLabelFor(pcId) : pcId;
        emit soundEndingNotice(pcId, label, static_cast<int>(notice));
    } else {
        deferredSoundNotice_ = DeferredSoundNotice{pcId, notice, nowMs()};
    }
}

void ScreenSessionRegistry::scheduleNextTransient() {
    if (stopped_ || scheduler_ == nullptr) { return; }
    const std::int64_t curMs = nowMs();
    const std::int64_t restartMs = restartBackoff_.active() ? restartBackoff_.nextRetryMs : 0;
    const std::int64_t extraEarliest = screen_merge::earliestEntryDeadlineMs(entries_, restartMs);
    if (transientTimer_ != ports::kInvalidTimerHandle) {
        scheduler_->cancel(transientTimer_);
        transientTimer_ = ports::kInvalidTimerHandle;
    }
    if (const auto delay = transients_.nextDelayMs(curMs, extraEarliest); delay.has_value()) {
        QPointer<ScreenSessionRegistry> self(this);
        transientTimer_ = scheduler_->scheduleOnce(*delay, [self] {
            if (self != nullptr) { self->onTransientTimerTimeout(); }
        });
    }
}

void ScreenSessionRegistry::onTransientTimerTimeout() {
    transientTimer_ = ports::kInvalidTimerHandle;
    if (stopped_) { return; }
    const std::int64_t curMs = nowMs();
    bool anyChanged = transients_.expire(curMs);
    if (screen_merge::expireClosingApps(entries_, curMs)) { anyChanged = true; }
    if (screen_merge::expireLocalEndings(entries_, curMs)) { anyChanged = true; }
    if (restartBackoff_.isDue(curMs)) {
        const QString target = QString::fromStdString(restartBackoff_.pcId);
        const bool live = transport_ != nullptr && transport_->pcIsLiveAndGranted(target);
        const auto action = restartBackoff_.onTimeout(curMs, live);
        if (action == dish::reducer::RestartTimeoutAction::RetryFetch) {
            requestScreenState(target);
        } else if (action == dish::reducer::RestartTimeoutAction::Exhausted) {
            setLocalPictureEnding(target, dish::screen::EndReason::ViewerLost);
            emit restartBackoffExhausted(target);
        }
        anyChanged = true;
    }
    scheduleNextTransient();
    if (anyChanged) { emit changed(); }
}

bool ScreenSessionRegistry::expireLocalEndings(std::int64_t curMs) {
    return screen_merge::expireLocalEndings(entries_, curMs);
}

} // namespace dish::composer
