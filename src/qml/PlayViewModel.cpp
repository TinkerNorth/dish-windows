// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/PlayViewModel.h"

#include "Network/MoonlightSession.h"
#include "Network/SatelliteClient.h"
#include "Network/WifiConnection.h"
#include "composer/AppLibraryCoordinator.h"
#include "composer/AudioVideoSettingsController.h"
#include "composer/MediaPipelineSupervisor.h"
#include "composer/MultiStreamController.h"
#include "composer/ScreenSessionRegistry.h"
#include "core/model/Protocol7Wire.h"
#include "core/screen/ScreenDecisions.h"
#include "qml/MultiStreamMaps.h"
#include "qml/PlayViewMaps.h"
#include "qml/UserNoticeCopy.h"
#include "source/store/UiPreferenceStore.h"

#include <QClipboard>
#include <QGuiApplication>

#include <utility>

namespace dish::qml {

PlayViewModel::PlayViewModel(PlayViewModelPorts ports, QObject* parent)
    : QObject(parent), ports_(std::move(ports)), overlay_(this),
      telemetry_(PlayTelemetryPorts{
                     ports_.mediaSupervisor,
                     [this] { return playWindowState(); },
                     [this] { return activeFramePacingMode(); },
                 },
                 this) {
    remoteInput_.setTransport(makePlayRemoteInputTransport([this] { return moonlightPlayOpen_; },
                                                           ports_.moonlight, ports_.multiStream,
                                                           ports_.satelliteClient));

    QObject::connect(&overlay_, &PlayUiController::chromeInteractiveChanged, this,
                     &PlayViewModel::setPlayChromeInteractive);

    if (ports_.mediaSupervisor != nullptr) {
        ports_.mediaSupervisor->setSmtcTitle(tr("PC sound"));
        QObject::connect(ports_.mediaSupervisor,
                         &composer::MediaPipelineSupervisor::firstMoonlightFrameReady, this,
                         &PlayViewModel::screenStateChanged);
    }

    if (ports_.multiStream != nullptr) {
        ports_.multiStream->setSettingsResolver(
            [this](const QString& pcId, const QString& appId,
                   const dish::screen::DisplayProbeInfo& display) {
                const auto resolved = resolveStreamSettingsFor(pcId, appId, display, false);
                if (ports_.avSettings != nullptr) {
                    ports_.avSettings->beginSessionWithResolved(resolved);
                }
                if (resolved.sessionMode == "desktop" || resolved.sessionMode == "game") {
                    setSessionInputMode(QString::fromStdString(resolved.sessionMode));
                }
                return resolved;
            });
        QObject::connect(
            ports_.multiStream, &composer::MultiStreamController::changed, this, [this] {
                if (ports_.library != nullptr && !ports_.library->activePcId().isEmpty() &&
                    ports_.syncLibraryLiveStates) {
                    ports_.syncLibraryLiveStates(ports_.library->activePcId(), true);
                }
                emit screenStateChanged();
            });
        QObject::connect(ports_.multiStream,
                         &composer::MultiStreamController::raisePlayWindowRequested, this,
                         &PlayViewModel::raisePlayWindowRequested);
        QObject::connect(ports_.multiStream, &composer::MultiStreamController::multiStreamError,
                         this, &PlayViewModel::multiStreamError);
        QObject::connect(
            ports_.multiStream, &composer::MultiStreamController::autoBindCompleted, this,
            [this](const QString&, const QString& pcLabel, const QStringList& slotIds,
                   const QStringList& slotNames, const QList<models::BuiltInPadKind>& kinds,
                   bool pictureOpensHere) {
                if (!dish::screen::shouldShowAutoBindToast(
                        pictureOpensHere, static_cast<std::size_t>(slotIds.size()))) {
                    return;
                }
                const QString firstName = slotDisplayName(
                    slotNames.first(), kinds.value(0, models::BuiltInPadKind::None));
                const QString msg =
                    slotIds.size() == 1
                        ? tr("%1 bound to %2").arg(firstName, pcLabel)
                        : tr("%n controllers bound to %1", "", static_cast<int>(slotIds.size()))
                              .arg(pcLabel);
                if (ports_.postActionToast) {
                    ports_.postActionToast(msg, QStringLiteral("success"), tr("Undo"), [this] {
                        if (ports_.undoAutoBoundControllers) { ports_.undoAutoBoundControllers(); }
                    });
                }
            });
    }

    if (ports_.screenRegistry != nullptr) {
        QObject::connect(ports_.screenRegistry, &composer::ScreenSessionRegistry::soundEndingNotice,
                         this, [this](const QString&, const QString&, int noticeKind) {
                             QString msg;
                             QString sev = QStringLiteral("warning");
                             switch (static_cast<dish::screen::SoundEndingNotice>(noticeKind)) {
                             case dish::screen::SoundEndingNotice::AnotherDeviceTookSound:
                                 msg = tr("Another device took the sound");
                                 break;
                             case dish::screen::SoundEndingNotice::CouldNotPlaySound:
                                 msg = tr("Couldn't play the sound");
                                 sev = QStringLiteral("error");
                                 break;
                             case dish::screen::SoundEndingNotice::SoundConnectionLost:
                                 msg = tr("Sound connection lost");
                                 break;
                             case dish::screen::SoundEndingNotice::SoundStopped:
                                 msg = tr("Sound stopped");
                                 break;
                             case dish::screen::SoundEndingNotice::None:
                                 return;
                             }
                             if (ports_.postActionToast) {
                                 ports_.postActionToast(msg, sev, QString(), {});
                             }
                         });
    }

    if (ports_.moonlight != nullptr) {
        QObject::connect(
            ports_.moonlight, &net::MoonlightManager::sessionPhaseChanged, this,
            [this](const QString& id) {
                if (!moonlightPlayOpen_ || id != moonlightPlayHostId_) { return; }
                const auto phase = ports_.moonlight->sessionPhase(id);
                if (phase.has_value() && *phase == moonlight::SessionPhase::Streaming) {
                    moonlightSwitchingSettings_ = false;
                } else if (isMoonlightPlayPhaseEnded(phase)) {
                    endMoonlightPlaySession(/*disconnectHost=*/false, /*clearLiveAv=*/true);
                }
                emit screenStateChanged();
            });
        QObject::connect(ports_.moonlight, &net::MoonlightManager::mediaSinkChanged, this, [this] {
            if (moonlightPlayOpen_) { emit screenStateChanged(); }
        });
    }
}

PlayViewModel::~PlayViewModel() {
    if (ports_.multiStream != nullptr) { ports_.multiStream->setSettingsResolver({}); }
}

bool PlayViewModel::isMoonlight(const QString& pcId) const {
    return ports_.isMoonlightHost && ports_.isMoonlightHost(pcId);
}

void PlayViewModel::endMoonlightPlaySession(bool disconnectHost, bool clearLiveAv) {
    const QString hostId = moonlightPlayHostId_;
    moonlightPlayOpen_ = false;
    moonlightSwitchingSettings_ = false;
    moonlightPlayHostId_.clear();
    moonlightPlayAppId_.clear();
    moonlightPlayAppName_.clear();
    if (clearLiveAv && ports_.avSettings != nullptr) { ports_.avSettings->clearLiveSession(); }
    if (disconnectHost && !hostId.isEmpty() && ports_.moonlight != nullptr) {
        ports_.moonlight->disconnectHost(hostId);
    }
    if (ports_.mediaSupervisor != nullptr) { ports_.mediaSupervisor->setMoonlightActive(false); }
    overlay_.clearAll();
    if (ports_.syncInputOwnership) { ports_.syncInputOwnership(); }
}

dish::screen::ResolvedStreamSettings
PlayViewModel::resolveStreamSettingsFor(const QString& pcId, const QString& appId,
                                        const dish::screen::DisplayProbeInfo& display,
                                        bool includeLiveOverrides) const {
    if (ports_.avSettings == nullptr) { return {}; }
    const auto caps = ports_.hostCapabilitiesFor ? ports_.hostCapabilitiesFor(pcId)
                                                 : dish::screen::HostStreamCapabilities{};
    return ports_.avSettings->resolveFor(pcId, appId, display, caps, includeLiveOverrides);
}

bool PlayViewModel::playWindowOpen() const {
    if (moonlightPlayOpen_) { return true; }
    return ports_.mediaSupervisor != nullptr && ports_.mediaSupervisor->playWindowOpen();
}

bool PlayViewModel::hasActiveScreenOrSound() const {
    return moonlightPlayOpen_ ||
           (ports_.hasModelActiveScreenOrSound && ports_.hasModelActiveScreenOrSound());
}

QString PlayViewModel::sessionInputMode() const {
    const std::string_view token = dish::screen::sessionInputModeName(sessionInputMode_);
    return QString::fromLatin1(token.data(), static_cast<qsizetype>(token.size()));
}

void PlayViewModel::setSessionInputMode(const QString& mode) {
    const auto next = dish::screen::parseSessionInputMode(mode.toStdString());
    if (sessionInputMode_ == next) { return; }
    sessionInputMode_ = next;
    if (next == dish::screen::SessionInputMode::Desktop && pointerLocked_) {
        pointerLocked_ = false;
        emit pointerLockedChanged();
    }
    if (ports_.multiStream != nullptr && ports_.satelliteClient) {
        const auto snap = ports_.multiStream->playWindowView();
        if (snap.open && !snap.pcId.isEmpty()) {
            if (auto client = ports_.satelliteClient(snap.pcId); client != nullptr) {
                proto7::SessionModeMessage msg{};
                msg.mode = next == dish::screen::SessionInputMode::Game
                               ? proto7::SessionModeWire::Game
                               : proto7::SessionModeWire::Desktop;
                msg.reason = proto7::SessionModeReason::UserOverride;
                client->sendSessionMode(msg);
            }
        }
    }
    emit sessionInputModeChanged();
    if (ports_.syncInputOwnership) { ports_.syncInputOwnership(); }
    emit screenStateChanged();
}

void PlayViewModel::toggleSessionInputMode() {
    setSessionInputMode(sessionInputMode_ == dish::screen::SessionInputMode::Game
                            ? QStringLiteral("desktop")
                            : QStringLiteral("game"));
}

void PlayViewModel::setPointerLocked(bool locked) {
    if (pointerLocked_ == locked) { return; }
    pointerLocked_ = locked;
    emit pointerLockedChanged();
    emit screenStateChanged();
}

void PlayViewModel::setPlayChromeInteractive(bool interactive) {
    if (playChromeInteractive_ == interactive) { return; }
    playChromeInteractive_ = interactive;
    if (ports_.syncInputOwnership) { ports_.syncInputOwnership(); }
    emit playChromeInteractiveChanged();
}

QString PlayViewModel::activeAppIdForPc(const QString& pcId) const {
    if (moonlightPlayOpen_ && moonlightPlayHostId_ == pcId) { return moonlightPlayAppId_; }
    if (ports_.multiStream != nullptr) {
        const auto view = ports_.multiStream->playWindowView();
        if (view.pcId == pcId) { return view.appId; }
    }
    return {};
}

QString PlayViewModel::activeFramePacingMode() const {
    QString pcId;
    QString appId;
    if (moonlightPlayOpen_ && !moonlightPlayHostId_.isEmpty()) {
        pcId = moonlightPlayHostId_;
        appId = moonlightPlayAppId_;
    } else if (ports_.multiStream != nullptr) {
        const auto snap = ports_.multiStream->playWindowView();
        if (snap.open && !snap.pcId.isEmpty()) {
            pcId = snap.pcId;
            appId = snap.appId;
        }
    }
    if (pcId.isEmpty() || ports_.avSettings == nullptr) { return QStringLiteral("auto"); }
    const auto resolved =
        resolveStreamSettingsFor(pcId, appId, ports_.avSettings->cachedDisplayProbe(), true);
    return QString::fromStdString(resolved.pacingMode);
}

QVariantMap PlayViewModel::playWindowState() const {
    return buildPlayWindowStateFor(
        {moonlightPlayOpen_, moonlightPlayHostId_, moonlightPlayAppId_, moonlightPlayAppName_,
         moonlightSwitchingSettings_, moonlightSoundMuted_, sessionInputMode(), pointerLocked_,
         activeFramePacingMode(), ports_.moonlight, ports_.mediaSupervisor, ports_.multiStream,
         ports_.avSettings, ports_.uiPrefs, ports_.wifiConnection, ports_.allAppsForPc});
}

QVariantList PlayViewModel::playCards() const {
    return buildAllPlayCards(
        {ports_.satelliteRows ? ports_.satelliteRows() : std::vector<composer::ConnectionRow>{},
         ports_.multiStream, ports_.moonlight, ports_.library, ports_.avSettings,
         moonlightPlayOpen_, moonlightPlayHostId_, moonlightPlayAppId_, tr("This PC"),
         ports_.wifiConnection, [this](const QString& id) { return playDestinationFor(id); },
         ports_.hostBoundSlotCount, ports_.hostSlotCapacityFor, ports_.macAddressForPc,
         ports_.canWakePc, ports_.wakePhaseForPc, ports_.moonlightSessionState});
}

QVariantMap PlayViewModel::pcScreenDetail(const QString& pcId) const {
    if (isMoonlight(pcId) || !ports_.satelliteRows || !ports_.hasPersistedSatellitePairing ||
        !ports_.hasPersistedSatellitePairing(pcId)) {
        return {{QStringLiteral("visible"), false}};
    }
    return buildPcScreenDetailFor(pcId, ports_.satelliteRows(), ports_.multiStream,
                                  ports_.avSettings, ports_.wifiConnection);
}

void PlayViewModel::playScreenApp(const QString& pcId, const QString& appId) {
    if (isMoonlight(pcId) && ports_.moonlight != nullptr) {
        const auto resolved =
            prepareMoonlightLaunchSettings(pcId, appId, ports_.mediaSupervisor, ports_.multiStream,
                                           ports_.avSettings, ports_.hostCapabilitiesFor);
        if (resolved.sessionMode == "desktop" || resolved.sessionMode == "game") {
            setSessionInputMode(QString::fromStdString(resolved.sessionMode));
        }
        const auto opts = ports_.buildMoonlightStreamOptions
                              ? ports_.buildMoonlightStreamOptions(pcId, resolved)
                              : net::MoonlightStreamOptions{};
        moonlightPlayOpen_ = true;
        moonlightSwitchingSettings_ = false;
        moonlightPlayHostId_ = pcId;
        moonlightPlayAppId_ = appId;
        moonlightPlayAppName_ =
            resolveMoonlightLaunchTitle(pcId, appId, ports_.library, ports_.moonlight);
        moonlightSoundMuted_ = false;
        remoteInput_.resetMoonlightButtons();
        ports_.moonlight->connectHostWithOptions(pcId, appId, opts);
        if (ports_.mediaSupervisor != nullptr) { ports_.mediaSupervisor->setMoonlightActive(true); }
        if (ports_.syncInputOwnership) { ports_.syncInputOwnership(); }
        emit screenStateChanged();
        emit raisePlayWindowRequested();
        return;
    }
    if (moonlightPlayOpen_) { closePlayWindow(); }
    if (ports_.multiStream != nullptr) {
        const auto dest = playDestinations_.value(pcId);
        if (dest.kind == QLatin1String("cast") && !dest.targetId.isEmpty()) {
            ports_.multiStream->playAppOnCast(pcId, appId, dest.targetId);
        } else {
            ports_.multiStream->playApp(pcId, appId);
        }
    }
}

void PlayViewModel::showScreenHere(const QString& pcId) {
    if (moonlightPlayOpen_) { closePlayWindow(); }
    if (ports_.multiStream != nullptr) { ports_.multiStream->showHere(pcId); }
}

void PlayViewModel::showScreenOnCast(const QString& pcId, const QString& targetId) {
    if (ports_.multiStream != nullptr) { ports_.multiStream->showOnCast(pcId, targetId); }
}

void PlayViewModel::stopScreenPicture(const QString& pcId) {
    if (isMoonlight(pcId)) {
        if (moonlightPlayHostId_ == pcId) {
            endMoonlightPlaySession(/*disconnectHost=*/false, /*clearLiveAv=*/false);
            emit screenStateChanged();
        }
        if (ports_.moonlight != nullptr) { ports_.moonlight->disconnectHost(pcId); }
        return;
    }
    if (ports_.multiStream != nullptr) { ports_.multiStream->stopPicture(pcId); }
}

void PlayViewModel::closePlayWindow() {
    if (ports_.avSettings != nullptr) { ports_.avSettings->clearLiveSession(); }
    moonlightSwitchingSettings_ = false;
    overlay_.clearAll();
    if (moonlightPlayOpen_) {
        endMoonlightPlaySession(/*disconnectHost=*/true, /*clearLiveAv=*/false);
        emit screenStateChanged();
    }
    if (ports_.multiStream != nullptr) {
        const QString activePcId = ports_.multiStream->playWindowView().pcId;
        ports_.multiStream->closePlayWindow();
        if (!activePcId.isEmpty() && ports_.releaseAutoBoundControllers) {
            ports_.releaseAutoBoundControllers(activePcId);
        }
    }
}

void PlayViewModel::setScreenSoundHere(const QString& pcId, bool on) {
    if (isMoonlight(pcId)) { return setScreenSoundLocalMuted(pcId, !on); }
    if (on && moonlightPlayOpen_) { closePlayWindow(); }
    if (ports_.multiStream != nullptr) { ports_.multiStream->setSoundHere(pcId, on); }
}

void PlayViewModel::setScreenSoundWithScreen(const QString& pcId) {
    if (isMoonlight(pcId)) { return setScreenSoundLocalMuted(pcId, false); }
    if (ports_.multiStream != nullptr) { ports_.multiStream->setSoundWithScreen(pcId); }
}

void PlayViewModel::setScreenSoundOff(const QString& pcId) {
    if (isMoonlight(pcId)) { return setScreenSoundLocalMuted(pcId, true); }
    if (ports_.multiStream != nullptr) { ports_.multiStream->setSoundOff(pcId); }
}

void PlayViewModel::setScreenSoundLocalMuted(const QString& pcId, bool muted) {
    if (isMoonlight(pcId)) {
        moonlightSoundMuted_ = muted;
        if (ports_.moonlight != nullptr) { ports_.moonlight->setActiveMediaSoundEnabled(!muted); }
        emit screenStateChanged();
        return;
    }
    if (ports_.multiStream != nullptr) { ports_.multiStream->setLocalSoundMuted(pcId, muted); }
}

void PlayViewModel::closeScreenApp(const QString& pcId, const QString& appId, bool force) {
    if (isMoonlight(pcId)) {
        closePlayWindow();
        if (ports_.moonlight != nullptr) { ports_.moonlight->cancelHostApp(pcId); }
        return;
    }
    if (ports_.multiStream != nullptr) { ports_.multiStream->closeApp(pcId, appId, force); }
}

void PlayViewModel::dismissStillRunningBanner(const QString& pcId) {
    if (ports_.multiStream != nullptr) { ports_.multiStream->dismissStillRunningBanner(pcId); }
}

void PlayViewModel::cancelPendingScreenPlay(const QString& pcId) {
    if (ports_.multiStream != nullptr) { ports_.multiStream->cancelPendingPlay(pcId); }
}

void PlayViewModel::setScreenTargetPickerOpen(const QString& pcId, bool open) {
    if (ports_.multiStream != nullptr) { ports_.multiStream->setTargetPickerOpen(pcId, open); }
}

void PlayViewModel::setPlayWindowState(bool visible, bool minimized) {
    if (ports_.mediaSupervisor != nullptr) {
        ports_.mediaSupervisor->setPlayWindowState(visible, minimized);
    }
}

QVariantMap PlayViewModel::playDestinationFor(const QString& pcId) const {
    const auto it = playDestinations_.constFind(pcId);
    const bool hasDest = it != playDestinations_.constEnd();
    return buildPlayDestinationMap(
        pcId, isMoonlight(pcId), hasDest ? it->kind : QString(), hasDest ? it->targetId : QString(),
        hasDest ? it->label : QString(), tr("This PC"), ports_.multiStream);
}

void PlayViewModel::setPlayDestination(const QString& pcId, const QString& kind,
                                       const QString& targetId, const QString& label) {
    if (pcId.isEmpty()) { return; }
    if (kind == QLatin1String("cast") && !targetId.isEmpty() && !isMoonlight(pcId)) {
        playDestinations_.insert(pcId, PlayDestinationChoice{QStringLiteral("cast"), targetId,
                                                             label.isEmpty() ? targetId : label});
    } else {
        playDestinations_.remove(pcId);
    }
    emit playDestinationChanged(pcId);
    emit screenStateChanged();
}

QVariantList PlayViewModel::dedupedCastTargetsFor(const QString& pcId) const {
    if (ports_.multiStream == nullptr) { return {}; }
    return castTargetsToVariantList(
        ports_.multiStream->dedupedCastTargetsFor(pcId, isMoonlight(pcId)));
}

void PlayViewModel::setTvOverlayMode(const QString& pcId, const QString& mode) {
    if (ports_.multiStream != nullptr) { ports_.multiStream->setTvOverlayMode(pcId, mode); }
}

void PlayViewModel::moveScreenToDestination(const QString& pcId, const QString& kind,
                                            const QString& targetId) {
    if (pcId.isEmpty() || isMoonlight(pcId)) { return; }
    if (kind == QLatin1String("cast") && !targetId.isEmpty()) {
        setPlayDestination(pcId, QStringLiteral("cast"), targetId);
        showScreenOnCast(pcId, targetId);
    } else {
        setPlayDestination(pcId, QStringLiteral("this_device"));
        showScreenHere(pcId);
    }
}

QVariantMap PlayViewModel::multiStreamInfoFor(const QString& pcId) const {
    if (ports_.multiStream == nullptr) { return {}; }
    return multiStreamInfoToVariantMap(
        ports_.multiStream->multiStreamInfoFor(pcId, isMoonlight(pcId)));
}

QVariantMap PlayViewModel::requestPlayOrJoin(const QString& pcId, const QString& appId) {
    auto* ms = ports_.multiStream;
    const bool localPlayOnPc =
        playWindowOpen() && ((moonlightPlayOpen_ && moonlightPlayHostId_ == pcId) ||
                             (ms != nullptr && ms->playWindowView().pcId == pcId));
    const auto cta = ms != nullptr ? ms->deriveCtaFor(pcId, isMoonlight(pcId), localPlayOnPc)
                                   : dish::reducer::MultiStreamCtaProjection{};
    const QString curApp = activeAppIdForPc(pcId);
    const auto outcome = decidePlayOrJoinOutcome(cta.primary, pcId, appId, curApp);
    if (outcome.effect == PlayCtaSideEffect::PlayApp) {
        playScreenApp(pcId, appId);
    } else if (outcome.effect == PlayCtaSideEffect::ShowHere) {
        showScreenHere(pcId);
    } else if (outcome.effect == PlayCtaSideEffect::RaiseWindow) {
        emit raisePlayWindowRequested();
    } else if (outcome.effect == PlayCtaSideEffect::RefreshDisplays && ms != nullptr) {
        ms->refreshDisplays(pcId);
    }
    if (outcome.alsoRaiseWindow) { emit raisePlayWindowRequested(); }
    return outcome.result;
}

void PlayViewModel::refreshDisplays(const QString& pcId) {
    if (ports_.multiStream != nullptr) { ports_.multiStream->refreshDisplays(pcId); }
}

void PlayViewModel::refreshRoster(const QString& pcId) {
    if (ports_.multiStream != nullptr) { ports_.multiStream->refreshRoster(pcId); }
}

void PlayViewModel::joinSharedStream(const QString& pcId, const QString& targetStreamId,
                                     const QString& /*appId*/) {
    if (moonlightPlayOpen_) { closePlayWindow(); }
    if (ports_.multiStream != nullptr) {
        const QString displayId =
            ports_.multiStream->multiStreamInfoFor(pcId, isMoonlight(pcId)).otherActiveDisplayId;
        ports_.multiStream->joinSharedStream(pcId, displayId, targetStreamId);
    }
}

void PlayViewModel::startVirtualDisplayStream(const QString& pcId, const QString& appId) {
    if (moonlightPlayOpen_) { closePlayWindow(); }
    if (ports_.multiStream != nullptr) {
        ports_.multiStream->startVirtualDisplayStream(pcId, appId);
    }
}

void PlayViewModel::startPhysicalDisplayStream(const QString& pcId, const QString& displayId,
                                               const QString& appId) {
    if (moonlightPlayOpen_) { closePlayWindow(); }
    if (ports_.multiStream != nullptr) {
        ports_.multiStream->startPhysicalDisplayStream(pcId, displayId, appId);
    }
}

void PlayViewModel::takeoverStreamAdmin(const QString& pcId, const QString& appId) {
    if (moonlightPlayOpen_) { closePlayWindow(); }
    if (ports_.multiStream != nullptr) { ports_.multiStream->takeoverStreamAdmin(pcId, appId); }
}

void PlayViewModel::leaveOwnStream(const QString& pcId) {
    if (isMoonlight(pcId)) {
        closePlayWindow();
        return;
    }
    overlay_.clearAll();
    if (ports_.multiStream != nullptr) { ports_.multiStream->leaveOwnStream(pcId); }
    if (!pcId.isEmpty() && ports_.releaseAutoBoundControllers) {
        ports_.releaseAutoBoundControllers(pcId);
    }
}

void PlayViewModel::setScreenAudioRouteV8(const QString& pcId, const QString& v8Route,
                                          const QString& audioSource) {
    if (isMoonlight(pcId)) {
        const bool mute = (v8Route == QLatin1String("off") || v8Route == QLatin1String("pc_only"));
        setScreenSoundLocalMuted(pcId, mute);
        return;
    }
    if (ports_.multiStream != nullptr) {
        ports_.multiStream->setAudioRoute(pcId, v8Route, audioSource);
    }
}

void PlayViewModel::setViewerInputPolicy(const QString& pcId, const QString& streamId,
                                         const QString& inputPolicy) {
    if (ports_.multiStream != nullptr) {
        ports_.multiStream->setViewerInputPolicy(pcId, streamId, inputPolicy);
    }
}

void PlayViewModel::setRosterPanicMute(const QString& pcId, bool paused) {
    if (ports_.multiStream != nullptr) { ports_.multiStream->setRosterPanicMute(pcId, paused); }
}

void PlayViewModel::removeViewerFromStream(const QString& pcId, const QString& streamId) {
    if (ports_.multiStream != nullptr) {
        ports_.multiStream->removeViewerFromStream(pcId, streamId);
    }
}

void PlayViewModel::sendSpecialKey(const QString& token) { remoteInput_.sendSpecialKey(token); }

void PlayViewModel::sendVirtualKeyboardText(const QString& text) {
    remoteInput_.sendVirtualKeyboardText(text);
}

void PlayViewModel::sendDesktopPointerAbs(double normX, double normY, int buttons, int wheelV,
                                          int wheelH, bool hasMove, bool hasButtons,
                                          bool hasScroll) {
    remoteInput_.sendDesktopPointerAbs(normX, normY, buttons, wheelV, wheelH, hasMove, hasButtons,
                                       hasScroll);
}

void PlayViewModel::syncClipboardNow() {
    const QClipboard* cb = QGuiApplication::clipboard();
    if (cb == nullptr) { return; }
    remoteInput_.sendClipboardText(cb->text());
}

QString PlayViewModel::resolvePlayEscapeAction(bool confirmOpen, bool overlayOpen,
                                               bool isFullScreen) const {
    return playEscapeActionToken(
        dish::screen::resolvePlayEscape(confirmOpen, overlayOpen, isFullScreen));
}

} // namespace dish::qml
