// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Protocol 8 Multi-Stream & live Quick-Settings actions + media-event handlers
// for MultiStreamController.

#include "composer/MultiStreamController.h"

#include "composer/MediaPipelineSupervisor.h"
#include "composer/MultiStreamProjection.h"
#include "source/screen/IScreenControlTransport.h"

#include <QPointer>

#include <memory>

namespace dish::composer {

void MultiStreamController::applyLiveQuickSettings(
    const QString& pcId, const dish::screen::ResolvedStreamSettings& resolved,
    dish::screen::LiveApplyPath path) {
    if (pcId.isEmpty() || shuttingDown_ || transport_ == nullptr || registry_ == nullptr ||
        media_ == nullptr || !media_->holdsViewerFor(pcId) ||
        !transport_->pcIsLiveAndGranted(pcId) || path == dish::screen::LiveApplyPath::None) {
        return;
    }

    const std::int64_t curMs = registry_->nowMs();
    if (path == dish::screen::LiveApplyPath::FastPath2) {
        registry_->transients().armApplyingSettings(curMs);
        registry_->scheduleNextTransient();
        emit changed();
    } else if (path == dish::screen::LiveApplyPath::FastPath3) {
        registry_->transients().armSwitchingSettings(curMs);
        registry_->scheduleNextTransient();
        emit changed();
    }

    const bool soundAlone = !media_->activeHasPicture();
    ScreenPcEntry& entry = registry_->ensureEntry(pcId);
    const QString v8StreamId =
        (activeV8PcId_ == pcId && !activeV8StreamId_.isEmpty())
            ? activeV8StreamId_
            : (entry.liveState.has_value() ? entry.liveState->myStreamId : QString());
    if (registry_->speaksMultiStreamV8(pcId) && !v8StreamId.isEmpty()) {
        models::ScreenStreamPatchDto patch;
        patch.quickSettings = multistream_proj::buildQuickSettingsPostDto(
            resolved, /*includeAllExplicit=*/true, soundAlone);
        if (!soundAlone) { patch.sessionMode = QString::fromStdString(resolved.sessionMode); }
        if (path == dish::screen::LiveApplyPath::FastPath3) {
            patch.viewer = media_->buildViewerDto(pcId);
        }
        ++entry.writesInFlight;
        auto resolvedPtr = std::make_shared<dish::screen::ResolvedStreamSettings>(resolved);
        QPointer<MultiStreamController> self(this);
        const bool sent = transport_->patchScreenStream(
            pcId, v8StreamId, ScreenSessionRegistry::acceptLanguageHeader(), patch, this,
            [self, pcId, resolvedPtr, path,
             soundAlone](const models::ScreenStreamResponseDto& resp) {
                if (self == nullptr || self->shuttingDown_ || self->registry_ == nullptr ||
                    self->media_ == nullptr) {
                    return;
                }
                if (auto* e = self->registry_->findMutableEntry(pcId);
                    e != nullptr && e->writesInFlight > 0) {
                    --e->writesInFlight;
                }
                if (resp.httpStatus == 404 || resp.httpStatus == 405 || resp.httpStatus == 501) {
                    self->sendLegacyQuickSettingsPost(pcId, *resolvedPtr, path, soundAlone);
                    return;
                }
                self->registry_->transients().applyingSettingsUntilMs = 0;
                if (resp.httpStatus >= 200 && resp.httpStatus < 300) {
                    if (resp.fastPath != 3) {
                        self->registry_->transients().switchingSettingsUntilMs = 0;
                    }
                    if (resp.stream.has_value()) {
                        (void)self->media_->openOrUpdateFromOffer(
                            pcId, *resp.stream, self->media_->activeHasPicture(),
                            self->media_->activeHasSound(),
                            resp.screen.has_value() ? &(*resp.screen) : nullptr);
                    }
                    if (resp.screen.has_value()) {
                        self->registry_->applyScreenStateReply(
                            pcId, *resp.screen, ScreenWritePurpose::ApplyQuickSettings, QString(),
                            self->media_->playWindowPcId(), self->media_->activeStreamId());
                    } else {
                        self->registry_->requestScreenState(pcId);
                        emit self->changed();
                    }
                    return;
                }
                self->registry_->transients().switchingSettingsUntilMs = 0;
                if (dish::reducer::shouldRevokeScreenGrantForRestError(
                        resp.httpStatus, resp.code.value_or(QString()).toStdString())) {
                    self->registry_->clearPcLiveState(pcId, /*clearPending=*/true);
                }
                emit self->changed();
            });
        if (!sent) {
            if (entry.writesInFlight > 0) { --entry.writesInFlight; }
            registry_->transients().clearSettingsTransients();
            emit changed();
        }
        return;
    }

    sendLegacyQuickSettingsPost(pcId, resolved, path, soundAlone);
}

void MultiStreamController::sendLegacyQuickSettingsPost(
    const QString& pcId, const dish::screen::ResolvedStreamSettings& resolved,
    dish::screen::LiveApplyPath path, bool soundAlone) {
    if (transport_ == nullptr || registry_ == nullptr || media_ == nullptr || shuttingDown_) {
        return;
    }
    models::ScreenPostDto write;
    write.keep = media_->activeStreamId();
    write.quickSettings = multistream_proj::buildQuickSettingsPostDto(
        resolved, /*includeAllExplicit=*/true, soundAlone);
    if (!soundAlone) { write.sessionMode = QString::fromStdString(resolved.sessionMode); }
    if (path == dish::screen::LiveApplyPath::FastPath3) {
        write.viewer = media_->buildViewerDto(pcId);
    }

    ScreenPcEntry& entry = registry_->ensureEntry(pcId);
    ++entry.writesInFlight;
    QPointer<MultiStreamController> self(this);
    const bool sent = transport_->postScreenAction(
        pcId, ScreenSessionRegistry::acceptLanguageHeader(), write, this,
        [self, pcId](const models::ScreenStateDto& state) {
            if (self == nullptr || self->shuttingDown_ || self->registry_ == nullptr ||
                self->media_ == nullptr) {
                return;
            }
            if (auto* e = self->registry_->findMutableEntry(pcId);
                e != nullptr && e->writesInFlight > 0) {
                --e->writesInFlight;
            }
            self->registry_->applyScreenStateReply(
                pcId, state, ScreenWritePurpose::ApplyQuickSettings, QString(),
                self->media_->playWindowPcId(), self->media_->activeStreamId());
        });
    if (!sent) {
        if (entry.writesInFlight > 0) { --entry.writesInFlight; }
        registry_->transients().clearSettingsTransients();
        emit changed();
    }
}

void MultiStreamController::setReconfigureNotice(const QString& pcId, const QString& notice) {
    if (registry_ != nullptr && media_ != nullptr) {
        registry_->setReconfigureNotice(pcId, media_->playWindowPcId(), notice);
    }
}

void MultiStreamController::refreshDisplays(const QString& pcId) {
    if (registry_ != nullptr) { registry_->refreshDisplays(pcId); }
}

void MultiStreamController::refreshRoster(const QString& pcId) {
    if (registry_ != nullptr) { registry_->refreshRosterV8(pcId); }
}

void MultiStreamController::createStreamV8(const QString& pcId, const QString& mode,
                                           const QString& displayId, const QString& targetStreamId,
                                           const QString& appId) {
    if (pcId.isEmpty() || shuttingDown_ || transport_ == nullptr || registry_ == nullptr ||
        media_ == nullptr) {
        return;
    }
    if (!registry_->speaksMultiStreamV8(pcId)) {
        if (!appId.isEmpty()) {
            playApp(pcId, appId);
        } else {
            showHere(pcId);
        }
        return;
    }
    if (!transport_->pcIsLiveAndGranted(pcId)) {
        if (!appId.isEmpty()) { playApp(pcId, appId); }
        return;
    }

    stopOtherPcMediaBeforeTaking(pcId);
    if (!media_->ensureViewer()) { return; }

    models::ScreenStreamCreateDto create;
    const QString effectiveMode = mode.isEmpty() ? QStringLiteral("join") : mode;
    create.mode = effectiveMode;
    if (!displayId.isEmpty()) { create.displayId = displayId; }
    if (!targetStreamId.isEmpty()) { create.targetStreamId = targetStreamId; }
    const bool isAttach =
        effectiveMode == QLatin1String("join") || effectiveMode == QLatin1String("attach");
    if (!appId.isEmpty() && !isAttach) { create.app = appId; }
    create.audioRoute = models::legacyAudioRouteToV8(QStringLiteral("picture"));
    create.viewer = media_->buildViewerDto(pcId);
    const auto display = media_->probeTargetDisplay();
    const bool isVirtual = effectiveMode == QLatin1String("virtual") ||
                           effectiveMode == QLatin1String("create_virtual");
    if (isVirtual) {
        create.virtualWidth = display.width;
        create.virtualHeight = display.height;
        create.virtualRefreshHz = display.refreshHz;
        create.virtualHdr10 = display.hdrActive;
    }
    if (settingsResolver_) {
        const auto resolved = settingsResolver_(pcId, appId, display);
        create.quickSettings =
            multistream_proj::buildQuickSettingsPostDto(resolved, /*includeAllExplicit=*/false);
        if (resolved.sessionMode == "game" || resolved.sessionMode == "desktop") {
            create.sessionMode = QString::fromStdString(resolved.sessionMode);
        }
        if (isVirtual && resolved.resolution != "auto" && resolved.effectiveWidth > 0 &&
            resolved.effectiveHeight > 0) {
            create.virtualWidth = resolved.effectiveWidth;
            create.virtualHeight = resolved.effectiveHeight;
        }
        if (isVirtual && resolved.refreshRateHz > 0) {
            create.virtualRefreshHz = resolved.refreshRateHz;
        }
    }

    media_->openPlayWindowFor(pcId);
    emit raisePlayWindowRequested();
    emit changed();

    ScreenPcEntry& entry = registry_->ensureEntry(pcId);
    ++entry.writesInFlight;
    QPointer<MultiStreamController> self(this);
    const bool sent = transport_->createScreenStream(
        pcId, ScreenSessionRegistry::acceptLanguageHeader(), create, this,
        [self, pcId, appId](const models::ScreenStreamResponseDto& resp) {
            if (self == nullptr || self->shuttingDown_ || self->registry_ == nullptr ||
                self->media_ == nullptr) {
                return;
            }
            if (auto* e = self->registry_->findMutableEntry(pcId);
                e != nullptr && e->writesInFlight > 0) {
                --e->writesInFlight;
            }
            if (resp.httpStatus == 404 || resp.httpStatus == 405 || resp.httpStatus == 501) {
                if (!appId.isEmpty()) {
                    self->playApp(pcId, appId);
                } else {
                    self->showHere(pcId);
                }
                return;
            }
            if (!resp.reachable || resp.httpStatus < 200 || resp.httpStatus >= 300) {
                const QString errCode = resp.code.value_or(QString());
                const QString errMsg = resp.error.value_or(QString());
                if (dish::reducer::shouldRevokeScreenGrantForRestError(resp.httpStatus,
                                                                       errCode.toStdString())) {
                    self->registry_->clearPcLiveState(pcId, /*clearPending=*/true);
                } else if (!self->media_->activeHasPicture()) {
                    self->media_->clearPlayWindow(pcId);
                }
                emit self->multiStreamError(pcId, errCode, errMsg, resp.fallbackAttachDisplayId);
                emit self->changed();
                return;
            }

            const QString createdStreamId = !resp.streamId.isEmpty()
                                                ? resp.streamId
                                                : (resp.stream.has_value() && resp.stream->id != 0U
                                                       ? QString::number(resp.stream->id)
                                                       : QString());
            const bool hasPic = resp.stream.has_value() && resp.stream->video.has_value();
            const bool hasAud = resp.stream.has_value() && resp.stream->audio.has_value();
            self->activeV8PcId_ = pcId;
            self->activeV8StreamId_ = createdStreamId;
            self->activeV8CreatedAtMs_ = self->registry_->nowMs();
            self->activeV8HasVideo_ = hasPic || !resp.stream.has_value();
            self->activeV8HasAudio_ = hasAud;
            if (hasAud) { self->activeV8AudioRoute_ = QStringLiteral("with_stream"); }

            auto& e = self->registry_->ensureEntry(pcId);
            if (!e.liveState.has_value()) { e.liveState = models::ScreenStateDto{}; }
            e.liveState->multiStream = true;
            if (!createdStreamId.isEmpty()) { e.liveState->myStreamId = createdStreamId; }
            if (resp.streamEntry.has_value() && !resp.streamEntry->role.isEmpty()) {
                e.liveState->myRole = resp.streamEntry->role;
            }
            if (!resp.inputPolicy.isEmpty()) { e.liveState->myInputPolicy = resp.inputPolicy; }

            if (resp.stream.has_value()) {
                (void)self->media_->openOrUpdateFromOffer(pcId, *resp.stream, hasPic, hasAud,
                                                          resp.screen.has_value() ? &(*resp.screen)
                                                                                  : nullptr);
            }
            if (resp.screen.has_value()) {
                self->registry_->applyScreenStateReply(
                    pcId, *resp.screen, ScreenWritePurpose::ShowHere, QString(),
                    self->media_->playWindowPcId(), self->media_->activeStreamId());
            } else {
                self->registry_->requestScreenState(pcId);
                self->registry_->refreshRosterV8(pcId);
            }
            self->triggerAutoBind(pcId, /*pictureOpensHere=*/true);
            self->syncMediaSideEffects();
            emit self->changed();
        });
    if (!sent && entry.writesInFlight > 0) { --entry.writesInFlight; }
}

void MultiStreamController::joinSharedStream(const QString& pcId, const QString& displayId,
                                             const QString& targetStreamId) {
    createStreamV8(pcId, QStringLiteral("attach"), displayId, targetStreamId, QString());
}

void MultiStreamController::startVirtualDisplayStream(const QString& pcId, const QString& appId) {
    createStreamV8(pcId, QStringLiteral("create_virtual"), QString(), QString(), appId);
}

void MultiStreamController::startPhysicalDisplayStream(const QString& pcId,
                                                       const QString& displayId,
                                                       const QString& appId) {
    createStreamV8(pcId, QStringLiteral("attach"), displayId, QString(), appId);
}

void MultiStreamController::takeoverStreamAdmin(const QString& pcId, const QString& appId) {
    createStreamV8(pcId, QStringLiteral("takeover"), QString(), QString(), appId);
}

void MultiStreamController::leaveStreamV8(const QString& pcId, bool stopApp) {
    if (pcId.isEmpty() || shuttingDown_ || registry_ == nullptr || media_ == nullptr) { return; }
    const auto* entry = registry_->findEntry(pcId);
    const QString myStreamId =
        (activeV8PcId_ == pcId && !activeV8StreamId_.isEmpty())
            ? activeV8StreamId_
            : ((entry != nullptr && entry->liveState.has_value()) ? entry->liveState->myStreamId
                                                                  : QString());
    if (!registry_->speaksMultiStreamV8(pcId) || myStreamId.isEmpty() || transport_ == nullptr ||
        !transport_->pcIsLiveAndGranted(pcId)) {
        closePlayWindow();
        return;
    }

    const bool keepSound = media_->activeViewerPcId() == pcId && media_->activeHasSound() &&
                           ((activeV8AudioRoute_ == QLatin1String("device_only")) ||
                            (entry != nullptr && entry->liveState.has_value() &&
                             models::legacyAudioRouteToV8(entry->liveState->audio.route) ==
                                 QLatin1String("device_only")));
    media_->clearPlayWindow(pcId);
    if (media_->activeViewerPcId() == pcId) {
        if (keepSound) {
            media_->stopVideoPipelineOnly();
            activeV8HasVideo_ = false;
        } else {
            clearV8SessionState();
            media_->stopActiveViewer(/*closePlayWin=*/true);
            registry_->transients().clearPlayWindowTransients();
        }
    }
    syncMediaSideEffects();
    emit changed();

    QPointer<MultiStreamController> self(this);
    transport_->deleteScreenStream(
        pcId, myStreamId, ScreenSessionRegistry::acceptLanguageHeader(), stopApp, this,
        [self, pcId](const models::ScreenStateDto& state) {
            if (self == nullptr || self->shuttingDown_ || self->registry_ == nullptr) { return; }
            if (state.reachable && state.httpStatus >= 200 && state.httpStatus < 300 &&
                state.epoch == 0U && state.apps.isEmpty() && state.video.on.isEmpty()) {
                self->registry_->requestScreenState(pcId);
                return;
            }
            const QString activePlay = (self->media_ != nullptr && self->media_->playWindowOpen())
                                           ? self->media_->playWindowPcId()
                                           : QString();
            const std::uint32_t sid = self->media_ != nullptr ? self->media_->activeStreamId() : 0U;
            self->registry_->applyScreenStateReply(pcId, state, ScreenWritePurpose::StopPicture,
                                                   QString(), activePlay, sid);
        });
}

void MultiStreamController::leaveOwnStream(const QString& pcId) {
    leaveStreamV8(pcId, /*stopApp=*/false);
}

void MultiStreamController::setAudioRoute(const QString& pcId, const QString& v8Route,
                                          const QString& audioSource) {
    if (pcId.isEmpty() || shuttingDown_ || transport_ == nullptr || registry_ == nullptr ||
        media_ == nullptr || !transport_->pcIsLiveAndGranted(pcId)) {
        return;
    }
    const auto* entry = registry_->findEntry(pcId);
    const QString v8StreamId =
        (activeV8PcId_ == pcId && !activeV8StreamId_.isEmpty())
            ? activeV8StreamId_
            : ((entry != nullptr && entry->liveState.has_value()) ? entry->liveState->myStreamId
                                                                  : QString());
    if (!registry_->speaksMultiStreamV8(pcId) || v8StreamId.isEmpty()) {
        if (v8Route == QLatin1String("off") || v8Route == QLatin1String("pc_only")) {
            setSoundOff(pcId);
        } else if (v8Route == QLatin1String("device_only")) {
            setSoundHere(pcId, true);
        } else {
            setSoundWithScreen(pcId);
        }
        return;
    }

    models::ScreenStreamPatchDto patch;
    if (!v8Route.isEmpty()) {
        patch.audioRoute = v8Route;
        activeV8AudioRoute_ = v8Route;
    }
    if (!audioSource.isEmpty()) {
        patch.audioSource = audioSource;
        activeV8AudioSource_ = audioSource;
    }
    if (v8Route != QLatin1String("off") && v8Route != QLatin1String("pc_only")) {
        media_->setMutedLocally(false);
        media_->clearUserLocalSoundMuted();
        media_->setViewerSoundEnabled(pcId, true);
    }

    QPointer<MultiStreamController> self(this);
    transport_->patchScreenStream(
        pcId, v8StreamId, ScreenSessionRegistry::acceptLanguageHeader(), patch, this,
        [self, pcId](const models::ScreenStreamResponseDto& resp) {
            if (self == nullptr || self->shuttingDown_ || self->registry_ == nullptr ||
                self->media_ == nullptr) {
                return;
            }
            if (resp.httpStatus >= 200 && resp.httpStatus < 300) {
                if (resp.stream.has_value()) {
                    (void)self->media_->openOrUpdateFromOffer(
                        pcId, *resp.stream, self->media_->activeHasPicture(),
                        resp.stream->audio.has_value(),
                        resp.screen.has_value() ? &(*resp.screen) : nullptr);
                }
                if (resp.screen.has_value()) {
                    self->registry_->applyScreenStateReply(
                        pcId, *resp.screen, ScreenWritePurpose::SoundToggle, QString(),
                        self->media_->playWindowPcId(), self->media_->activeStreamId());
                } else {
                    self->registry_->requestScreenState(pcId);
                }
            }
        });
    syncMediaSideEffects();
    emit changed();
}

void MultiStreamController::setViewerInputPolicy(const QString& pcId, const QString& streamId,
                                                 const QString& inputPolicy) {
    if (pcId.isEmpty() || streamId.isEmpty() || inputPolicy.isEmpty() || shuttingDown_ ||
        transport_ == nullptr || registry_ == nullptr || !transport_->pcIsLiveAndGranted(pcId)) {
        return;
    }
    QPointer<MultiStreamController> self(this);
    transport_->setScreenStreamInputPolicy(
        pcId, streamId, inputPolicy, ScreenSessionRegistry::acceptLanguageHeader(), this,
        [self, pcId](const models::ScreenStateDto& state) {
            if (self == nullptr || self->shuttingDown_ || self->registry_ == nullptr) { return; }
            if (state.reachable && state.httpStatus >= 200 && state.httpStatus < 300 &&
                state.epoch == 0U && state.apps.isEmpty() && state.video.on.isEmpty()) {
                self->registry_->requestScreenState(pcId);
                return;
            }
            const QString activePlay = (self->media_ != nullptr && self->media_->playWindowOpen())
                                           ? self->media_->playWindowPcId()
                                           : QString();
            const std::uint32_t sid = self->media_ != nullptr ? self->media_->activeStreamId() : 0U;
            self->registry_->applyScreenStateReply(pcId, state, ScreenWritePurpose::Generic,
                                                   QString(), activePlay, sid);
        });
}

void MultiStreamController::setRosterPanicMute(const QString& pcId, bool paused) {
    if (pcId.isEmpty() || shuttingDown_ || transport_ == nullptr || registry_ == nullptr ||
        !transport_->pcIsLiveAndGranted(pcId)) {
        return;
    }
    QPointer<MultiStreamController> self(this);
    transport_->setScreenRosterPanicMute(
        pcId, paused, ScreenSessionRegistry::acceptLanguageHeader(), this,
        [self, pcId](const models::ScreenStateDto& state) {
            if (self == nullptr || self->shuttingDown_ || self->registry_ == nullptr) { return; }
            if (state.reachable && state.httpStatus >= 200 && state.httpStatus < 300 &&
                state.epoch == 0U && state.apps.isEmpty() && state.video.on.isEmpty()) {
                self->registry_->requestScreenState(pcId);
                return;
            }
            const QString activePlay = (self->media_ != nullptr && self->media_->playWindowOpen())
                                           ? self->media_->playWindowPcId()
                                           : QString();
            const std::uint32_t sid = self->media_ != nullptr ? self->media_->activeStreamId() : 0U;
            self->registry_->applyScreenStateReply(pcId, state, ScreenWritePurpose::Generic,
                                                   QString(), activePlay, sid);
        });
}

void MultiStreamController::removeViewerFromStream(const QString& pcId, const QString& streamId) {
    if (pcId.isEmpty() || streamId.isEmpty() || shuttingDown_ || transport_ == nullptr ||
        registry_ == nullptr || !transport_->pcIsLiveAndGranted(pcId)) {
        return;
    }
    QPointer<MultiStreamController> self(this);
    transport_->deleteScreenStream(
        pcId, streamId, ScreenSessionRegistry::acceptLanguageHeader(), /*stopApp=*/false, this,
        [self, pcId](const models::ScreenStateDto& state) {
            if (self == nullptr || self->shuttingDown_ || self->registry_ == nullptr) { return; }
            if (state.reachable && state.httpStatus >= 200 && state.httpStatus < 300 &&
                state.epoch == 0U && state.apps.isEmpty() && state.video.on.isEmpty()) {
                self->registry_->requestScreenState(pcId);
                return;
            }
            const QString activePlay = (self->media_ != nullptr && self->media_->playWindowOpen())
                                           ? self->media_->playWindowPcId()
                                           : QString();
            const std::uint32_t sid = self->media_ != nullptr ? self->media_->activeStreamId() : 0U;
            self->registry_->applyScreenStateReply(pcId, state, ScreenWritePurpose::Generic,
                                                   QString(), activePlay, sid);
        });
}

} // namespace dish::composer
