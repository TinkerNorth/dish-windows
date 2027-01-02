// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/MultiStreamController.h"

#include "composer/MediaPipelineSupervisor.h"
#include "composer/MultiStreamProjection.h"
#include "source/screen/CastTargetPoller.h"
#include "source/screen/IScreenControlTransport.h"

#include <QPointer>

#include <utility>

namespace dish::composer {

MultiStreamController::MultiStreamController(source::screen::IScreenControlTransport* transport,
                                             ScreenSessionRegistry* registry,
                                             MediaPipelineSupervisor* media,
                                             source::screen::CastTargetPoller* castPoller,
                                             QObject* parent)
    : QObject(parent), transport_(transport), registry_(registry), media_(media),
      castPoller_(castPoller) {
    if (registry_ != nullptr) {
        registry_->setPlayWindowContextFn([this]() -> std::pair<QString, std::uint32_t> {
            if (media_ == nullptr) { return {}; }
            return {media_->playWindowOpen() ? media_->playWindowPcId() : QString(),
                    media_->activeStreamId()};
        });
        registry_->setActiveHasPictureFn(
            [this]() { return media_ != nullptr && media_->activeHasPicture(); });
        QObject::connect(registry_, &ScreenSessionRegistry::changed, this, [this] {
            syncMediaSideEffects();
            emit changed();
        });
        const auto onPcGone = [this](const QString& pcId) {
            if (media_ != nullptr) {
                if (media_->activeViewerPcId() == pcId) {
                    clearV8SessionState();
                    media_->stopActiveViewer(/*closePlayWin=*/true);
                }
                media_->clearPlayWindow(pcId);
                media_->clearSmtcPausedIf(pcId);
            }
            syncMediaSideEffects();
        };
        QObject::connect(registry_, &ScreenSessionRegistry::pcRemoved, this, onPcGone);
        QObject::connect(registry_, &ScreenSessionRegistry::pcLiveStateCleared, this, onPcGone);
        QObject::connect(registry_, &ScreenSessionRegistry::stateReplyReadyForReconcile, this,
                         &MultiStreamController::reconcileViewerForState);
        QObject::connect(registry_, &ScreenSessionRegistry::pendingPlayReady, this,
                         &MultiStreamController::playApp);
        QObject::connect(registry_, &ScreenSessionRegistry::closePlayWindowOnError, this,
                         [this](const QString& pcId) {
                             if (media_ != nullptr && !media_->activeHasPicture()) {
                                 media_->clearPlayWindow(pcId);
                             }
                         });
        QObject::connect(registry_, &ScreenSessionRegistry::restartBackoffExhausted, this,
                         [this](const QString& pcId) {
                             if (media_ != nullptr && !media_->activeHasPicture()) {
                                 media_->clearPlayWindow(pcId);
                             }
                         });
    }
    if (media_ != nullptr) {
        QObject::connect(media_, &MediaPipelineSupervisor::changed, this,
                         &MultiStreamController::changed);
        QObject::connect(media_, &MediaPipelineSupervisor::firstFrameClearedSettingsTransients,
                         this, [this] {
                             if (registry_ != nullptr) {
                                 registry_->transients().clearSettingsTransients();
                             }
                         });
        QObject::connect(media_, &MediaPipelineSupervisor::audioSystemStopped, this,
                         &MultiStreamController::onAudioSystemStopped);
        QObject::connect(media_, &MediaPipelineSupervisor::smtcPlayRequested, this,
                         &MultiStreamController::onSmtcPlayRequested);
        QObject::connect(media_, &MediaPipelineSupervisor::smtcPauseRequested, this,
                         &MultiStreamController::onSmtcPauseRequested);
        QObject::connect(media_, &MediaPipelineSupervisor::decoderSpent, this,
                         &MultiStreamController::onDecoderSpent);
        QObject::connect(media_, &MediaPipelineSupervisor::streamEnded, this,
                         &MultiStreamController::onStreamEnded);
        QObject::connect(media_, &MediaPipelineSupervisor::streamSilent, this,
                         [this](const QString& pcId) {
                             if (registry_ != nullptr) { registry_->requestScreenState(pcId); }
                         });
    }
    if (castPoller_ != nullptr) {
        QObject::connect(castPoller_, &source::screen::CastTargetPoller::changed, this,
                         &MultiStreamController::changed);
    }
}

bool MultiStreamController::isVisibleInSession(const QString& pcId) const {
    return registry_ != nullptr && registry_->isVisibleInSession(pcId);
}

bool MultiStreamController::speaksMultiStreamV8(const QString& pcId) const {
    return registry_ != nullptr && registry_->speaksMultiStreamV8(pcId);
}

bool MultiStreamController::hasActiveScreenOrSound() const noexcept {
    return media_ != nullptr && media_->hasActiveScreenOrSound();
}

PcScreenView MultiStreamController::snapshotFor(const QString& pcId) const {
    if (registry_ == nullptr) {
        PcScreenView empty;
        empty.pcId = pcId;
        return empty;
    }
    return registry_->snapshotFor(pcId, media_ != nullptr && media_->holdsViewerFor(pcId));
}

PlayWindowView MultiStreamController::playWindowView() const {
    if (registry_ == nullptr || media_ == nullptr) { return {}; }
    return media_->playWindowView(*registry_, activeV8PcId_, activeV8StreamId_, activeV8AudioRoute_,
                                  activeV8AudioSource_);
}

void MultiStreamController::clearV8SessionState() {
    activeV8PcId_.clear();
    activeV8StreamId_.clear();
    activeV8CreatedAtMs_ = 0;
    activeV8HasVideo_ = false;
    activeV8HasAudio_ = false;
    activeV8AudioRoute_.clear();
    activeV8AudioSource_.clear();
}

dish::reducer::MultiStreamPcState
MultiStreamController::buildReducerState(const QString& pcId, bool isMoonlightHost,
                                         bool localPlayOpen) const {
    if (registry_ == nullptr || pcId.isEmpty()) {
        dish::reducer::MultiStreamPcState out{};
        if (localPlayOpen) { out.phase = dish::reducer::MultiStreamPhase::LiveHere; }
        return out;
    }
    return multistream_proj::buildReducerState(
        snapshotFor(pcId), registry_->speaksMultiStreamV8(pcId), isMoonlightHost, localPlayOpen);
}

dish::reducer::MultiStreamCtaProjection
MultiStreamController::deriveCtaFor(const QString& pcId, bool isMoonlightHost,
                                    bool localPlayOpen) const {
    return dish::reducer::derivePlayCta(buildReducerState(pcId, isMoonlightHost, localPlayOpen),
                                        isMoonlightHost);
}

MultiStreamInfoView MultiStreamController::multiStreamInfoFor(const QString& pcId,
                                                              bool isMoonlightHost) const {
    if (registry_ == nullptr || pcId.isEmpty()) { return {}; }
    return multistream_proj::buildMultiStreamInfo(
        snapshotFor(pcId), registry_->speaksMultiStreamV8(pcId), isMoonlightHost);
}

std::vector<CastTargetView>
MultiStreamController::dedupedCastTargetsFor(const QString& pcId, bool isMoonlightHost) const {
    if (registry_ == nullptr || pcId.isEmpty()) { return {}; }
    return multistream_proj::dedupeCastTargets(snapshotFor(pcId), isMoonlightHost);
}

void MultiStreamController::stopOtherPcMediaBeforeTaking(const QString& nextPcId) {
    if (media_ == nullptr || registry_ == nullptr) { return; }
    const QString prevPcId =
        !media_->activeViewerPcId().isEmpty()
            ? media_->activeViewerPcId()
            : (media_->playWindowOpen() ? media_->playWindowPcId() : QString());
    if (prevPcId.isEmpty() || prevPcId == nextPcId) { return; }
    auto ctx = registry_->writeContextFor(prevPcId, media_->holdsViewerFor(prevPcId),
                                          media_->activeStreamId());
    if ((media_->activeViewerPcId() == prevPcId && media_->activeHasPicture()) ||
        (media_->playWindowOpen() && media_->playWindowPcId() == prevPcId)) {
        ctx.videoOn = dish::screen::PlaceKind::Self;
    }
    if (media_->activeViewerPcId() == prevPcId && media_->activeHasSound() &&
        !media_->activeHasPicture()) {
        ctx.audioOn = dish::screen::PlaceKind::Self;
        ctx.audioRoute = dish::screen::AudioRoute::Device;
    }
    const auto stopDelta =
        dish::screen::writeForUserAct(dish::screen::UserAct::AnotherPcTookMedia, ctx);
    if (registry_->restartBackoff().pcId == prevPcId.toStdString()) {
        registry_->clearRestartBackoff();
    }
    clearV8SessionState();
    media_->stopActiveViewer(/*closePlayWin=*/true);
    registry_->transients().clearPlayWindowTransients();
    if (!stopDelta.empty()) { sendDeltaWrite(prevPcId, stopDelta, ScreenWritePurpose::SwitchAway); }
}

bool MultiStreamController::sendDeltaWrite(const QString& pcId,
                                           const dish::screen::ScreenDeltaWrite& delta,
                                           ScreenWritePurpose purpose,
                                           const QString& requestedTarget) {
    if (transport_ == nullptr || registry_ == nullptr || media_ == nullptr || shuttingDown_ ||
        delta.empty() || !transport_->pcIsLiveAndGranted(pcId)) {
        return false;
    }

    models::ScreenPostDto write;
    if (delta.app.has_value()) { write.app = QString::fromStdString(*delta.app); }
    if (delta.video.has_value()) { write.video = QString::fromStdString(*delta.video); }
    if (delta.audio.has_value()) { write.audio = QString::fromStdString(*delta.audio); }

    const bool addingPicture = delta.video.has_value() && *delta.video == "self" &&
                               (!media_->holdsViewerFor(pcId) || !media_->activeHasPicture());
    const bool addingSound = delta.audio.has_value() && *delta.audio == "self" &&
                             (!media_->holdsViewerFor(pcId) || !media_->activeHasSound());
    if (delta.keep.has_value() && !addingPicture && !addingSound) { write.keep = delta.keep; }

    if (delta.needsViewer) {
        const auto viewerDto = media_->buildViewerDto(pcId);
        if (!viewerDto.has_value()) {
            if (purpose == ScreenWritePurpose::PlayApp || purpose == ScreenWritePurpose::ShowHere) {
                registry_->setLocalPictureEnding(pcId, dish::screen::EndReason::ViewerFailed);
                media_->clearPlayWindow(pcId);
                emit changed();
            }
            return false;
        }
        write.viewer = *viewerDto;
    }

    if (settingsResolver_ &&
        (purpose == ScreenWritePurpose::PlayApp || purpose == ScreenWritePurpose::ShowHere)) {
        const auto resolved =
            settingsResolver_(pcId, requestedTarget, media_->probeTargetDisplay());
        const auto qs =
            multistream_proj::buildQuickSettingsPostDto(resolved, /*includeAllExplicit=*/false);
        if (!qs.isEmpty()) { write.quickSettings = qs; }
        if (resolved.sessionMode != "auto") {
            write.sessionMode = QString::fromStdString(resolved.sessionMode);
        }
    }

    ScreenPcEntry& entry = registry_->ensureEntry(pcId);
    ++entry.writesInFlight;
    QPointer<MultiStreamController> self(this);
    const bool sent = transport_->postScreenAction(
        pcId, ScreenSessionRegistry::acceptLanguageHeader(), write, this,
        [self, pcId, purpose, requestedTarget](const models::ScreenStateDto& state) {
            if (self == nullptr || self->shuttingDown_ || self->registry_ == nullptr) { return; }
            if (auto* e = self->registry_->findMutableEntry(pcId);
                e != nullptr && e->writesInFlight > 0) {
                --e->writesInFlight;
            }
            const QString activePlayPc = (self->media_ != nullptr && self->media_->playWindowOpen())
                                             ? self->media_->playWindowPcId()
                                             : QString();
            const std::uint32_t streamId =
                self->media_ != nullptr ? self->media_->activeStreamId() : 0U;
            self->registry_->applyScreenStateReply(pcId, state, purpose, requestedTarget,
                                                   activePlayPc, streamId);
        });
    if (!sent && entry.writesInFlight > 0) { --entry.writesInFlight; }
    return sent;
}

void MultiStreamController::playApp(const QString& pcId, const QString& appId) {
    if (pcId.isEmpty() || appId.isEmpty() || shuttingDown_ || registry_ == nullptr ||
        media_ == nullptr || transport_ == nullptr) {
        return;
    }
    ScreenPcEntry& entry = registry_->ensureEntry(pcId);
    registry_->clearLocalPictureEnding(pcId);
    if (!transport_->pcIsLiveAndGranted(pcId)) {
        entry.pendingAppId = appId;
        transport_->reconnectRemembered(pcId);
        emit changed();
        return;
    }

    entry.pendingAppId.reset();
    const auto ctx =
        registry_->writeContextFor(pcId, media_->holdsViewerFor(pcId), media_->activeStreamId());
    const auto delta =
        dish::screen::writeForUserAct(dish::screen::UserAct::PlayAppTile, ctx, appId.toStdString());
    if (delta.empty()) { return; }

    const bool opensHere = delta.video.has_value() && *delta.video == "self";
    const bool alreadyHere = media_->playWindowOpen() && media_->playWindowPcId() == pcId;
    if (opensHere) {
        stopOtherPcMediaBeforeTaking(pcId);
        if (registry_->restartBackoff().pcId == pcId.toStdString()) {
            registry_->clearRestartBackoff();
        }
        media_->openPlayWindowFor(pcId);
    } else if (alreadyHere) {
        emit raisePlayWindowRequested();
    }

    triggerAutoBind(pcId, opensHere || alreadyHere);
    if (!sendDeltaWrite(pcId, delta, ScreenWritePurpose::PlayApp, appId) && opensHere) {
        media_->clearPlayWindow(pcId);
    }
    syncMediaSideEffects();
    emit changed();
}

void MultiStreamController::playAppOnCast(const QString& pcId, const QString& appId,
                                          const QString& targetId) {
    if (pcId.isEmpty() || appId.isEmpty() || targetId.isEmpty() || shuttingDown_ ||
        registry_ == nullptr || media_ == nullptr || transport_ == nullptr) {
        return;
    }
    registry_->clearLocalPictureEnding(pcId);
    if (!transport_->pcIsLiveAndGranted(pcId)) {
        transport_->reconnectRemembered(pcId);
        emit changed();
        return;
    }

    const auto ctx =
        registry_->writeContextFor(pcId, media_->holdsViewerFor(pcId), media_->activeStreamId());
    dish::screen::ScreenDeltaWrite delta{};
    delta.app = appId.toStdString();
    delta.video = targetId.toStdString();
    const bool keepSoundAlone = ctx.audioOn == dish::screen::PlaceKind::Self &&
                                ctx.audioRoute == dish::screen::AudioRoute::Device;
    if (!keepSoundAlone) { delta.audio = "picture"; }

    media_->clearPlayWindow(pcId);
    if (registry_->restartBackoff().pcId == pcId.toStdString()) {
        registry_->clearRestartBackoff();
    }
    if (media_->activeViewerPcId() == pcId && media_->activeHasPicture()) {
        if (keepSoundAlone) {
            media_->stopVideoPipelineOnly();
        } else {
            media_->markActiveHasPicture(false);
        }
    }

    triggerAutoBind(pcId, /*pictureOpensHere=*/false);
    sendDeltaWrite(pcId, delta, ScreenWritePurpose::ShowOnCast, targetId);
    syncMediaSideEffects();
    emit changed();
}

void MultiStreamController::showHere(const QString& pcId) {
    if (pcId.isEmpty() || shuttingDown_ || registry_ == nullptr || media_ == nullptr ||
        transport_ == nullptr || !transport_->pcIsLiveAndGranted(pcId)) {
        return;
    }
    registry_->clearLocalPictureEnding(pcId);
    const auto ctx =
        registry_->writeContextFor(pcId, media_->holdsViewerFor(pcId), media_->activeStreamId());
    const auto delta = dish::screen::writeForUserAct(dish::screen::UserAct::ShowHere, ctx);
    if (delta.empty()) { return; }

    if (media_->playWindowOpen() && media_->playWindowPcId() == pcId) {
        emit raisePlayWindowRequested();
        return;
    }
    stopOtherPcMediaBeforeTaking(pcId);
    media_->openPlayWindowFor(pcId);
    triggerAutoBind(pcId, /*pictureOpensHere=*/true);
    if (!sendDeltaWrite(pcId, delta, ScreenWritePurpose::ShowHere)) {
        media_->clearPlayWindow(pcId);
    }
    syncMediaSideEffects();
    emit changed();
}

void MultiStreamController::showOnCast(const QString& pcId, const QString& targetId) {
    if (pcId.isEmpty() || targetId.isEmpty() || shuttingDown_ || registry_ == nullptr ||
        media_ == nullptr || transport_ == nullptr || !transport_->pcIsLiveAndGranted(pcId)) {
        return;
    }
    registry_->clearLocalPictureEnding(pcId);
    const auto ctx =
        registry_->writeContextFor(pcId, media_->holdsViewerFor(pcId), media_->activeStreamId());
    const auto delta = dish::screen::writeForUserAct(dish::screen::UserAct::ShowOnCast, ctx,
                                                     targetId.toStdString());
    if (delta.empty()) { return; }

    media_->clearPlayWindow(pcId);
    if (registry_->restartBackoff().pcId == pcId.toStdString()) {
        registry_->clearRestartBackoff();
    }
    if (media_->activeViewerPcId() == pcId && media_->activeHasPicture()) {
        const bool keepSoundAlone = ctx.audioOn == dish::screen::PlaceKind::Self &&
                                    ctx.audioRoute == dish::screen::AudioRoute::Device;
        if (keepSoundAlone) {
            media_->stopVideoPipelineOnly();
        } else {
            media_->markActiveHasPicture(false);
        }
    }
    triggerAutoBind(pcId, /*pictureOpensHere=*/false);
    sendDeltaWrite(pcId, delta, ScreenWritePurpose::ShowOnCast, targetId);
    syncMediaSideEffects();
    emit changed();
}

void MultiStreamController::stopPicture(const QString& pcId) {
    if (pcId.isEmpty() || shuttingDown_ || registry_ == nullptr || media_ == nullptr ||
        transport_ == nullptr || !transport_->pcIsLiveAndGranted(pcId)) {
        return;
    }
    const auto ctx =
        registry_->writeContextFor(pcId, media_->holdsViewerFor(pcId), media_->activeStreamId());
    const auto delta = dish::screen::writeForUserAct(dish::screen::UserAct::StopPicture, ctx);
    media_->clearPlayWindow(pcId);
    if (registry_->restartBackoff().pcId == pcId.toStdString()) {
        registry_->clearRestartBackoff();
    }
    if (media_->activeViewerPcId() == pcId && media_->activeHasPicture() &&
        !media_->activeHasSound()) {
        clearV8SessionState();
        media_->stopActiveViewer(/*closePlayWin=*/true);
        registry_->transients().clearPlayWindowTransients();
    }
    if (!delta.empty()) { sendDeltaWrite(pcId, delta, ScreenWritePurpose::StopPicture); }
    syncMediaSideEffects();
    emit changed();
}

void MultiStreamController::closePlayWindow() {
    if (media_ == nullptr || registry_ == nullptr || !media_->playWindowOpen() ||
        media_->playWindowPcId().isEmpty()) {
        return;
    }
    const QString pcId = media_->playWindowPcId();
    const auto ctx =
        registry_->writeContextFor(pcId, media_->holdsViewerFor(pcId), media_->activeStreamId());
    const auto delta = dish::screen::writeForUserAct(dish::screen::UserAct::LeavePlaySurface, ctx);
    const bool keepSoundAlone = ctx.audioOn == dish::screen::PlaceKind::Self &&
                                ctx.audioRoute == dish::screen::AudioRoute::Device;
    media_->clearPlayWindow(pcId);
    if (registry_->restartBackoff().pcId == pcId.toStdString()) {
        registry_->clearRestartBackoff();
    }
    if (media_->activeViewerPcId() == pcId) {
        if (keepSoundAlone) {
            media_->stopVideoPipelineOnly();
        } else {
            clearV8SessionState();
            media_->stopActiveViewer(/*closePlayWin=*/true);
            registry_->transients().clearPlayWindowTransients();
        }
    }
    if (!delta.empty() && transport_ != nullptr && transport_->pcIsLiveAndGranted(pcId)) {
        sendDeltaWrite(pcId, delta, ScreenWritePurpose::StopPicture);
    }
    syncMediaSideEffects();
    emit changed();
}

void MultiStreamController::setSoundHere(const QString& pcId, bool on) {
    if (pcId.isEmpty() || shuttingDown_ || registry_ == nullptr || media_ == nullptr ||
        transport_ == nullptr || !transport_->pcIsLiveAndGranted(pcId)) {
        return;
    }
    const auto act = on ? dish::screen::UserAct::SoundHereOn : dish::screen::UserAct::SoundHereOff;
    const auto ctx =
        registry_->writeContextFor(pcId, media_->holdsViewerFor(pcId), media_->activeStreamId());
    const auto delta = dish::screen::writeForUserAct(act, ctx);
    if (delta.empty()) { return; }
    if (on) {
        stopOtherPcMediaBeforeTaking(pcId);
        media_->clearSmtcPausedIf(pcId);
        media_->setMutedLocally(false);
        media_->clearUserLocalSoundMuted();
    } else {
        media_->clearSmtcPausedIf(pcId);
    }
    sendDeltaWrite(pcId, delta, ScreenWritePurpose::SoundToggle);
    syncMediaSideEffects();
    emit changed();
}

void MultiStreamController::setSoundWithScreen(const QString& pcId) {
    if (pcId.isEmpty() || shuttingDown_ || registry_ == nullptr || media_ == nullptr ||
        transport_ == nullptr || !transport_->pcIsLiveAndGranted(pcId)) {
        return;
    }
    const auto ctx =
        registry_->writeContextFor(pcId, media_->holdsViewerFor(pcId), media_->activeStreamId());
    const auto delta = dish::screen::writeForUserAct(dish::screen::UserAct::SoundWithScreen, ctx);
    if (delta.empty()) { return; }
    media_->clearSmtcPausedIf(pcId);
    media_->setMutedLocally(false);
    media_->clearUserLocalSoundMuted();
    if (media_->activeHasSound()) { media_->setViewerSoundEnabled(pcId, true); }
    sendDeltaWrite(pcId, delta, ScreenWritePurpose::SoundToggle);
    syncMediaSideEffects();
    emit changed();
}

void MultiStreamController::setSoundOff(const QString& pcId) {
    if (pcId.isEmpty() || shuttingDown_ || registry_ == nullptr || media_ == nullptr ||
        transport_ == nullptr || !transport_->pcIsLiveAndGranted(pcId)) {
        return;
    }
    const auto ctx =
        registry_->writeContextFor(pcId, media_->holdsViewerFor(pcId), media_->activeStreamId());
    const auto delta = dish::screen::writeForUserAct(dish::screen::UserAct::SoundOff, ctx);
    if (delta.empty()) { return; }
    media_->clearSmtcPausedIf(pcId);
    if (media_->playWindowOpen() && media_->playWindowPcId() == pcId) {
        media_->setMutedLocally(true);
        media_->clearUserLocalSoundMuted();
        registry_->transients().armSoundOff(registry_->nowMs());
        registry_->scheduleNextTransient();
    }
    sendDeltaWrite(pcId, delta, ScreenWritePurpose::SoundToggle);
    syncMediaSideEffects();
    emit changed();
}

void MultiStreamController::setLocalSoundMuted(const QString& pcId, bool muted) {
    if (media_ != nullptr) { media_->setUserLocalSoundMuted(pcId, muted); }
}

void MultiStreamController::stopBackgroundSound() {
    if (media_ == nullptr) { return; }
    const QString pcId =
        !media_->soundAlonePcId().isEmpty() ? media_->soundAlonePcId() : media_->smtcPausedPcId();
    if (pcId.isEmpty()) { return; }
    media_->clearSmtcPausedIf();
    setSoundOff(pcId);
}

void MultiStreamController::closeApp(const QString& pcId, const QString& appId, bool force) {
    if (registry_ != nullptr) { registry_->closeApp(pcId, appId, force); }
}

void MultiStreamController::dismissStillRunningBanner(const QString& pcId) {
    if (registry_ != nullptr) { registry_->dismissStillRunningBanner(pcId); }
}

void MultiStreamController::cancelPendingPlay(const QString& pcId) {
    if (registry_ != nullptr) { registry_->cancelPendingPlay(pcId); }
}

void MultiStreamController::setTargetPickerOpen(const QString& pcId, bool open) {
    if (castPoller_ != nullptr) { castPoller_->setTargetPickerOpen(pcId, open); }
}

void MultiStreamController::setTvOverlayMode(const QString& pcId, const QString& mode) {
    if (castPoller_ == nullptr || registry_ == nullptr) { return; }
    const QString normalized = (mode == QLatin1String("off") || mode == QLatin1String("pinned"))
                                   ? mode
                                   : QStringLiteral("intro");
    QString activeTarget;
    if (auto* entry = registry_->findMutableEntry(pcId);
        entry != nullptr && entry->liveState.has_value()) {
        entry->liveState->overlayMode = normalized;
        if (entry->liveState->video.on == QLatin1String("cast")) {
            activeTarget = entry->liveState->video.target;
        }
    }
    castPoller_->setTvOverlayMode(pcId, normalized, activeTarget);
}

void MultiStreamController::triggerAutoBind(const QString& pcId, bool pictureOpensHere) {
    if (!autoBindCb_) { return; }
    const AutoBindResult bound = autoBindCb_(pcId);
    if (!bound.slotIds.isEmpty()) {
        const QString label = transport_ != nullptr ? transport_->pcLabelFor(pcId) : pcId;
        emit autoBindCompleted(pcId, label, bound.slotIds, bound.slotNames, bound.slotBuiltInKinds,
                               pictureOpensHere);
    }
}

void MultiStreamController::syncMediaSideEffects() {
    if (media_ == nullptr) { return; }
    media_->updateSmtcState();
    media_->updateDisplayAwake();
    media_->updateSoundAloneState();
}

} // namespace dish::composer
