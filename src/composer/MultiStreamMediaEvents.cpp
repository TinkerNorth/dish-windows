// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Viewer reconciliation and media-event handlers (audio stop, SMTC, decoder
// exhaustion, END/restarted) for MultiStreamController.

#include "composer/MultiStreamController.h"

#include "composer/MediaPipelineSupervisor.h"
#include "source/screen/IScreenControlTransport.h"

#include <utility>

namespace dish::composer {

void MultiStreamController::reconcileViewerForState(const QString& pcId,
                                                    const models::ScreenStateDto& state) {
    if (registry_ == nullptr || media_ == nullptr) { return; }
    auto* entry = registry_->findMutableEntry(pcId);
    if (entry == nullptr) { return; }

    const auto videoOn = dish::screen::parsePlaceKind(state.video.on.toStdString());
    const auto audioOn = dish::screen::parsePlaceKind(state.audio.on.toStdString());
    const bool serverWantsPic = (videoOn == dish::screen::PlaceKind::Self);
    const bool serverWantsSound = (audioOn == dish::screen::PlaceKind::Self);

    if (!serverWantsPic && !serverWantsSound) {
        dish::reducer::MultiStreamPcState msState{};
        if (activeV8PcId_ == pcId && !activeV8StreamId_.isEmpty()) {
            dish::reducer::ActiveV8Stream activeV8{};
            activeV8.streamId = activeV8StreamId_.toStdString();
            activeV8.createdAtMs = activeV8CreatedAtMs_;
            activeV8.hasVideo = activeV8HasVideo_;
            activeV8.hasAudio = activeV8HasAudio_;
            activeV8.mediaStreamId = media_->activeStreamId();
            msState.ownStream = std::move(activeV8);
            msState.phase = activeV8HasVideo_ ? dish::reducer::MultiStreamPhase::LiveHere
                                              : dish::reducer::MultiStreamPhase::SoundAlone;
        }
        bool listedInV8 = false;
        if (!activeV8StreamId_.isEmpty()) {
            for (const auto& s : state.streams) {
                if (s.streamId == activeV8StreamId_) {
                    listedInV8 = true;
                    break;
                }
            }
        }
        if (dish::reducer::reconcileViewerOnLegacyState(
                msState, dish::reducer::LegacyVideoOn::None,
                state.stream.has_value() && state.stream->id != 0U, listedInV8,
                registry_->nowMs()) == dish::reducer::ViewerReconcileAction::Keep) {
            return;
        }

        if (registry_->restartBackoff().pcId == pcId.toStdString()) {
            registry_->clearRestartBackoff();
        }
        if (media_->activeViewerPcId() == pcId) {
            clearV8SessionState();
            media_->stopActiveViewer(/*closePlayWin=*/true);
            registry_->transients().clearPlayWindowTransients();
        }
        if (media_->playWindowPcId() == pcId && entry->writesInFlight == 0) {
            media_->clearPlayWindow(pcId);
        }
        if (media_->smtcPausedPcId() == pcId && audioOn == dish::screen::PlaceKind::Other) {
            media_->clearSmtcPausedIf(pcId);
        }
        return;
    }

    const QString tagHex = media_->viewerTagHex();
    const bool tagMatches = !tagHex.isEmpty() && state.stream.has_value() &&
                            state.stream->id != 0U &&
                            state.stream->viewerTag.compare(tagHex, Qt::CaseInsensitive) == 0;
    if (!tagMatches) {
        if (registry_->restartBackoff().pcId == pcId.toStdString()) {
            registry_->clearRestartBackoff();
        }
        if (media_->playWindowPcId() == pcId && !media_->activeHasPicture() &&
            entry->writesInFlight == 0) {
            media_->clearPlayWindow(pcId);
        }
        if (!entry->orphanCleanupSent && entry->writesInFlight == 0) {
            entry->orphanCleanupSent = true;
            const auto ctx = registry_->writeContextFor(pcId, media_->holdsViewerFor(pcId),
                                                        media_->activeStreamId());
            const auto cleanup =
                dish::screen::writeForUserAct(dish::screen::UserAct::ReconcileOrphanedSelf, ctx);
            if (!cleanup.empty()) {
                sendDeltaWrite(pcId, cleanup, ScreenWritePurpose::ReconcileOrphan);
            }
        }
        return;
    }

    entry->orphanCleanupSent = false;
    const models::ScreenStreamDto& stream = *state.stream;
    if (registry_->restartBackoff().isStaleReply(pcId.toStdString(), stream.id)) { return; }
    if (registry_->restartBackoff().pcId == pcId.toStdString()) {
        registry_->clearRestartBackoff();
    }

    if (!media_->openOrUpdateFromOffer(pcId, stream, serverWantsPic, serverWantsSound, &state)) {
        if (serverWantsPic) {
            registry_->setLocalPictureEnding(pcId, dish::screen::EndReason::ViewerFailed);
            media_->clearPlayWindow(pcId);
            dish::screen::ScreenDeltaWrite stopWrite;
            stopWrite.video = "none";
            sendDeltaWrite(pcId, stopWrite, ScreenWritePurpose::StopPicture);
        } else if (serverWantsSound) {
            dish::screen::ScreenDeltaWrite stopWrite;
            stopWrite.audio = "none";
            sendDeltaWrite(pcId, stopWrite, ScreenWritePurpose::SoundToggle);
            registry_->emitOrDeferSoundNotice(pcId,
                                              dish::screen::SoundEndingNotice::CouldNotPlaySound);
        }
    }
}

void MultiStreamController::simulateRestartedEndForTest(const QString& pcId,
                                                        std::uint32_t endedStreamId) {
    onStreamEnded(pcId, endedStreamId,
                  static_cast<std::uint8_t>(dish::screen::EndReason::Restarted));
}

void MultiStreamController::onAudioSystemStopped(const QString& pcId, std::uint32_t streamId,
                                                 source::screen::MediaStopCause cause) {
    if (shuttingDown_ || media_ == nullptr || registry_ == nullptr ||
        media_->activeViewerPcId() != pcId || media_->activeStreamId() != streamId ||
        !media_->activeHasSound()) {
        return;
    }
    const bool wasSoundAlone = !media_->activeHasPicture();
    media_->markActiveHasSound(false);
    media_->setViewerSoundEnabled(pcId, false);
    if (cause == source::screen::MediaStopCause::OpenFailed) {
        if (wasSoundAlone) {
            media_->clearSmtcPausedIf();
            clearV8SessionState();
            media_->stopActiveViewer(/*closePlayWin=*/false);
            registry_->emitOrDeferSoundNotice(pcId,
                                              dish::screen::SoundEndingNotice::CouldNotPlaySound);
        } else if (media_->playWindowOpen() && media_->playWindowPcId() == pcId) {
            registry_->transients().armSoundFailed(registry_->nowMs());
            registry_->scheduleNextTransient();
        } else {
            registry_->emitOrDeferSoundNotice(pcId,
                                              dish::screen::SoundEndingNotice::CouldNotPlaySound);
        }
    } else if (wasSoundAlone) {
        media_->setSmtcPausedPcId(pcId);
        clearV8SessionState();
        media_->stopActiveViewer(/*closePlayWin=*/false);
    } else if (media_->playWindowOpen() && media_->playWindowPcId() == pcId) {
        registry_->transients().armSoundOff(registry_->nowMs());
        registry_->scheduleNextTransient();
    }

    const auto ctx =
        registry_->writeContextFor(pcId, media_->holdsViewerFor(pcId), media_->activeStreamId());
    const auto delta =
        dish::screen::writeForUserAct(dish::screen::UserAct::SystemStoppedSound, ctx);
    if (!delta.empty() && transport_ != nullptr && transport_->pcIsLiveAndGranted(pcId)) {
        sendDeltaWrite(pcId, delta, ScreenWritePurpose::SoundToggle);
    }
    syncMediaSideEffects();
    emit changed();
}

void MultiStreamController::onSmtcPlayRequested() {
    if (shuttingDown_ || media_ == nullptr || transport_ == nullptr) { return; }
    const QString pcId =
        !media_->smtcPausedPcId().isEmpty() ? media_->smtcPausedPcId() : media_->soundAlonePcId();
    if (pcId.isEmpty() || !transport_->pcIsLiveAndGranted(pcId)) {
        media_->clearSmtcPausedIf();
        media_->updateSmtcState();
        return;
    }
    media_->clearSmtcPausedIf();
    setSoundHere(pcId, true);
}

void MultiStreamController::onSmtcPauseRequested() {
    if (shuttingDown_ || media_ == nullptr || registry_ == nullptr) { return; }
    const QString pcId = media_->soundAlonePcId();
    if (pcId.isEmpty()) { return; }
    media_->setSmtcPausedPcId(pcId);
    const auto ctx =
        registry_->writeContextFor(pcId, media_->holdsViewerFor(pcId), media_->activeStreamId());
    const auto delta =
        dish::screen::writeForUserAct(dish::screen::UserAct::SystemStoppedSound, ctx);
    clearV8SessionState();
    media_->stopActiveViewer(/*closePlayWin=*/false);
    if (!delta.empty() && transport_ != nullptr && transport_->pcIsLiveAndGranted(pcId)) {
        sendDeltaWrite(pcId, delta, ScreenWritePurpose::SoundToggle);
    }
    syncMediaSideEffects();
    emit changed();
}

void MultiStreamController::onDecoderSpent(const QString& pcId) {
    if (shuttingDown_ || media_ == nullptr || registry_ == nullptr) { return; }
    registry_->setLocalPictureEnding(pcId, dish::screen::EndReason::ViewerFailed);
    clearV8SessionState();
    media_->stopActiveViewer(/*closePlayWin=*/true);
    registry_->transients().clearPlayWindowTransients();
    if (transport_ != nullptr && transport_->pcIsLiveAndGranted(pcId)) {
        dish::screen::ScreenDeltaWrite stopWrite;
        stopWrite.video = "none";
        sendDeltaWrite(pcId, stopWrite, ScreenWritePurpose::StopPicture);
    }
    syncMediaSideEffects();
    emit changed();
}

void MultiStreamController::onStreamEnded(const QString& pcId, std::uint32_t endedStreamId,
                                          std::uint8_t reasonWire) {
    if (shuttingDown_ || media_ == nullptr || registry_ == nullptr) { return; }
    const auto reason = dish::screen::endReasonFromWireByte(reasonWire);
    if (reason == dish::screen::EndReason::Restarted) {
        clearV8SessionState();
        media_->stopActiveViewer(/*closePlayWin=*/false);
        registry_->armRestartBackoff(pcId, endedStreamId);
        registry_->requestScreenState(pcId);
    } else if (reason == dish::screen::EndReason::AdminStopped) {
        registry_->clearRestartBackoff();
        registry_->setLocalPictureEnding(pcId, dish::screen::EndReason::AdminStopped);
        clearV8SessionState();
        media_->stopActiveViewer(/*closePlayWin=*/true);
        registry_->transients().clearPlayWindowTransients();
        registry_->requestScreenState(pcId);
    } else {
        registry_->clearRestartBackoff();
        const bool hadPic = media_->activeHasPicture();
        clearV8SessionState();
        media_->stopActiveViewer(/*closePlayWin=*/hadPic);
        if (hadPic) { registry_->transients().clearPlayWindowTransients(); }
        registry_->requestScreenState(pcId);
    }
    syncMediaSideEffects();
    emit changed();
}

} // namespace dish::composer
