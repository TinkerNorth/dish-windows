// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/AppViewModel.h"

#include "qml/HomeCards.h"

#include "app/AppModel.h"
#include "app/FeatureSettings.h"
#include "Input/GamepadInputProcessor.h"
#include "Input/JoystickMapping.h"
#include "Input/SDLGamepadBridge.h"
#include "Network/MoonlightControlChannel.h"
#include "Network/MoonlightManager.h"
#include "Network/MoonlightSession.h"
#include "Network/SatelliteClient.h"
#include "Network/WifiConnection.h"
#include "core/library/FallbackArt.h"
#include "core/library/GameLibraryFilter.h"
#include "core/model/Protocol7Wire.h"
#include "core/moonlight/HostVendor.h"
#include "core/moonlight/MoonlightBindingReattach.h"
#include "core/moonlight/MoonlightControl.h"
#include "core/moonlight/MoonlightRtsp.h"
#include "core/reducer/HandheldMode.h"
#include "core/reducer/HostDeduplication.h"
#include "core/screen/StreamDiagnostics.h"
#include "core/screen/StreamQuickSettings.h"
#include "source/screen/DisplayProbe.h"
#include "source/screen/ScreenVideoDecoder.h"
#include "Network/WifiConnectionManager.h"
#include "composer/CatalogComposer.h"
#include "composer/ConnectionCoordinator.h"
#include "composer/DiagnosticsRecorder.h"
#include "composer/StreamingSlotCount.h"
#include "core/controllerdb/Vocabulary.h"
#include "core/diagnostics/DeviceFacts.h"
#include "core/diagnostics/HostSnapshot.h"
#include "core/diagnostics/MailHandoff.h"
#include "core/diagnostics/PadLanes.h"
#include "core/diagnostics/ReportCapture.h"
#include "core/diagnostics/ReportForm.h"
#include "core/diagnostics/UsbDescriptors.h"
#include "core/diagnostics/UsbHost.h"
#include "core/input/HidTransport.h"
#include "core/model/Protocol.h"
#include "core/reducer/FeedbackRouting.h"
#include "core/reducer/SessionDiagnostics.h"
#include "Models/CoreAdapters.h"
#include "core/catalog/BundledCatalog.h"
#include "core/input/InputReadout.h"
#include "core/input/Deadzones.h"
#include "core/net/DishDeepLink.h"
#include "core/reducer/CapabilitySolver.h"
#include "core/reducer/CardContextMenu.h"
#include "core/reducer/CatalogFeatureGate.h"
#include "core/reducer/ConnectionRows.h"
#include "core/reducer/DirectPadKey.h"
#include "core/reducer/FoundVisibility.h"
#include "core/reducer/HostBuiltInPad.h"
#include "core/reducer/LatencyWindow.h"
#include "core/reducer/PathChoice.h"
#include "core/reducer/PickerVisibility.h"
#include "core/reducer/SlotIdentity.h"
#include "core/reducer/SlotOccupancy.h"
#include "core/reducer/SlotPathFields.h"
#include "core/screen/PlayLayout.h"
#include "core/screen/ScreenDecisions.h"
#include "composer/MediaPipelineSupervisor.h"
#include "composer/MultiStreamController.h"
#include "composer/PowerLifecycleBridge.h"
#include "composer/ScreenSessionRegistry.h"
#include "source/usb/UsbGamepadManager.h"
#include "qml/AppSettingsMaps.h"
#include "qml/CapabilityMaps.h"
#include "qml/ConnectionMaps.h"
#include "qml/ControllerCardMaps.h"
#include "qml/DiagnosticsBundleProjector.h"
#include "qml/DiagnosticsMaps.h"
#include "qml/MultiStreamMaps.h"
#include "qml/PlayViewMaps.h"
#include "qml/RenderTokens.h"
#include "qml/StreamSettingsMaps.h"
#include "repository/DeadzoneRepository.h"
#include "source/store/AudioEnabledStore.h"
#include "source/store/CrashReportingStore.h"
#include "source/store/LightbarEnabledStore.h"
#include "source/store/MotionEnabledStore.h"
#include "source/store/RumbleEnabledStore.h"
#include "source/store/SlotSwitches.h"
#include "source/store/OnboardingPreferenceStore.h"
#include "source/store/ControllerTypeStore.h"
#include "source/store/ThemePreferenceStore.h"
#include "source/store/TouchpadModeStore.h"
#include "source/system/DiagnosticsHandoff.h"
#include "source/audio/SpeakerPlayoutEngine.h"
#include "app/SlotRouter.h"
#include "UI/AdaptiveLayout.h"
#include "UI/SlotLiveStats.h"
#include "UI/Theme.h"
#include "UI/licenses/LicenseManifest.h"

#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QLocale>
#include <QScreen>
#include <QSet>
#include <QStyleHints>
#include <QTimer>
#include <QUrl>
#include <QVariantMap>
#include <QWindow>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifndef DISH_VERSION
#define DISH_VERSION "0.0.0"
#endif

namespace dish::qml {

namespace {

// ── Updater vocabulary → QML tokens ──────────────────────────────────────────

QString updatePhaseToken(reducer::UpdatePhase phase) {
    switch (phase) {
    case reducer::UpdatePhase::Disabled:
        return QStringLiteral("disabled");
    case reducer::UpdatePhase::Idle:
        return QStringLiteral("idle");
    case reducer::UpdatePhase::Checking:
        return QStringLiteral("checking");
    case reducer::UpdatePhase::UpToDate:
        return QStringLiteral("upToDate");
    case reducer::UpdatePhase::Available:
        return QStringLiteral("available");
    case reducer::UpdatePhase::Downloading:
        return QStringLiteral("downloading");
    case reducer::UpdatePhase::Verifying:
        return QStringLiteral("verifying");
    case reducer::UpdatePhase::Ready:
        return QStringLiteral("ready");
    case reducer::UpdatePhase::Failed:
        return QStringLiteral("failed");
    }
    return {};
}

QString updateErrorTokenFor(reducer::UpdateError error) {
    switch (error) {
    case reducer::UpdateError::None:
        return {};
    case reducer::UpdateError::Offline:
        return QStringLiteral("offline");
    case reducer::UpdateError::Http:
        return QStringLiteral("http");
    case reducer::UpdateError::ManifestInvalid:
        return QStringLiteral("manifestInvalid");
    case reducer::UpdateError::Corrupt:
        return QStringLiteral("corrupt");
    case reducer::UpdateError::DiskFull:
        return QStringLiteral("diskFull");
    case reducer::UpdateError::Io:
        return QStringLiteral("io");
    case reducer::UpdateError::Stalled:
        return QStringLiteral("stalled");
    case reducer::UpdateError::ApplyFailed:
        return QStringLiteral("applyFailed");
    }
    return {};
}

QString updateNoticeToken(reducer::UpdateNotice notice) {
    switch (notice) {
    case reducer::UpdateNotice::Ready:
        return QStringLiteral("ready");
    case reducer::UpdateNotice::Available:
        return QStringLiteral("available");
    case reducer::UpdateNotice::Unsupported:
        return QStringLiteral("unsupported");
    case reducer::UpdateNotice::Updated:
        return QStringLiteral("updated");
    }
    return {};
}

// Where a portable copy is sent, and the fallback when a manifest carried no
// releaseNotesUrl (the field is advisory and may be dropped by validation).
constexpr const char* kReleasesPageUrl =
    "https://github.com/TinkerNorth/dish-windows/releases/latest";

// The support report's GET of one live session's snapshot; a link that could not be asked answers
// at once with nothing, so the collector is never left waiting for it.
void fetchSnapshotThrough(dish::AppModel* model, const QString& connectionKey, int timeoutMs,
                          const source::ConnectionSnapshotGateway::RawReply& reply) {
    const bool asked = model->wifi()->fetchConnectionDiagnostics(connectionKey, timeoutMs, reply);
    if (!asked) { reply(0, false, QByteArray()); }
}

} // namespace

AppViewModel::AppViewModel(dish::AppModel* model, QObject* parent)
    : QObject(parent), model_(model), slotModel_(this), connectionModel_(this), gamesModel_(this),
      launchersModel_(this),
      captureMode_([this](bool enabled) { model_->setInputCaptureEnabled(enabled); }, this),
      playUi_(this), avSettings_(this), inputOwnership_(model->processor(), &gamepadNav_, this),
      library_(this) {
    gamesModel_.setGamesOnly(true);
    launchersModel_.setLaunchersOnly(true);
    QObject::connect(&captureMode_, &composer::CaptureModeCoordinator::rawInputCaptured, this,
                     &AppViewModel::rawInputCaptured);
    {
        composer::RemoteInputTransport rt;
        rt.isMoonlightActive = [this] { return moonlightPlayOpen_; };
        rt.sendMoonlightKey = [this](bool down, std::uint16_t vk, std::uint8_t mlMods) {
            if (auto ctrl = model_->moonlight()->activeMediaControlChannel();
                ctrl != nullptr && ctrl->isConnected()) {
                ctrl->sendKeyboardEvent(down, vk, mlMods, 0U);
            }
        };
        rt.sendMoonlightUtf8Text = [this](const std::uint8_t* data, std::size_t len) {
            if (auto ctrl = model_->moonlight()->activeMediaControlChannel();
                ctrl != nullptr && ctrl->isConnected()) {
                ctrl->sendUtf8Text(data, len);
            }
        };
        rt.sendMoonlightMouseAbs = [this](std::int16_t x, std::int16_t y, std::int16_t refW,
                                          std::int16_t refH) {
            if (auto ctrl = model_->moonlight()->activeMediaControlChannel();
                ctrl != nullptr && ctrl->isConnected()) {
                ctrl->sendMouseMoveAbs(x, y, refW, refH);
            }
        };
        rt.sendMoonlightMouseButton = [this](bool down, std::uint8_t mlBtn) {
            if (auto ctrl = model_->moonlight()->activeMediaControlChannel();
                ctrl != nullptr && ctrl->isConnected()) {
                ctrl->sendMouseButton(down, mlBtn);
            }
        };
        rt.sendMoonlightScrollV = [this](std::int16_t clicks) {
            if (auto ctrl = model_->moonlight()->activeMediaControlChannel();
                ctrl != nullptr && ctrl->isConnected()) {
                ctrl->sendMouseScrollV(clicks);
            }
        };
        rt.sendMoonlightScrollH = [this](std::int16_t clicks) {
            if (auto ctrl = model_->moonlight()->activeMediaControlChannel();
                ctrl != nullptr && ctrl->isConnected()) {
                ctrl->sendMouseScrollH(clicks);
            }
        };
        const auto activeSatelliteClient = [this]() -> std::shared_ptr<net::SatelliteClient> {
            const auto* ms = model_->multiStream();
            if (ms == nullptr) { return {}; }
            const auto snap = ms->playWindowView();
            if (!snap.open || snap.pcId.isEmpty()) { return {}; }
            auto* conn = model_->wifi()->get(snap.pcId);
            return conn != nullptr ? conn->client() : nullptr;
        };
        rt.sendSatelliteKey = [activeSatelliteClient](const proto7::KeyboardEvent& ev) {
            if (auto client = activeSatelliteClient()) { client->sendKeyboard(ev); }
        };
        rt.sendSatelliteText = [activeSatelliteClient](std::uint16_t seq, const std::uint8_t* data,
                                                       std::size_t len) {
            if (auto client = activeSatelliteClient()) { client->sendText(seq, data, len); }
        };
        rt.sendSatellitePointerAbs = [activeSatelliteClient](const proto7::PointerAbsEvent& ev) {
            if (auto client = activeSatelliteClient()) { client->sendPointerAbs(ev); }
        };
        rt.sendSatelliteClipboard = [activeSatelliteClient](const proto7::ClipboardChunk& chunk) {
            if (auto client = activeSatelliteClient()) { client->sendClipboardChunk(chunk); }
        };
        remoteInput_.setTransport(std::move(rt));
    }
    QObject::connect(&library_, &composer::AppLibraryCoordinator::favoriteChanged, this,
                     [this](const QString& pcId, const QString& appId, bool favorite) {
                         if (library_.activePcId() == pcId) {
                             gamesModel_.setFavorite(appId, favorite);
                             launchersModel_.setFavorite(appId, favorite);
                         }
                     });
    if (auto* power = model_->powerBridge(); power != nullptr) {
        QObject::connect(power, &composer::PowerLifecycleBridge::releaseDesktopInputRequested, this,
                         &AppViewModel::releaseDesktopInputRequested);
    }
    if (auto* media = model_->mediaSupervisor(); media != nullptr) {
        media->setSmtcTitle(tr("PC sound"));
        QObject::connect(media, &composer::MediaPipelineSupervisor::statsTick, this,
                         &AppViewModel::screenStatsChanged);
        QObject::connect(media, &composer::MediaPipelineSupervisor::firstMoonlightFrameReady, this,
                         &AppViewModel::screenStateChanged);
    }
    QObject::connect(&playUi_, &PlayUiController::chromeInteractiveChanged, this,
                     &AppViewModel::setPlayChromeInteractive);
    QObject::connect(&inputOwnership_, &composer::InputOwnershipCoordinator::pointerAbsGenerated,
                     this, &AppViewModel::sendDesktopPointerAbs);
    QObject::connect(&inputOwnership_,
                     &composer::InputOwnershipCoordinator::virtualKeyboardToggleRequested, this,
                     &AppViewModel::virtualKeyboardToggleRequested);
    QObject::connect(model_, &dish::AppModel::stateChanged, this, &AppViewModel::onStateChanged);
    QObject::connect(model_, &dish::AppModel::slotRatesChanged, this,
                     &AppViewModel::onSlotRatesChanged);
    QObject::connect(model_, &dish::AppModel::errorMessage, this, &AppViewModel::errorMessage);
    QObject::connect(model_->connections(), &composer::ConnectionCoordinator::connectionsChanged,
                     this, &AppViewModel::onConnectionsChanged);
    QObject::connect(model_->connections(),
                     &composer::ConnectionCoordinator::customConnectionChanged, this,
                     &AppViewModel::customConnectionChanged);
    QObject::connect(
        model_->connections(), &composer::ConnectionCoordinator::customConnectionFinished, this,
        [this](bool ok, const QString& transport, const QString& targetId,
               const QString& targetLabel, bool needsPairing,
               composer::CustomConnectionErrorKind errorKind,
               const QString& transportErrorMessage) {
            QString err = transportErrorMessage;
            if (errorKind == composer::CustomConnectionErrorKind::InvalidAddress) {
                err = tr("Enter an IP address or host name.");
            } else if (errorKind == composer::CustomConnectionErrorKind::UnreachableAll) {
                err = tr("Could not reach Dish Satellite, Sunshine, Apollo, or Punktfunk at that "
                         "address.");
            }
            emit customConnectionFinished(ok, transport, targetId, targetLabel, needsPairing, err);
        });
    if (auto* ms = model_->multiStream(); ms != nullptr) {
        ms->setSettingsResolver([this](const QString& pcId, const QString& appId,
                                       const dish::screen::DisplayProbeInfo& display) {
            const auto resolved = resolveStreamSettingsFor(pcId, appId, display, false);
            avSettings_.beginSessionWithResolved(resolved);
            if (resolved.sessionMode == "desktop" || resolved.sessionMode == "game") {
                setSessionInputMode(QString::fromStdString(resolved.sessionMode));
            }
            return resolved;
        });
        QObject::connect(&connectionModel_, &ConnectionListModel::nonLatencyChanged, this,
                         &AppViewModel::screenStateChanged);
        QObject::connect(ms, &composer::MultiStreamController::changed, this, [this] {
            if (!library_.activePcId().isEmpty()) {
                syncLibraryModelsFor(library_.activePcId(), /*liveStateOnly=*/true);
            }
            emit screenStateChanged();
        });
        QObject::connect(ms, &composer::MultiStreamController::raisePlayWindowRequested, this,
                         &AppViewModel::raisePlayWindowRequested);
        QObject::connect(ms, &composer::MultiStreamController::multiStreamError, this,
                         &AppViewModel::multiStreamError);
        QObject::connect(ms, &composer::MultiStreamController::autoBindCompleted, this,
                         [this](const QString&, const QString& pcLabel, const QStringList& slotIds,
                                const QStringList& slotNames, bool pictureOpensHere) {
                             if (!dish::screen::shouldShowAutoBindToast(
                                     pictureOpensHere, static_cast<std::size_t>(slotIds.size()))) {
                                 return;
                             }
                             const QString msg =
                                 slotIds.size() == 1
                                     ? tr("%1 bound to %2").arg(slotNames.first(), pcLabel)
                                     : tr("%n controllers bound to %1", "",
                                          static_cast<int>(slotIds.size()))
                                           .arg(pcLabel);
                             postActionToast(msg, QStringLiteral("success"), tr("Undo"),
                                             [this] { undoAutoBind(); });
                         });
    }
    if (auto* reg = model_->screenRegistry(); reg != nullptr) {
        QObject::connect(reg, &composer::ScreenSessionRegistry::soundEndingNotice, this,
                         [this](const QString&, const QString&, int noticeKind) {
                             const auto notice =
                                 static_cast<dish::screen::SoundEndingNotice>(noticeKind);
                             QString msg;
                             QString severity = QStringLiteral("warning");
                             switch (notice) {
                             case dish::screen::SoundEndingNotice::AnotherDeviceTookSound:
                                 msg = tr("Another device took the sound");
                                 break;
                             case dish::screen::SoundEndingNotice::CouldNotPlaySound:
                                 msg = tr("Couldn't play the sound");
                                 severity = QStringLiteral("error");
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
                             postActionToast(msg, severity, QString(), {});
                         });
    }
    QObject::connect(model_, &dish::AppModel::rawJoystickInput, &captureMode_,
                     &composer::CaptureModeCoordinator::onRawJoystickInput);

    QObject::connect(model_->wifi(), &net::WifiConnectionManager::discoveredChanged, this,
                     [this] { emit discoveredChanged(); });
    QObject::connect(model_->wifi(), &net::WifiConnectionManager::scanningChanged, this,
                     [this] { emit scanningChanged(); });
    QObject::connect(model_, &dish::AppModel::discoveryActiveChanged, this, [this] {
        emit discoveryActiveChanged();
        const ConnectionTally tally = tallyConnections(model_->state().connections);
        const QString nextSummary = summaryTextFor(tally);
        if (nextSummary != summaryText_) {
            summaryText_ = nextSummary;
            emit stateChanged();
        }
    });
    QObject::connect(model_->wifi(), &net::WifiConnectionManager::reversePairingChanged, this,
                     [this] { emit reversePairingChanged(); });
    QObject::connect(model_, &dish::AppModel::catalogStateChanged, this,
                     [this] { emit emulateStateChanged(); });

    // Moonlight (GameStream) subsystem: relay its host-list, scan, and pairing edges
    // to our own Qt NOTIFYs so QML views never reset host models on scan ticks.
    QObject::connect(model_->moonlight(), &net::MoonlightManager::hostsChanged, this, [this] {
        const int prevBound = boundSlotCount_;
        const int prevUnbound = unboundControllerCount_;
        publishSlotCounts(model_->state());
        emit moonlightHostsChanged();
        if (boundSlotCount_ != prevBound || unboundControllerCount_ != prevUnbound) {
            emit stateChanged();
        }
    });
    QObject::connect(model_->moonlight(), &net::MoonlightManager::routesChanged, this, [this] {
        publishSlotCounts(model_->state());
        emit moonlightHostsChanged();
        emit stateChanged();
    });
    QObject::connect(model_->moonlight(), &net::MoonlightManager::scanningChanged, this,
                     [this] { emit moonlightScanningChanged(); });
    QObject::connect(model_->moonlight(), &net::MoonlightManager::pairingFinished, this,
                     [this](const QString& id, bool ok) { emit moonlightPairingFinished(id, ok); });
    QObject::connect(model_->moonlight(), &net::MoonlightManager::appListReady, this,
                     [this](const QString& id, const QStringList& ids, const QStringList& titles) {
                         lastMoonlightAppsHostId_ = id;
                         QList<net::MoonlightApp> apps = model_->moonlight()->cachedAppsForHost(id);
                         if (apps.isEmpty()) {
                             apps.reserve(ids.size());
                             for (int i = 0; i < ids.size() && i < titles.size(); ++i) {
                                 apps.append(net::MoonlightApp{ids.at(i), titles.at(i), false});
                             }
                         }
                         library_.storeMoonlightApps(id, std::move(apps));
                         emit moonlightAppsChanged(id);
                         emit appLibraryChanged(id);
                         emit screenStateChanged();
                     });
    QObject::connect(
        model_->moonlight(), &net::MoonlightManager::sessionPhaseChanged, this,
        [this](const QString& id) {
            if (moonlightPlayOpen_ && id == moonlightPlayHostId_) {
                const auto phase = model_->moonlight()->sessionPhase(id);
                if (phase.has_value() && *phase == moonlight::SessionPhase::Streaming) {
                    moonlightSwitchingSettings_ = false;
                } else if (!phase.has_value() || *phase == moonlight::SessionPhase::Closed ||
                           *phase == moonlight::SessionPhase::Failed ||
                           *phase == moonlight::SessionPhase::Idle) {
                    moonlightPlayOpen_ = false;
                    moonlightSwitchingSettings_ = false;
                    moonlightPlayHostId_.clear();
                    avSettings_.clearLiveSession();
                    if (auto* media = model_->mediaSupervisor(); media != nullptr) {
                        media->setMoonlightActive(false);
                    }
                    playUi_.clearAll();
                    syncInputOwnership();
                }
                emit screenStateChanged();
            }
        });
    QObject::connect(model_->moonlight(), &net::MoonlightManager::mediaSinkChanged, this, [this] {
        if (moonlightPlayOpen_) { emit screenStateChanged(); }
    });

    // The settings stores republish through StateSource Observables, not Qt
    // signals, so subscribe to turn a republish into our Qt NOTIFY.
    // emitCurrent=false: the getters read the initial values lazily.
    themeSub_ = model_->themeStore()->state().subscribe(
        [this](const source::ThemeMode&) { emit themeModeChanged(); }, false);
    crashSub_ = model_->crashStore()->state().subscribe(
        [this](bool) { emit crashReportingChanged(); }, false);
    backgroundSub_ = model_->backgroundStore()->state().subscribe(
        [this](const source::BackgroundPreferences&) { emit runInBackgroundChanged(); }, false);
    QObject::connect(model_->background(), &composer::BackgroundCoordinator::showWindowRequested,
                     this, &AppViewModel::showWindowRequested);
    QObject::connect(model_->background(),
                     &composer::BackgroundCoordinator::openDiagnosticsRequested, this,
                     &AppViewModel::openDiagnosticsRequested);
    QObject::connect(model_->background(), &composer::BackgroundCoordinator::openSettingsRequested,
                     this, &AppViewModel::openSettingsRequested);
    QObject::connect(model_->background(), &composer::BackgroundCoordinator::quitRequested, this,
                     &AppViewModel::quitRequested);
    QObject::connect(model_->background(),
                     &composer::BackgroundCoordinator::trayAvailabilityChanged, this,
                     [this](bool) { emit trayAvailableChanged(); });
    refreshStartWithWindows();
    onboardingSub_ = model_->onboardingStore()->state().subscribe(
        [this](const source::OnboardingState&) {
            const bool needed = !model_->onboardingStore()->welcomeCompleted();
            if (needed != onboardingNeeded_) {
                onboardingNeeded_ = needed;
                emit onboardingNeededChanged();
            }
        },
        false);
    onboardingNeeded_ = !model_->onboardingStore()->welcomeCompleted();

    // The updater publishes ONE slice; every update property reads this cache,
    // so the whole surface can never disagree with itself mid-frame.
    // emitCurrent=true: the initial phase already carries a quarantined
    // ApplyFailed when there is one.
    updateSub_ = model_->updates()->status().subscribe(
        [this](const reducer::UpdateStatus& status) {
            const bool prefsMoved = status.checksEnabled != update_.checksEnabled ||
                                    status.autoDownload != update_.autoDownload;
            update_ = status;
            emit updateChanged();
            if (prefsMoved) { emit updatePrefsChanged(); }
        },
        true);
    updatePrefsSub_ = model_->updatePreferenceStore()->state().subscribe(
        [this](const source::UpdatePreferences&) { emit updatePrefsChanged(); }, false);
    QObject::connect(model_->sleepCoordinator(), &composer::SleepCoordinator::pausedWhileLidClosed,
                     this, &AppViewModel::pausedWhileLidClosed);
    QObject::connect(model_->updates(), &update::UpdateCoordinator::notice, this,
                     [this](reducer::UpdateNotice notice, const QString& version) {
                         emit updateNotice(updateNoticeToken(notice), version);
                     });

    // The composer's derived intent, so the pill cannot claim a reach the
    // preferences no longer ask for.
    keepAwakeSub_ = model_->wakeState().subscribe(
        [this](const composer::WakeState& wake) {
            if (const QString token = keepAwakeReachToken(wake.reach); token != keepAwakeReach_) {
                keepAwakeReach_ = token;
                emit stateChanged();
            }
        },
        true);

    keepAwakePrefsSub_ = model_->keepAwakeStore()->state().subscribe(
        [this](const reducer::KeepAwakePreferences&) { emit keepAwakePrefsChanged(); }, false);

    QObject::connect(model_->featureSettings(), &FeatureSettings::changed, this, [this] {
        emit lightbarChanged();
        emit forwardedFeaturesChanged();
    });
    lightbarSwitchSub_ = model_->lightbarEnabledStore()->state().subscribe(
        [this](const source::LightbarEnabledMap&) {
            emit lightbarChanged();
            emit forwardedFeaturesChanged();
        },
        false);
    if (!uiPrefs_.deviceName().isEmpty()) { model_->wifi()->setDeviceName(uiPrefs_.deviceName()); }

    gamepadNav_.setLayoutPreference(uiPrefs_.layoutPreference());
    QObject::connect(&gamepadNav_, &dish::input::GamepadNavBridge::handheldModeChanged, this,
                     [this] {
                         syncInputOwnership();
                         emit handheldModeChanged();
                     });
    QObject::connect(&gamepadNav_, &dish::input::GamepadNavBridge::layoutPreferenceChanged, this,
                     &AppViewModel::layoutPreferenceChanged);
    QObject::connect(&gamepadNav_, &dish::input::GamepadNavBridge::modeToggleChordPressed, this,
                     &AppViewModel::toggleSessionInputMode);
    QObject::connect(&gamepadNav_, &dish::input::GamepadNavBridge::guideChordPressed, this,
                     [this] { sendSpecialKey(QStringLiteral("guide")); });
    QObject::connect(this, &AppViewModel::stateChanged, this, &AppViewModel::syncInputOwnership);
    QObject::connect(this, &AppViewModel::screenStateChanged, this,
                     &AppViewModel::syncInputOwnership);
    refreshHandheldDetection();
    syncInputOwnership();

    // WifiConnection::idFor(server) is already the stable id the sheet knows, so
    // the rejected-PIN forward is verbatim.
    QObject::connect(model_, &dish::AppModel::pairingFailed, this,
                     [this](const QString& connectionId, const QString& reason) {
                         emit pairingFailed(connectionId, reason);
                     });

    // Only System follows the OS scheme; an explicit Light/Dark pick ignores it.
    if (auto* hints = QGuiApplication::styleHints()) {
        QObject::connect(hints, &QStyleHints::colorSchemeChanged, this, [this](Qt::ColorScheme) {
            if (model_->themeStore()->mode() != source::ThemeMode::System) { return; }
            ui::setActiveAppearance(ui::detectSystemAppearance());
            if (themeAppliedSink_) {
                themeAppliedSink_(ui::activeAppearance() == ui::Appearance::Dark);
            }
            emit themeModeChanged();
        });
    }

    // ── Apply coordinator ────────────────────────────────────────────────────
    {
        composer::ApplyBindingPort applyPort;
        applyPort.resolveSlotForBind = [this](const QString& id) {
            return resolveSlotIdForBind(id);
        };
        applyPort.resolveLiveSlot = [this](const QString& id) { return resolveLiveSlotId(id); };
        applyPort.slotById = [this](const QString& id) -> std::optional<models::ControllerSlot> {
            if (const auto* s = slotById(id)) { return *s; }
            return std::nullopt;
        };
        applyPort.isMoonlightHost = [this](const QString& id) { return isMoonlightHost(id); };
        applyPort.priorMoonlightBinding = [this](const QString& id) {
            return model_->moonlight()->binding(id);
        };
        applyPort.satelliteBindings = [this]() { return model_->hub()->bindings(); };
        applyPort.savedControllerType = [this](const std::string& cid, const std::string& sid) {
            return model_->typeStore()->typeFor(cid, sid);
        };
        applyPort.savedTouchpadMode = [this](const std::string& cid) {
            return model_->touchpadModeStore()->modeFor(cid);
        };
        applyPort.motionEnabled = [this](const QString& id) { return motionEnabledFor(id); };
        applyPort.rumbleEnabled = [this](const QString& id) { return rumbleEnabledFor(id); };
        applyPort.micEnabled = [this](const QString& id) { return micEnabledFor(id); };
        applyPort.speakerEnabled = [this](const QString& id) { return speakerEnabledFor(id); };
        applyPort.setSlotPath = [this](const QString& id, const QString& choice) {
            setSlotPath(id, choice);
        };
        applyPort.setControllerType = [this](const std::string& cid, const std::string& sid,
                                             int type) {
            model_->typeStore()->setType(cid, sid, type);
        };
        applyPort.clearControllerType = [this](const std::string& cid, const std::string& sid) {
            model_->typeStore()->clear(cid, sid);
        };
        applyPort.setTouchpadMode = [this](const std::string& cid, const std::string& mode) {
            setTouchpadMode(QString::fromStdString(cid), QString::fromStdString(mode));
        };
        applyPort.clearTouchpadMode = [this](const std::string& cid) {
            model_->touchpadModeStore()->clearMode(cid);
        };
        applyPort.setMotionEnabled = [this](const QString& id, bool on) {
            setMotionEnabled(id, on);
        };
        applyPort.setRumbleEnabled = [this](const QString& id, bool on) {
            setRumbleEnabled(id, on);
        };
        applyPort.setMicEnabled = [this](const QString& id, bool on) { setMicEnabled(id, on); };
        applyPort.setSpeakerEnabled = [this](const QString& id, bool on) {
            setSpeakerEnabled(id, on);
        };
        applyPort.forgetAndUnbindMoonlight = [this](const QString& id) {
            auto* const moon = model_->moonlight();
            moon->forgetBinding(id);
            moon->unbindSlot(id);
        };
        applyPort.rememberMoonlightAndReattach = [this](const models::MoonlightBinding& binding) {
            model_->moonlight()->rememberBinding(binding);
            reattachMoonlightBindings();
        };
        applyPort.applyMoonlightBinding = [this](const QString& sid, const QString& hid, int type) {
            return applyMoonlightBinding(sid, hid, type);
        };
        applyPort.bindSatellite = [this](const QString& sid, const QString& cid) {
            bindSlot(sid, cid);
        };
        applyPort.unbindSatellite = [this](const QString& sid) { model_->hub()->unbind(sid); };
        applyPort.setTaskbarApplyInFlight = [this](bool inFlight) {
            model_->setTaskbarApplyInFlight(inFlight);
        };
        applyCoordinator_ = std::make_unique<composer::ApplyBindingCoordinator>(
            std::move(applyPort), model_->screenScheduler(), this);
        QObject::connect(applyCoordinator_.get(), &composer::ApplyBindingCoordinator::applyChanged,
                         this, &AppViewModel::applyChanged);
        QObject::connect(applyCoordinator_.get(), &composer::ApplyBindingCoordinator::applyFinished,
                         this, &AppViewModel::applyFinished);
    }

    if (auto* bt = model_->bluetoothRadio(); bt != nullptr) {
        bluetoothSub_ = bt->state().subscribe(
            [this](const source::BluetoothRadioState& radio) {
                if (radio.present != bluetoothPresent_ || radio.enabled != bluetoothEnabled_) {
                    bluetoothPresent_ = radio.present;
                    bluetoothEnabled_ = radio.enabled;
                    emit bluetoothChanged();
                }
            },
            /*emitCurrent=*/true);
        bt->refresh();
    }

    telemetryTimer_ = new QTimer(this);
    telemetryTimer_->setInterval(1'000);
    QObject::connect(telemetryTimer_, &QTimer::timeout, this, &AppViewModel::onTelemetryTick);

    // The recorder writes on the main thread, so the relay needs no hop.
    diagnosticsLogSub_ = model_->diagnosticsLog().subscribe(
        [this](const std::vector<reducer::DiagnosticsEvent>&) { emit diagnosticsLogChanged(); },
        false);
    controllerDbSub_ = model_->controllerDbStatus().subscribe(
        [this](const source::controllerdb::ControllerDbStatus&) { emit controllerDbChanged(); },
        false);
    controllerDbPrefsSub_ = model_->controllerDbPrefs()->state().subscribe(
        [this](const source::ControllerDbPreferences&) { emit controllerDbChanged(); }, false);
    outcomesSub_ = model_->padOutcomes()->state().subscribe(
        [this](const source::PadTestOutcomeMap&) { emit testOutcomesChanged(); }, false);
    QObject::connect(model_->bench(), &composer::FeedbackBenchCoordinator::benchChanged, this,
                     &AppViewModel::benchChanged);
    QObject::connect(model_->diagnosticsHandoff(), &source::DiagnosticsHandoff::handedOff, this,
                     &AppViewModel::diagnosticsMailHandedOff);
    snapshotGateway_ = std::make_unique<source::ConnectionSnapshotGateway>(
        [model = model_](const QString& key, int timeoutMs,
                         const source::ConnectionSnapshotGateway::RawReply& reply) {
            fetchSnapshotThrough(model, key, timeoutMs, reply);
        });
    {
        composer::DiagnosticsSessionPort diagPort;
        diagPort.setInputInspectionActive = [this](bool active) {
            model_->setInputInspectionActive(active);
        };
        diagPort.inspectInput = [this](const std::string& sid) {
            return model_->processor()->inspect(sid);
        };
        diagPort.startBench = [this](const QString& sid, reducer::BenchTest test) {
            model_->bench()->start(sid, test);
        };
        diagPort.endBenchTest = [this](const QString& sid, reducer::BenchTest test) {
            model_->bench()->endTest(sid, test);
        };
        diagPort.cancelBench = [this](const QString& sid, reducer::BenchTest test) {
            model_->bench()->cancel(sid, test);
        };
        diagPort.armDirectCapture = [this](const QString& sid) {
            return model_->armDirectCapture(sid);
        };
        diagPort.directCapturedReports = [this](const QString& sid) {
            return model_->directCapturedReports(sid);
        };
        diagPort.directHardwareFacts =
            [this](const QString& sid) -> std::optional<diagnostics::UsbHardwareFacts> {
            const auto dev = model_->directDeviceFor(sid);
            return dev.has_value() ? std::optional<diagnostics::UsbHardwareFacts>(dev->hardware)
                                   : std::nullopt;
        };
        diagPort.askableLiveSatellites = [this]() {
            std::vector<std::string> live;
            for (const auto& link : model_->connections()->connections().value()) {
                const auto* conn = model_->wifi()->get(QString::fromStdString(link.id));
                const bool askable = conn != nullptr && conn->client() && !satelliteIsOlder(*conn);
                if (askable) { live.push_back(link.id); }
            }
            return live;
        };
        diagPort.readPowerStatus = [this]() { return model_->readPowerStatus(); };
        diagPort.countUsbHostControllers = [this]() { return model_->countUsbHostControllers(); };
        diagnosticsSession_ = std::make_unique<composer::DiagnosticsSessionCoordinator>(
            std::move(diagPort), snapshotGateway_.get(), model_->screenClock(),
            model_->screenScheduler(), this);
        QObject::connect(
            diagnosticsSession_.get(), &composer::DiagnosticsSessionCoordinator::inputSampled, this,
            [this](const input::GamepadInputProcessor::Inspection& seen) {
                if (diagnosticsSession_ != nullptr && diagnosticsSession_->isInspecting()) {
                    publishInputSnapshot(inputSnapshotRow(seen));
                } else {
                    publishInputSnapshot({});
                }
            });
        QObject::connect(diagnosticsSession_.get(),
                         &composer::DiagnosticsSessionCoordinator::stickBenchChanged, this,
                         &AppViewModel::publishStickTest);
        QObject::connect(diagnosticsSession_.get(),
                         &composer::DiagnosticsSessionCoordinator::controllerCaptureChanged, this,
                         &AppViewModel::controllerCaptureChanged);
        QObject::connect(diagnosticsSession_.get(),
                         &composer::DiagnosticsSessionCoordinator::reportReadyChanged, this,
                         &AppViewModel::reportReadyChanged);
    }

    onStateChanged();
    onConnectionsChanged();
}

AppViewModel::~AppViewModel() {
    if (model_ != nullptr && model_->multiStream() != nullptr) {
        model_->multiStream()->setSettingsResolver({});
    }
    bluetoothSub_ = {};
    applyCoordinator_.reset();
    diagnosticsSession_.reset();
}

// What the header strip reads off the connection list: how many are live, how many exist, and the
// name of the first live one, which is the label a single connection is shown by.
AppViewModel::ConnectionTally
AppViewModel::tallyConnections(const QList<models::ConnectionSummary>& conns) {
    ConnectionTally tally;
    for (const auto& c : conns) {
        if (c.live != models::LinkState::Connected) { continue; }
        ++tally.live;
        if (tally.firstLabel.isEmpty()) { tally.firstLabel = c.label; }
    }
    tally.total = static_cast<int>(conns.size());
    return tally;
}

// One live connection is shown by its own name rather than a count, because the count would say
// less than the label does.
QString AppViewModel::statusTextFor(const ConnectionTally& tally) const {
    if (tally.live == 0 && tally.total == 0) { return tr("No connections yet"); }
    if (tally.live == 0) { return tr("%n paired", "", tally.total); }
    if (tally.live == 1) { return tally.firstLabel; }
    return tr("%n online", "", tally.live);
}

// The plural rides the TOTAL, matching Android's status_connected_of: "1 of 1 online" reads
// singular, "2 of 5 online" plural.
QString AppViewModel::summaryTextFor(const ConnectionTally& tally) const {
    if (tally.live == 0 && tally.total == 0) {
        return model_->isDiscoveryActive() ? tr("Looking for PCs on your network…")
                                           : tr("Add a connection");
    }
    if (tally.live == 0) { return tr("%n paired", "", tally.total); }
    return tr("%1 of %n online", "", tally.total).arg(tally.live);
}

namespace {

// Over the slots that can carry a binding: a receiver's card is never the pad to set up.
QString defaultPadSlotIdFor(const QList<models::ControllerSlot>& slotList) {
    std::vector<const models::ControllerSlot*> candidates;
    std::vector<bool> hostBuiltIn;
    for (const auto& s : slotList) {
        if (!s.bindable) { continue; }
        candidates.push_back(&s);
        hostBuiltIn.push_back(s.hostBuiltIn);
    }
    const int index = reducer::defaultPadIndex(hostBuiltIn);
    return index < 0 ? QString() : candidates[static_cast<std::size_t>(index)]->id;
}

} // namespace

void AppViewModel::publishSlotCounts(const MainUiState& st) {
    slotCount_ = static_cast<int>(st.slotList.size());
    defaultPadSlotId_ = defaultPadSlotIdFor(st.slotList);
    int bound = 0;
    int unboundReady = 0;
    for (const auto& s : st.slotList) {
        const bool isBound =
            s.boundConnectionId.has_value() || !model_->moonlight()->boundHostFor(s.id).isEmpty();
        if (isBound) {
            ++bound;
        } else if (s.bindable && !s.waitingForController) {
            ++unboundReady;
        }
    }
    boundSlotCount_ = bound;
    unboundControllerCount_ = unboundReady;
    streamingSlotCount_ = composer::streamingSlotCount(st.slotList);
}

void AppViewModel::publishPairingTarget(const MainUiState& st) {
    pairingActive_ = st.pairingTarget.has_value();
    pairingServerName_ = pairingActive_ ? st.pairingTarget->name : QString();
    pairingServerId_ = pairingActive_ ? st.pairingTarget->id() : QString();
}

void AppViewModel::onStateChanged() {
    const auto& st = model_->state();
    syncKnownSlotIdentities();

    const ConnectionTally tally = tallyConnections(st.connections);
    onlineCount_ = tally.live;
    connectionCount_ = tally.total;
    firstOnlineName_ = tally.firstLabel;
    statusText_ = statusTextFor(tally);
    summaryText_ = summaryTextFor(tally);
    busy_ = st.busy;

    publishSlotCounts(st);
    publishPairingTarget(st);
    slotModel_.setState(st.slotList);

    // Best-effort: the sheet reads a rising online count as "a pair just landed".
    if (tally.live > lastOnlineCount_) { emit pairingSucceeded(); }
    lastOnlineCount_ = tally.live;

    // A device attach or detach also moves the slot list, so check whether
    // deadzone rows actually changed before notifying DeadzoneSettingsPage.
    emitDeadzonesIfChanged();

    // And a pad that has just appeared may already carry a standing Moonlight binding, which is
    // what starts its session.
    reattachMoonlightBindings();
    refreshHandheldDetection();

    emit stateChanged();
}

void AppViewModel::onSlotRatesChanged() {
    // 1 Hz live-rate patch only: updates SlotListModel roles in-place with zero
    // coarse stateChanged() or deadzonesChanged() fan-out.
    slotModel_.setState(model_->state().slotList);
    emit slotRatesChanged();
}

void AppViewModel::emitDeadzonesIfChanged() {
    const QVariantList next = deadzoneDevices();
    if (next == lastDeadzoneDevices_) { return; }
    lastDeadzoneDevices_ = next;
    emit deadzonesChanged();
}

void AppViewModel::onConnectionsChanged() {
    const auto rows = model_->connections()->connections().value();
    connectionModel_.setRows(rows);
    // The slot model's bound-satellite join reads the same derived rows.
    slotModel_.setConnectionRows(rows);

    // Keyed on the id SET of persisted/remembered rows rather than transient
    // mid-pair connections, so unpaired PCs stay in Found on network until
    // pairing persists a key, and per-second latency ticks never churn FOUND.
    QSet<QString> ids;
    ids.reserve(static_cast<qsizetype>(rows.size()));
    for (const auto& row : rows) {
        const QString id = QString::fromStdString(row.id);
        if (model_->wifi()->hasPersistedPairing(id)) { ids.insert(id); }
    }
    if (ids != connectionRowIds_) {
        connectionRowIds_ = std::move(ids);
        emit discoveredChanged();
    }
}

void AppViewModel::onTelemetryTick() {
    const auto snap = model_->processor()->drainTelemetry();
    if (snap.events == eventsPerSec_ && snap.sends == sendsPerSec_ &&
        snap.totalSent == totalSent_) {
        return;
    }
    eventsPerSec_ = snap.events;
    sendsPerSec_ = snap.sends;
    totalSent_ = snap.totalSent;
    emit telemetryChanged();
}

// Derived on read so no second cache can drift from discoveredServers().
int AppViewModel::foundCount() const { return static_cast<int>(discoveredServers().size()); }

bool AppViewModel::railCollapsed() const { return uiPrefs_.railCollapsed(); }

void AppViewModel::setRailCollapsed(bool collapsed) {
    if (uiPrefs_.railCollapsed() == collapsed) { return; }
    uiPrefs_.setRailCollapsed(collapsed);
    emit railCollapsedChanged();
}

double AppViewModel::uiScale() const { return uiPrefs_.uiScale(); }

void AppViewModel::setUiScale(double scale) {
    const double before = uiPrefs_.uiScale();
    uiPrefs_.setUiScale(scale);
    if (std::abs(uiPrefs_.uiScale() - before) >= 0.001) { emit uiScaleChanged(); }
}

QString AppViewModel::deviceName() const {
    const QString stored = uiPrefs_.deviceName();
    return stored.isEmpty() ? model_->wifi()->deviceName() : stored;
}

void AppViewModel::setDeviceName(const QString& name) {
    const QString trimmed = name.trimmed();
    if (trimmed == deviceName()) { return; }
    uiPrefs_.setDeviceName(trimmed);
    if (!trimmed.isEmpty()) { model_->wifi()->setDeviceName(trimmed); }
    emit deviceNameChanged();
}

bool AppViewModel::lightbarFollowGame() const {
    return model_->featureSettings()->lightbarMode() == LightbarMode::FollowGame;
}

void AppViewModel::setLightbarFollowGame(bool followGame) {
    model_->featureSettings()->setLightbarMode(followGame ? LightbarMode::FollowGame
                                                          : LightbarMode::Off);
    emit lightbarChanged();
    emit forwardedFeaturesChanged();
}

bool AppViewModel::motionForwardingEnabled() const {
    return model_->featureSettings()->motionForwardingEnabled();
}

void AppViewModel::setMotionForwardingEnabled(bool enabled) {
    model_->featureSettings()->setMotionForwardingEnabled(enabled);
}

bool AppViewModel::rumbleForwardingEnabled() const {
    return model_->featureSettings()->rumbleForwardingEnabled();
}

void AppViewModel::setRumbleForwardingEnabled(bool enabled) {
    model_->featureSettings()->setRumbleForwardingEnabled(enabled);
}

bool AppViewModel::touchpadForwardingEnabled() const {
    return model_->featureSettings()->touchpadForwardingEnabled();
}

void AppViewModel::setTouchpadForwardingEnabled(bool enabled) {
    model_->featureSettings()->setTouchpadForwardingEnabled(enabled);
}

void AppViewModel::bindSlot(const QString& slotId, const QString& connectionId) {
    model_->hub()->bind(slotId, connectionId);
}

void AppViewModel::unbindSlot(const QString& slotId) {
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    // The two paths keep separate routing tables and each one ignores a slot it
    // does not hold, so unbinding is asked of both rather than guessed at.
    if (!model_->moonlight()->boundHostFor(target).isEmpty()) {
        model_->moonlight()->unbindSlot(target);
    }
    // The intent goes with the routing: an unbound pad has no standing binding.
    model_->moonlight()->forgetBinding(target);
    model_->hub()->unbind(target);
    if (target != slotId) {
        model_->moonlight()->forgetBinding(slotId);
        model_->hub()->unbind(slotId);
    }
}

namespace {
int computeSdlUnitKey(dish::AppModel* model, const QString& slotId, int vendorId, int productId) {
    if (vendorId == 0 && productId == 0) { return 0; }
    int index = 0;
    for (const auto& d : model->bridge()->devices()) {
        if (d.bluetooth || d.vendorId != vendorId || d.productId != productId) { continue; }
        if (d.id == slotId) { return index; }
        ++index;
    }
    return -1;
}

// A synthetic slot's id packs its pad's model, so it parses; a receiver slot's
// pick is its model's, shared by the receiver's other slots. An SDL slot's id
// ("sdl:<iid>") does not parse, and falls back to the bridge device list.
// nullopt means neither yields an identity.
std::optional<std::pair<int, int>> resolveSlotVidPid(dish::AppModel* model, const QString& slotId) {
    if (const auto pad = reducer::parseDirectSlotId(slotId.toStdString())) {
        return std::make_pair(pad->vendorId, pad->productId);
    }
    for (const auto& d : model->bridge()->devices()) {
        if (d.id == slotId) {
            if (d.vendorId == 0 || d.productId == 0) { return std::nullopt; }
            return std::make_pair(d.vendorId, d.productId);
        }
    }
    return std::nullopt;
}
} // namespace

std::vector<reducer::SlotIdentityEntry> AppViewModel::buildSlotIdentities() const {
    const auto& st = model_->state();
    std::vector<reducer::SlotIdentityEntry> out;
    out.reserve(static_cast<std::size_t>(st.slotList.size()));
    std::map<std::pair<int, int>, int> fallbackUnitCount;
    for (const auto& s : st.slotList) {
        reducer::SlotIdentityEntry e;
        e.id = s.id.toStdString();
        e.vendorId = s.vendorId;
        e.productId = s.productId;
        e.usbDirect = s.usbDirect;
        e.bluetooth = s.bluetooth;
        e.bindable = s.bindable;
        if (s.boundConnectionId.has_value()) {
            e.boundConnectionId = s.boundConnectionId->toStdString();
        } else {
            const QString moonHost = model_->moonlight()->boundHostFor(s.id);
            if (!moonHost.isEmpty()) { e.boundConnectionId = moonHost.toStdString(); }
        }
        if (s.usbDirect) {
            if (const auto parsed = reducer::parseDirectSlotId(e.id)) { e.unitKey = parsed->unit; }
        } else if (!s.bluetooth && s.vendorId != 0 && s.productId != 0) {
            const int bridgeUnit = computeSdlUnitKey(model_, s.id, s.vendorId, s.productId);
            auto& seq = fallbackUnitCount[{s.vendorId, s.productId}];
            e.unitKey = bridgeUnit >= 0 ? bridgeUnit : seq;
            ++seq;
        }
        out.push_back(std::move(e));
    }
    return out;
}

std::optional<reducer::SlotIdentityEntry>
AppViewModel::resolveKnownSlotTarget(const QString& slotId) const {
    const std::string key = slotId.toStdString();
    if (const auto known = slotTracker_.findKnown(key); known.has_value()) { return known; }
    for (const auto& d : model_->bridge()->devices()) {
        if (d.id != slotId) { continue; }
        if (d.vendorId == 0 && d.productId == 0) { return std::nullopt; }
        reducer::SlotIdentityEntry e;
        e.id = key;
        e.vendorId = d.vendorId;
        e.productId = d.productId;
        e.usbDirect = false;
        e.bluetooth = d.bluetooth;
        e.bindable = true;
        if (!d.bluetooth) {
            const int u = computeSdlUnitKey(model_, slotId, d.vendorId, d.productId);
            if (u >= 0) { e.unitKey = u; }
        }
        return e;
    }
    return std::nullopt;
}

QString AppViewModel::resolveLiveSlotIdInternal(const QString& slotId, bool requireBindable,
                                                bool preferDirectTwin) const {
    if (slotId.isEmpty()) { return {}; }
    return slotTracker_.resolveLiveSlotId(slotId, buildSlotIdentities(),
                                          resolveKnownSlotTarget(slotId), requireBindable,
                                          preferDirectTwin);
}

QString AppViewModel::resolveLiveSlotId(const QString& slotId) const {
    return resolveLiveSlotIdInternal(slotId, /*requireBindable=*/false, /*preferDirectTwin=*/false);
}

void AppViewModel::syncKnownSlotIdentities() {
    const auto migrations = slotTracker_.sync(buildSlotIdentities());
    if (migrations.empty()) { return; }

    const source::SlotSwitchStores switchStores{
        *model_->motionEnabledStore(), *model_->rumbleEnabledStore(),
        *model_->lightbarEnabledStore(), *model_->micEnabledStore(),
        *model_->speakerEnabledStore()};
    for (const auto& m : migrations) {
        if (m.wasUnbound) { source::carrySlotSwitches(switchStores, m.fromId, m.toId); }
        for (const auto& conn : model_->state().connections) {
            const std::string cid = conn.id.toStdString();
            if (const auto saved = model_->typeStore()->typeFor(cid, m.fromId)) {
                model_->typeStore()->setType(cid, m.toId, *saved);
            }
        }
    }
}

void AppViewModel::setSlotPath(const QString& slotId, const QString& choice) {
    auto* usb = model_->usbManager();
    if (usb == nullptr) { return; }
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    std::optional<std::pair<int, int>> vidPid = resolveSlotVidPid(model_, target);
    if (!vidPid.has_value()) {
        if (const auto known = resolveKnownSlotTarget(slotId)) {
            if (known->vendorId != 0 || known->productId != 0) {
                vidPid = std::make_pair(known->vendorId, known->productId);
            }
        }
    }
    if (!vidPid.has_value()) { return; }
    const auto [vendorId, productId] = *vidPid;
    // "auto" clears the override and lets the resolution policy decide.
    if (choice == QLatin1String("auto")) {
        usb->clearChoice(vendorId, productId);
    } else if (choice == QLatin1String("direct")) {
        usb->setPathChoice(vendorId, productId, reducer::PathChoice::Direct);
    } else if (choice == QLatin1String("standard")) {
        usb->setPathChoice(vendorId, productId, reducer::PathChoice::Standard);
    }
    // An unrecognised string is ignored. A real pick triggers AppModel's rebuild,
    // which re-emits stateChanged, so the slot roles need no NOTIFY of their own.
}

QVariantList AppViewModel::availableConnectionsForSlot(const QString& slotId) const {
    const auto& st = model_->state();
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;

    // The holdover the picker keeps even while that connection is offline.
    std::optional<QString> boundConnectionId;
    for (const auto& s : st.slotList) {
        if (s.id == target) {
            boundConnectionId = s.boundConnectionId;
            break;
        }
    }

    // Candidates are the connections not bound to ANOTHER slot. This slot's own
    // binding stays in, because the reducer's holdover has to see it.
    QList<models::ConnectionSummary> candidates;
    for (const auto& c : st.connections) {
        const bool boundElsewhere =
            c.boundSlotId.has_value() && *c.boundSlotId != target && *c.boundSlotId != slotId;
        if (!boundElsewhere) { candidates.append(c); }
    }

    QVariantList out;
    for (const auto& c : reducer::connectionsVisibleInPicker(candidates, boundConnectionId)) {
        QVariantMap m;
        m[QStringLiteral("connectionId")] = c.id;
        m[QStringLiteral("label")] = c.label;
        m[QStringLiteral("dotColor")] = dotColorToken(c.live);
        m[QStringLiteral("glyph")] = glyphToken(c.live);
        out.append(m);
    }
    return out;
}

void AppViewModel::refreshEmulate(const QString& slotId) { model_->refreshCatalogForSlot(slotId); }

bool AppViewModel::emulateLoading() const {
    // Loading means "loading AND nothing to show": once types are cached, a
    // background revalidate shows them stale rather than a blank spinner.
    const auto& s = model_->catalogState();
    return s.isLoading() && !s.hasData();
}

QString AppViewModel::emulateError() const {
    // The core carries a reason code, never a string, so the localization
    // happens here at the UI edge. "" means there is no error to show.
    const auto& s = model_->catalogState();
    if (!s.isError() || !s.error.has_value()) { return {}; }
    switch (*s.error) {
    case source::CatalogError::Unreachable:
        return tr("Couldn’t reach the satellite to load controller types.");
    case source::CatalogError::ServerError:
        return tr("The satellite couldn’t provide controller types right now.");
    case source::CatalogError::Malformed:
        return tr("The satellite sent an unreadable controller-type list.");
    }
    return {};
}

bool AppViewModel::emulateStale() const { return model_->catalogState().stale; }

namespace {
QVariantList typeRows(const QList<composer::PickableType>& types) {
    QVariantList out;
    for (const auto& t : types) {
        QVariantMap m;
        m[QStringLiteral("type")] = t.type;
        m[QStringLiteral("slug")] = t.slug;
        m[QStringLiteral("name")] = t.name;
        m[QStringLiteral("shortName")] = t.shortName;
        m[QStringLiteral("description")] = t.description;
        m[QStringLiteral("known")] = t.known;
        out.append(m);
    }
    return out;
}
} // namespace

QVariantList AppViewModel::emulateTypes(const QString& slotId) const {
    return typeRows(model_->pickableTypesFor(slotId));
}

int AppViewModel::emulateCurrentType(const QString& slotId) const {
    return model_->currentTypeFor(slotId);
}

void AppViewModel::refreshEmulateForHost(const QString& connectionId) {
    model_->refreshCatalogForConnection(connectionId);
}

QVariantList AppViewModel::emulateTypesForHost(const QString& connectionId) const {
    return typeRows(model_->pickableTypesForConnection(connectionId));
}

int AppViewModel::emulateCurrentTypeForHost(const QString& connectionId,
                                            const QString& slotId) const {
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    return model_->currentTypeForConnection(connectionId, target);
}

void AppViewModel::setControllerType(const QString& slotId, int type) {
    model_->setSlotControllerType(slotId, type);
}

void AppViewModel::startDiscovery() { model_->wifi()->startDiscovery(); }

bool AppViewModel::isScanning() const { return model_->wifi()->isScanning(); }

bool AppViewModel::discoveryActive() const { return model_->isDiscoveryActive(); }

void AppViewModel::setPriorityDiscoveryActive(bool active) {
    model_->setPriorityDiscoveryActive(active);
}

void AppViewModel::rescanAll() { model_->rescanAll(); }

// ── Moonlight (GameStream) host surface ──────────────────────────────────────

QVariantList AppViewModel::moonlightHosts() const {
    QVariantList out;
    for (const auto& row : model_->moonlight()->hostRows()) {
        QVariantMap m;
        m[QStringLiteral("id")] = row.id;
        m[QStringLiteral("name")] = row.name;
        m[QStringLiteral("ip")] = row.ip;
        m[QStringLiteral("paired")] = row.paired;
        m[QStringLiteral("discovered")] = row.discovered;
        m[QStringLiteral("phase")] = row.phaseToken;
        m[QStringLiteral("appName")] = row.appName;
        m[QStringLiteral("deviceType")] = row.deviceType;
        // The link-tier cue, vended like every other token so the page never
        // decides a Moonlight host's rank on its own.
        m[QStringLiteral("tier")] =
            tokens::tierToken(reducer::linkTierFor(reducer::ConnectionKind::Moonlight));
        out.append(m);
    }
    return out;
}

bool AppViewModel::moonlightScanning() const { return model_->moonlight()->isScanning(); }

void AppViewModel::startMoonlightDiscovery() { model_->moonlight()->startDiscovery(); }

void AppViewModel::addMoonlightHost(const QString& ip, const QString& name) {
    model_->moonlight()->addManualHost(ip, name);
}

void AppViewModel::pairMoonlightHost(const QString& id, const QString& pin) {
    model_->moonlight()->pairHost(id, pin);
}

void AppViewModel::cancelMoonlightPairing(const QString& id) {
    model_->moonlight()->cancelPairing(id);
}

void AppViewModel::connectMoonlightHost(const QString& id, const QString& appId) {
    model_->moonlight()->connectHost(id, appId);
}

void AppViewModel::disconnectMoonlightHost(const QString& id) {
    model_->moonlight()->disconnectHost(id);
}

void AppViewModel::forgetMoonlightHost(const QString& id) {
    library_.purgeConnection(id);
    playDestinations_.remove(id);
    model_->moonlight()->forgetHost(id);
}

void AppViewModel::refreshMoonlightApps(const QString& id) { model_->moonlight()->refreshApps(id); }

QVariantList AppViewModel::moonlightApps() const {
    return moonlightAppsFor(lastMoonlightAppsHostId_);
}

QVariantList AppViewModel::moonlightAppsFor(const QString& pcId) const {
    QVariantList out;
    if (pcId.isEmpty()) { return out; }
    QList<net::MoonlightApp> apps = library_.moonlightApps(pcId);
    if (apps.isEmpty()) { apps = model_->moonlight()->cachedAppsForHost(pcId); }
    out.reserve(apps.size());
    for (const auto& app : apps) {
        QVariantMap m;
        m[QStringLiteral("id")] = app.id;
        m[QStringLiteral("title")] = app.title;
        m[QStringLiteral("hdrSupported")] = app.hdrSupported;
        out.append(m);
    }
    return out;
}

void AppViewModel::setMoonlightApp(const QString& id, const QString& appId,
                                   const QString& appName) {
    model_->moonlight()->setHostApp(id, appId, appName);
}

int AppViewModel::moonlightDeviceType(const QString& id) const {
    for (const auto& row : model_->moonlight()->hostRows()) {
        if (row.id == id) { return row.deviceType; }
    }
    // 0xFF, never 0: 0 is the wire's CONTROLLER_TYPE_UNKNOWN, and a caller that
    // matched this against the type list would find nothing there.
    return models::kMoonlightDeviceAuto;
}

void AppViewModel::setMoonlightDeviceType(const QString& id, int deviceType) {
    model_->moonlight()->setHostDeviceType(id, deviceType);
}

QString AppViewModel::bindMoonlightSlot(const QString& slotId, const QString& hostId,
                                        int controllerType) {
    // The pad's detected hardware decides the advertised CONTROLLER_ARRIVAL
    // capabilities, so the host is never told about a feature the pad lacks.
    const MoonlightPadFacts pad = moonlightPadFactsOf(slotById(slotId));
    return tokens::moonlightBindOutcomeToken(
        model_->moonlight()->bindSlot(slotId, hostId, controllerType, pad.rumble, pad.motion,
                                      pad.touchpad, pad.battery, pad.lightbar));
}

void AppViewModel::unbindMoonlightSlot(const QString& slotId) {
    model_->moonlight()->unbindSlot(slotId);
}

QString AppViewModel::moonlightBoundHostFor(const QString& slotId) const {
    return model_->moonlight()->boundHostFor(slotId);
}

bool AppViewModel::isMoonlightHost(const QString& connectionId) const {
    if (connectionId.isEmpty()) { return false; }
    for (const auto& row : model_->moonlight()->hostRows()) {
        if (row.id == connectionId) { return true; }
    }
    return false;
}

void AppViewModel::probeMoonlightHost(const QString& id) { model_->moonlight()->probeHost(id); }

QString AppViewModel::moonlightSessionState(const QString& id, const QString& slotId) const {
    return tokens::moonlightSessionToken(
        moonlight::sessionUiState(model_->moonlight()->sessionUiInputs(id, slotId)));
}

bool AppViewModel::moonlightSessionBlocksApply(const QString& id, const QString& slotId) const {
    return moonlight::sessionUiBlocksApply(
        moonlight::sessionUiState(model_->moonlight()->sessionUiInputs(id, slotId)));
}

bool AppViewModel::moonlightSessionIsProblem(const QString& id, const QString& slotId) const {
    return moonlight::sessionUiIsProblem(
        moonlight::sessionUiState(model_->moonlight()->sessionUiInputs(id, slotId)));
}

QString AppViewModel::moonlightTrust(const QString& id) const {
    return tokens::moonlightTrustToken(
        moonlight::trustFor(model_->moonlight()->sessionUiInputs(id, QString())));
}

QString AppViewModel::moonlightPairingPin() const { return net::generateMoonlightPin(); }

int AppViewModel::moonlightBoundSlotCount(const QString& id) const {
    return model_->moonlight()->boundSlotCount(id);
}

int AppViewModel::moonlightMaxControllers() const { return static_cast<int>(moonlight::kMaxPads); }

QString AppViewModel::moonlightRunningAppName(const QString& id) const {
    return model_->moonlight()->runningAppName(id);
}

QString AppViewModel::moonlightRefusalMessage(const QString& id) const {
    return model_->moonlight()->refusalMessage(id);
}

void AppViewModel::quitMoonlightApp(const QString& id) { model_->moonlight()->cancelHostApp(id); }

QVariantList AppViewModel::moonlightTypeOptions() const {
    const std::pair<int, const char*> options[] = {
        {models::kMoonlightDeviceAuto, "auto"},
        {models::kMoonlightDeviceXbox, "xbox"},
        {models::kMoonlightDevicePlayStation, "playstation"},
        {models::kMoonlightDeviceNintendo, "nintendo"},
    };
    QVariantList out;
    for (const auto& [type, token] : options) {
        QVariantMap m;
        m[QStringLiteral("type")] = type;
        m[QStringLiteral("token")] = QString::fromLatin1(token);
        out.append(m);
    }
    return out;
}

int AppViewModel::moonlightResolvedAutoType(const QString& slotId) const {
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    const models::ControllerSlot* slot = slotById(target);
    const bool hasMotion = slot != nullptr && slot->capabilities.hasMotion;
    return moonlight::resolveAutoArrivalType(hasMotion) == moonlight::kPadTypePlayStation
               ? models::kMoonlightDevicePlayStation
               : models::kMoonlightDeviceXbox;
}

int AppViewModel::moonlightBindingType(const QString& slotId) const {
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    const auto stored = model_->moonlight()->binding(target);
    return stored.has_value() ? stored->controllerType : models::kMoonlightDeviceAuto;
}

QString AppViewModel::applyMoonlightBinding(const QString& slotId, const QString& hostId,
                                            int type) {
    // A slot can only drive one destination, and the two paths keep separate
    // tables, so leaving the satellite side is part of arriving here.
    model_->hub()->unbind(slotId);

    models::MoonlightBinding binding;
    binding.slotId = slotId;
    binding.hostId = hostId;
    binding.controllerType = type;
    if (const auto* slot = slotById(slotId)) { binding.padIdentity = slot->padIdentity; }
    model_->moonlight()->rememberBinding(binding);
    return bindMoonlightSlot(slotId, hostId, type);
}

void AppViewModel::reattachMoonlightBindings() {
    auto* moon = model_->moonlight();
    const auto standing = moon->bindings();
    if (standing.isEmpty()) { return; }
    QList<moonlight::PresentPadQt> present;
    QSet<QString> driving;
    for (const auto& slot : model_->state().slotList) {
        present.append({slot.id, slot.padIdentity, slot.bindable});
        if (!moon->boundHostFor(slot.id).isEmpty()) { driving.insert(slot.id); }
    }
    // A binding whose pad is not plugged in is left waiting for it, which is what a
    // binding does. Whatever a bind answers is already logged by the manager, and there
    // is nobody to tell: this runs off a device arriving, not off a button.
    for (const auto& item : moonlight::bindingsToReattach(standing, present, driving)) {
        models::MoonlightBinding binding = item.binding;
        if (binding.slotId != item.slotId || binding.padIdentity != item.identity) {
            moon->forgetBinding(binding.slotId);
            binding.slotId = item.slotId;
            binding.padIdentity = item.identity;
            moon->rememberBinding(binding);
        }
        bindMoonlightSlot(binding.slotId, binding.hostId, binding.controllerType);
    }
}

QVariantList AppViewModel::discoveredServers() const {
    // The one-spot rule: a satellite that has a persisted pairing (sharedKey or
    // remembered row) renders in Paired, so FOUND keeps unpaired PCs even while
    // a pairing attempt holds an in-memory WifiConnection (D-96 pairing continuity).
    QSet<QString> rowIds;
    for (const auto& row : model_->connections()->connections().value()) {
        const QString id = QString::fromStdString(row.id);
        if (model_->wifi()->hasPersistedPairing(id)) { rowIds.insert(id); }
    }
    QVariantList out;
    for (const auto& s :
         reducer::serversVisibleInFound(model_->wifi()->discoveredServers(), rowIds)) {
        QVariantMap m;
        m[QStringLiteral("name")] = s.name;
        m[QStringLiteral("ip")] = s.ip;
        m[QStringLiteral("udpPort")] = s.udpPort;
        m[QStringLiteral("pairPort")] = s.pairPort;
        m[QStringLiteral("httpPort")] = s.httpPort;
        m[QStringLiteral("machineId")] = s.machineId;
        m[QStringLiteral("source")] = discoverySourceLabel(s.source);
        m[QStringLiteral("id")] = s.id();
        m[QStringLiteral("tier")] =
            tokens::tierToken(reducer::linkTierFor(reducer::ConnectionKind::Satellite));
        out.append(m);
    }
    return out;
}

void AppViewModel::connectByServerId(const QString& serverId) {
    for (const auto& s : model_->wifi()->discoveredServers()) {
        if (s.id() == serverId) {
            model_->wifi()->connectTo(s);
            return;
        }
    }
}

void AppViewModel::reconnectConnection(const QString& connectionId) {
    model_->connections()->reconnectConnection(connectionId);
}

void AppViewModel::disconnectConnection(const QString& connectionId) {
    model_->connections()->disconnectConnection(connectionId);
}

void AppViewModel::forgetConnection(const QString& connectionId) {
    library_.purgeConnection(connectionId);
    playDestinations_.remove(connectionId);
    model_->connections()->forgetConnection(connectionId);
}

void AppViewModel::pairByServerId(const QString& serverId, const QString& pin) {
    if (const auto target = model_->wifi()->resolveServerTarget(serverId)) {
        model_->wifi()->pairWithPin(*target, pin);
    }
}

bool AppViewModel::isPairingInFlight(const QString& serverId) const {
    return model_->wifi()->isPairingInFlight(serverId);
}

void AppViewModel::clearPairingTarget() { model_->clearPairingTarget(); }

// ── Reverse (host-initiated) pairing ─────────────────────────────────────────

QString AppViewModel::reversePairingPhase() const {
    return reversePairingPhaseToken(model_->wifi()->reversePairingPhase());
}

QString AppViewModel::reversePairingPin() const { return model_->wifi()->reversePairingPin(); }

QString AppViewModel::reversePairingServerName() const {
    return model_->wifi()->reversePairingServerName();
}

QString AppViewModel::reversePairingServerId() const {
    return model_->wifi()->reversePairingServerId();
}

int AppViewModel::reversePairingRemainingSec() const {
    return model_->wifi()->reversePairingRemainingSec();
}

int AppViewModel::reversePairingRetryAfterSec() const {
    return model_->wifi()->reversePairingRetryAfterSec();
}

void AppViewModel::requestReversePairing(const QString& serverId) {
    if (const auto target = model_->wifi()->resolveServerTarget(serverId)) {
        model_->wifi()->requestReversePairing(*target);
    }
}

void AppViewModel::cancelReversePairing() { model_->wifi()->cancelReversePairing(); }

void AppViewModel::abandonPairing(const QString& serverId) {
    model_->wifi()->abandonPairing(serverId);
}

// ── Settings: appearance + diagnostics ──────────────────────────────────────

int AppViewModel::themeMode() const { return themeModeToInt(model_->themeStore()->mode()); }

void AppViewModel::setThemeMode(int mode) {
    const source::ThemeMode next = themeModeFromInt(mode);
    // The ThemeController subscribes to this store and swaps the active palette,
    // so the palette is already current by the time the sink below runs. setMode
    // is distinct-until-changed and themeSub_ re-emits, so no emit here.
    model_->themeStore()->setMode(next);
    if (themeAppliedSink_) { themeAppliedSink_(ui::activeAppearance() == ui::Appearance::Dark); }
}

bool AppViewModel::crashReportingEnabled() const { return model_->crashStore()->enabled(); }

void AppViewModel::setCrashReportingEnabled(bool enabled) {
    model_->crashStore()->setEnabled(enabled);
}

bool AppViewModel::runInBackground() const { return model_->backgroundStore()->runInBackground(); }

void AppViewModel::setRunInBackground(bool enabled) {
    model_->backgroundStore()->setRunInBackground(enabled);
}

bool AppViewModel::trayAvailable() const { return model_->background()->trayAvailable(); }

bool AppViewModel::startWithWindows() const { return startWithWindows_; }

bool AppViewModel::startWithWindowsBlocked() const { return startWithWindowsBlocked_; }

void AppViewModel::setStartWithWindows(bool enabled) {
    if (auto* gateway = model_->startupGateway()) { gateway->setEnabled(enabled); }
    refreshStartWithWindows();
}

void AppViewModel::refreshStartWithWindows() {
    bool nextEnabled = false;
    bool nextBlocked = false;
    if (auto* gateway = model_->startupGateway()) {
        const auto st = gateway->status();
        nextEnabled = st == source::StartupStatus::Enabled;
        nextBlocked = st == source::StartupStatus::BlockedByWindows;
    }
    if (nextEnabled == startWithWindows_ && nextBlocked == startWithWindowsBlocked_) { return; }
    startWithWindows_ = nextEnabled;
    startWithWindowsBlocked_ = nextBlocked;
    emit startWithWindowsChanged();
}

namespace {

QVariantMap deepLinkToVariantMap(const QString& rawUrl) {
    const auto parsed = net::parseDishDeepLink(rawUrl.toStdString());
    if (!parsed.has_value()) { return {}; }
    QVariantMap out;
    switch (parsed->target) {
    case net::DeepLinkTarget::Home:
        out[QStringLiteral("target")] = QStringLiteral("home");
        break;
    case net::DeepLinkTarget::BindingDetail:
        out[QStringLiteral("target")] = QStringLiteral("binding");
        break;
    case net::DeepLinkTarget::Controllers:
        out[QStringLiteral("target")] = QStringLiteral("controllers");
        break;
    case net::DeepLinkTarget::ControllerDetail:
        out[QStringLiteral("target")] = QStringLiteral("controller");
        break;
    case net::DeepLinkTarget::Connections:
        out[QStringLiteral("target")] = QStringLiteral("connections");
        break;
    case net::DeepLinkTarget::PcDetail:
        out[QStringLiteral("target")] = QStringLiteral("pc");
        break;
    case net::DeepLinkTarget::Settings:
        out[QStringLiteral("target")] = QStringLiteral("settings");
        break;
    case net::DeepLinkTarget::Diagnostics:
        out[QStringLiteral("target")] = QStringLiteral("diagnostics");
        break;
    case net::DeepLinkTarget::Setup:
        out[QStringLiteral("target")] = QStringLiteral("setup");
        break;
    case net::DeepLinkTarget::Scan:
        out[QStringLiteral("target")] = QStringLiteral("scan");
        break;
    case net::DeepLinkTarget::CustomConnection:
        out[QStringLiteral("target")] = QStringLiteral("customConnection");
        break;
    case net::DeepLinkTarget::PairRelay:
        out[QStringLiteral("target")] = QStringLiteral("pairRelay");
        break;
    }
    out[QStringLiteral("id")] = QString::fromStdString(parsed->id);
    out[QStringLiteral("transport")] = QString::fromStdString(parsed->transport);
    out[QStringLiteral("address")] = QString::fromStdString(parsed->address);
    out[QStringLiteral("name")] = QString::fromStdString(parsed->name);
    out[QStringLiteral("udpPort")] = parsed->udpPort;
    out[QStringLiteral("code")] = QString::fromStdString(parsed->code);
    out[QStringLiteral("host")] = QString::fromStdString(parsed->host);
    return out;
}

QString controllerActionToken(reducer::ControllerContextAction action) {
    switch (action) {
    case reducer::ControllerContextAction::Open:
        return QStringLiteral("open");
    case reducer::ControllerContextAction::SwitchToDirect:
        return QStringLiteral("switchToDirect");
    case reducer::ControllerContextAction::Bind:
        return QStringLiteral("bind");
    case reducer::ControllerContextAction::OpenBinding:
        return QStringLiteral("openBinding");
    case reducer::ControllerContextAction::Unbind:
        return QStringLiteral("unbind");
    }
    return {};
}

QString bindingActionToken(reducer::BindingContextAction action) {
    switch (action) {
    case reducer::BindingContextAction::Open:
        return QStringLiteral("open");
    case reducer::BindingContextAction::Pair:
        return QStringLiteral("pair");
    case reducer::BindingContextAction::Reconnect:
        return QStringLiteral("reconnect");
    case reducer::BindingContextAction::SwitchToDirect:
        return QStringLiteral("switchToDirect");
    case reducer::BindingContextAction::Allow:
        return QStringLiteral("allow");
    case reducer::BindingContextAction::SeeWhy:
        return QStringLiteral("seeWhy");
    case reducer::BindingContextAction::SeeAll:
        return QStringLiteral("seeAll");
    case reducer::BindingContextAction::BindElsewhere:
        return QStringLiteral("bindElsewhere");
    case reducer::BindingContextAction::TryAgain:
        return QStringLiteral("tryAgain");
    case reducer::BindingContextAction::EditBinding:
        return QStringLiteral("editBinding");
    case reducer::BindingContextAction::Unbind:
        return QStringLiteral("unbind");
    }
    return {};
}

reducer::BindingMenuFix bindingFixFromToken(const QString& token) {
    if (token == QLatin1String("pair")) { return reducer::BindingMenuFix::Pair; }
    if (token == QLatin1String("reconnect")) { return reducer::BindingMenuFix::Reconnect; }
    if (token == QLatin1String("switch") || token == QLatin1String("switchToDirect")) {
        return reducer::BindingMenuFix::SwitchToDirect;
    }
    if (token == QLatin1String("allow")) { return reducer::BindingMenuFix::Allow; }
    if (token == QLatin1String("seeWhy")) { return reducer::BindingMenuFix::SeeWhy; }
    if (token == QLatin1String("seeAll")) { return reducer::BindingMenuFix::SeeAll; }
    if (token == QLatin1String("bindElsewhere")) { return reducer::BindingMenuFix::BindElsewhere; }
    if (token == QLatin1String("tryAgain")) { return reducer::BindingMenuFix::TryAgain; }
    return reducer::BindingMenuFix::None;
}

QString pcActionToken(reducer::PcContextAction action) {
    switch (action) {
    case reducer::PcContextAction::Open:
        return QStringLiteral("open");
    case reducer::PcContextAction::Connect:
        return QStringLiteral("connect");
    case reducer::PcContextAction::Disconnect:
        return QStringLiteral("disconnect");
    case reducer::PcContextAction::Cancel:
        return QStringLiteral("cancel");
    case reducer::PcContextAction::Retry:
        return QStringLiteral("retry");
    case reducer::PcContextAction::Pair:
        return QStringLiteral("pair");
    case reducer::PcContextAction::PairAgain:
        return QStringLiteral("pairAgain");
    case reducer::PcContextAction::Forget:
        return QStringLiteral("forget");
    }
    return {};
}

} // namespace

void AppViewModel::setInitialDeepLink(const QString& deepLink) {
    pendingDeepLink_ = deepLinkToVariantMap(deepLink);
}

void AppViewModel::handleActivation(const QString& deepLink) {
    emit showWindowRequested();
    const QVariantMap route = deepLinkToVariantMap(deepLink);
    if (!route.isEmpty()) { emit deepLinkRequested(route); }
}

QVariantMap AppViewModel::takePendingDeepLink() {
    QVariantMap out = pendingDeepLink_;
    pendingDeepLink_.clear();
    return out;
}

QVariantMap AppViewModel::restoredWindowGeometry() const {
    const source::WindowGeometry saved = uiPrefs_.windowGeometry();
    std::vector<ui::ScreenWorkArea> screens;
    ui::ScreenWorkArea primary{};
    if (qobject_cast<QGuiApplication*>(QCoreApplication::instance()) != nullptr) {
        const auto qtScreens = QGuiApplication::screens();
        screens.reserve(static_cast<std::size_t>(qtScreens.size()));
        for (const QScreen* s : qtScreens) {
            if (s == nullptr) { continue; }
            const QRect avail = s->availableGeometry();
            screens.push_back(
                ui::ScreenWorkArea{avail.x(), avail.y(), avail.width(), avail.height()});
        }
        if (const QScreen* prim = QGuiApplication::primaryScreen()) {
            const QRect avail = prim->availableGeometry();
            primary = ui::ScreenWorkArea{avail.x(), avail.y(), avail.width(), avail.height()};
        }
    }
    const ui::WindowRect savedRect =
        saved.valid ? ui::WindowRect{saved.x, saved.y, saved.width, saved.height}
                    : ui::WindowRect{};
    const ui::WindowRect clamped = ui::clampRestoredWindowRect(savedRect, screens, primary);
    QVariantMap out;
    out[QStringLiteral("hasSaved")] = saved.valid;
    out[QStringLiteral("x")] = clamped.x;
    out[QStringLiteral("y")] = clamped.y;
    out[QStringLiteral("width")] = clamped.width;
    out[QStringLiteral("height")] = clamped.height;
    out[QStringLiteral("maximized")] = saved.valid && saved.maximized;
    return out;
}

void AppViewModel::saveWindowGeometry(int x, int y, int width, int height, bool maximized) {
    if (width <= 0 || height <= 0) { return; }
    uiPrefs_.setWindowGeometry(source::WindowGeometry{true, x, y, width, height, maximized});
}

QVariantMap AppViewModel::restoredPlayWindowGeometry(int hostX, int hostY, int hostW,
                                                     int hostH) const {
    const source::WindowGeometry saved = uiPrefs_.playWindowGeometry();
    std::vector<dish::screen::PlayScreenWorkArea> screens;
    dish::screen::PlayScreenWorkArea hostWork{};
    if (qobject_cast<QGuiApplication*>(QCoreApplication::instance()) != nullptr) {
        const QPoint hostCenter(hostX + (hostW / 2), hostY + (hostH / 2));
        const auto qtScreens = QGuiApplication::screens();
        screens.reserve(static_cast<std::size_t>(qtScreens.size()));
        for (const QScreen* s : qtScreens) {
            if (s == nullptr) { continue; }
            const QRect avail = s->availableGeometry();
            const dish::screen::PlayScreenWorkArea area{avail.x(), avail.y(), avail.width(),
                                                        avail.height()};
            screens.push_back(area);
            if (!hostWork.valid() && hostW > 0 && hostH > 0 && s->geometry().contains(hostCenter)) {
                hostWork = area;
            }
        }
        if (!hostWork.valid()) {
            if (const QScreen* prim = QGuiApplication::primaryScreen(); prim != nullptr) {
                const QRect avail = prim->availableGeometry();
                hostWork = dish::screen::PlayScreenWorkArea{avail.x(), avail.y(), avail.width(),
                                                            avail.height()};
            }
        }
    }
    const dish::screen::PlayWindowRect savedRect =
        saved.valid ? dish::screen::PlayWindowRect{saved.x, saved.y, saved.width, saved.height}
                    : dish::screen::PlayWindowRect{};
    const dish::screen::PlayWindowRect clamped =
        dish::screen::clampPlayWindowRect(savedRect, screens, hostWork);
    QVariantMap out;
    out[QStringLiteral("hasSaved")] = saved.valid;
    out[QStringLiteral("x")] = clamped.x;
    out[QStringLiteral("y")] = clamped.y;
    out[QStringLiteral("width")] = clamped.width;
    out[QStringLiteral("height")] = clamped.height;
    return out;
}

void AppViewModel::savePlayWindowGeometry(int x, int y, int width, int height) {
    if (width <= 0 || height <= 0) { return; }
    uiPrefs_.setPlayWindowGeometry(source::WindowGeometry{true, x, y, width, height, false});
}

bool AppViewModel::playWindowOpen() const {
    if (moonlightPlayOpen_) { return true; }
    const auto* media = model_->mediaSupervisor();
    return media != nullptr && media->playWindowOpen();
}

bool AppViewModel::hasActiveScreenOrSound() const {
    return model_->hasActiveScreenOrSound() || moonlightPlayOpen_;
}

bool AppViewModel::playTelemetryHudEnabled() const { return uiPrefs_.playTelemetryHudEnabled(); }

void AppViewModel::setPlayTelemetryHudEnabled(bool enabled) {
    setTelemetryHudMode(enabled ? QStringLiteral("full") : QStringLiteral("off"));
}

QString AppViewModel::telemetryHudMode() const { return uiPrefs_.telemetryHudMode(); }

void AppViewModel::setTelemetryHudMode(const QString& mode) {
    const QString prev = uiPrefs_.telemetryHudMode();
    const bool prevEnabled = uiPrefs_.playTelemetryHudEnabled();
    uiPrefs_.setTelemetryHudMode(mode);
    if (uiPrefs_.telemetryHudMode() != prev) { emit telemetryHudModeChanged(); }
    if (uiPrefs_.playTelemetryHudEnabled() != prevEnabled) {
        emit playTelemetryHudEnabledChanged();
    }
    emit screenStateChanged();
}

QString AppViewModel::layoutPreference() const { return uiPrefs_.layoutPreference(); }

void AppViewModel::setLayoutPreference(const QString& pref) {
    const QString prev = uiPrefs_.layoutPreference();
    uiPrefs_.setLayoutPreference(pref);
    gamepadNav_.setLayoutPreference(uiPrefs_.layoutPreference());
    refreshHandheldDetection();
    if (uiPrefs_.layoutPreference() != prev) { emit layoutPreferenceChanged(); }
}

bool AppViewModel::handheldMode() const { return gamepadNav_.handheldMode(); }

void AppViewModel::setForceHandheld(bool force) {
    if (forceHandheld_ == force) { return; }
    forceHandheld_ = force;
    refreshHandheldDetection();
}

void AppViewModel::refreshHandheldDetection() {
    reducer::HandheldDetectionInputs in{};
    in.userPreference = reducer::parseLayoutPreference(uiPrefs_.layoutPreference().toStdString());
    in.cliForceHandheld = forceHandheld_;
    in.dmiProductName = model_->machine().model.toStdString();
    for (const auto& s : model_->state().slotList) {
        if (reducer::isHostBuiltInPad(s.vendorId, s.productId)) {
            in.hasBuiltInPad = true;
            gamepadNav_.setActiveControllerIdentity(s.vendorId, s.productId);
            break;
        }
    }
    if (!in.hasBuiltInPad && !model_->state().slotList.isEmpty()) {
        const auto& first = model_->state().slotList.first();
        gamepadNav_.setActiveControllerIdentity(first.vendorId, first.productId);
    }
    if (const auto* screen = QGuiApplication::primaryScreen(); screen != nullptr) {
        const QSize px = screen->size();
        const qreal dpr = screen->devicePixelRatio();
        in.primaryScreenWidthPx = static_cast<int>(px.width() * dpr);
        in.primaryScreenHeightPx = static_cast<int>(px.height() * dpr);
        const QSizeF physMm = screen->physicalSize();
        if (physMm.width() > 10.0 && physMm.height() > 10.0) {
            const double diagMm =
                std::sqrt(physMm.width() * physMm.width() + physMm.height() * physMm.height());
            in.primaryScreenDiagonalInches = diagMm / 25.4;
        }
    }
    in.primaryIsInternalPanel = source::screen::probePrimaryDisplayIsInternalPanel();
    gamepadNav_.updateDetection(in);
    syncInputOwnership();
}

void AppViewModel::syncInputOwnership() {
    dish::reducer::GamepadOwnershipInputs in{};
    in.handheldMode = handheldMode();
    in.mainWindowFocused = windowVisible_;
    in.playSurfaceOpen = playWindowOpen();
    in.playChromeInteractive = playChromeInteractive_ || playUi_.chromeInteractive();
    in.playDesktopInputMode = (sessionInputMode_ == dish::screen::SessionInputMode::Desktop);
    in.hasLiveSatelliteBinding = (streamingSlotCount_ > 0);
    in.onInputDiagnosticsOrRemap =
        captureMode_.isCapturing() ||
        (diagnosticsSession_ != nullptr && diagnosticsSession_->isInspecting());

    QStringList slotIds;
    const auto& slotList = model_->state().slotList;
    slotIds.reserve(slotList.size());
    for (const auto& s : slotList) { slotIds.append(s.id); }
    inputOwnership_.updateContext(in, slotIds, virtualMouseSwapSticks_);
}

QString AppViewModel::clipboardSyncMode() const { return uiPrefs_.clipboardSyncMode(); }

void AppViewModel::setClipboardSyncMode(const QString& mode) {
    const QString prev = uiPrefs_.clipboardSyncMode();
    uiPrefs_.setClipboardSyncMode(mode);
    if (uiPrefs_.clipboardSyncMode() != prev) { emit clipboardSyncModeChanged(); }
}

QString AppViewModel::sessionInputMode() const {
    const std::string_view token = dish::screen::sessionInputModeName(sessionInputMode_);
    return QString::fromLatin1(token.data(), static_cast<qsizetype>(token.size()));
}

void AppViewModel::setSessionInputMode(const QString& mode) {
    const auto next = dish::screen::parseSessionInputMode(mode.toStdString());
    if (sessionInputMode_ == next) { return; }
    sessionInputMode_ = next;
    if (next == dish::screen::SessionInputMode::Desktop && pointerLocked_) {
        pointerLocked_ = false;
        emit pointerLockedChanged();
    }
    // Notify active Satellite host over Protocol 7 UDP 0x0020 (MSG_SESSION_MODE).
    if (const auto* ms = model_->multiStream(); ms != nullptr) {
        const auto snap = ms->playWindowView();
        if (snap.open && !snap.pcId.isEmpty()) {
            if (auto* conn = model_->wifi()->get(snap.pcId);
                conn != nullptr && conn->client() != nullptr) {
                proto7::SessionModeMessage msg{};
                msg.mode = next == dish::screen::SessionInputMode::Game
                               ? proto7::SessionModeWire::Game
                               : proto7::SessionModeWire::Desktop;
                msg.reason = proto7::SessionModeReason::UserOverride;
                conn->client()->sendSessionMode(msg);
            }
        }
    }
    emit sessionInputModeChanged();
    syncInputOwnership();
    emit screenStateChanged();
}

void AppViewModel::toggleSessionInputMode() {
    setSessionInputMode(sessionInputMode_ == dish::screen::SessionInputMode::Game
                            ? QStringLiteral("desktop")
                            : QStringLiteral("game"));
}

void AppViewModel::setPointerLocked(bool locked) {
    if (pointerLocked_ == locked) { return; }
    pointerLocked_ = locked;
    emit pointerLockedChanged();
    emit screenStateChanged();
}

void AppViewModel::setPlayChromeInteractive(bool interactive) {
    if (playChromeInteractive_ == interactive) { return; }
    playChromeInteractive_ = interactive;
    if (interactive) { inputOwnership_.resetVirtualMouse(); }
    syncInputOwnership();
    emit playChromeInteractiveChanged();
}

void AppViewModel::setVirtualMouseSwapSticks(bool swapped) {
    if (virtualMouseSwapSticks_ == swapped) { return; }
    virtualMouseSwapSticks_ = swapped;
    syncInputOwnership();
    emit virtualMouseSwapSticksChanged();
}

void AppViewModel::setArtworkCache(std::shared_ptr<repository::IOfflineAppLibraryStore> cache) {
    library_.setOfflineStore(std::move(cache));
}

void AppViewModel::undoAutoBind() { model_->undoAutoBoundControllers(); }

void AppViewModel::sendSpecialKey(const QString& token) { remoteInput_.sendSpecialKey(token); }

void AppViewModel::sendVirtualKeyboardText(const QString& text) {
    remoteInput_.sendVirtualKeyboardText(text);
}

void AppViewModel::sendDesktopPointerAbs(double normX, double normY, int buttons, int wheelV,
                                         int wheelH, bool hasMove, bool hasButtons,
                                         bool hasScroll) {
    remoteInput_.sendDesktopPointerAbs(normX, normY, buttons, wheelV, wheelH, hasMove, hasButtons,
                                       hasScroll);
}

void AppViewModel::syncClipboardNow() {
    const QClipboard* cb = QGuiApplication::clipboard();
    if (cb == nullptr) { return; }
    remoteInput_.sendClipboardText(cb->text());
}

QVariantList AppViewModel::allAppsForPc(const QString& pcId) const {
    if (pcId.isEmpty()) { return {}; }
    const QVariantMap lib =
        appLibraryView(pcId, QString(), QStringLiteral("all"), QStringLiteral("default"));
    QVariantList out = lib.value(QStringLiteral("pinnedTop")).toList();
    out.append(lib.value(QStringLiteral("posters")).toList());
    return out;
}

QString AppViewModel::macAddressForPc(const QString& pcId) const {
    return model_->powerBridge() != nullptr ? model_->powerBridge()->macAddressForPc(pcId)
                                            : QString();
}

bool AppViewModel::canWakePc(const QString& pcId) const {
    return model_->powerBridge() != nullptr && model_->powerBridge()->canWakePc(pcId);
}

bool AppViewModel::wakePc(const QString& pcId) {
    return model_->powerBridge() != nullptr && model_->powerBridge()->wakePc(pcId);
}

void AppViewModel::putPcToSleep(const QString& pcId) {
    if (model_->powerBridge() == nullptr) { return; }
    QPointer<AppViewModel> self(this);
    model_->powerBridge()->putPcToSleep(pcId, [self](bool ok) {
        if (self == nullptr || ok) { return; }
        emit self->errorMessage(tr("Could not put the PC to sleep."));
    });
}

dish::screen::HostStreamCapabilities AppViewModel::hostCapabilitiesFor(const QString& pcId) const {
    dish::screen::HostStreamCapabilities caps{};
    const bool client444 = source::screen::ScreenVideoDecoder::supportsYuv444();
    if (pcId.isEmpty()) {
        caps.supportsChroma444 = client444;
        return caps;
    }
    if (isMoonlightHost(pcId)) {
        caps.isMoonlight = true;
        if (const auto info = model_->moonlight()->rememberedHostInfo(pcId); info.has_value()) {
            caps.supportsVirtualDisplay = info->supportsVirtualDisplay;
            caps.supportsAv1 = (info->codecModeSupport &
                                (moonlight::kCodecMaskAv1 | moonlight::kCodecMaskAv1Main10)) != 0U;
            caps.supportsHevc =
                (info->codecModeSupport == 0U) ||
                ((info->codecModeSupport &
                  (moonlight::kCodecMaskHevc | moonlight::kCodecMaskHevcMain10)) != 0U);
            caps.supportsHdr = (info->codecModeSupport == 0U) ||
                               ((info->codecModeSupport & (moonlight::kCodecMaskHevcMain10 |
                                                           moonlight::kCodecMaskAv1Main10)) != 0U);
            caps.supportsChroma444 =
                client444 &&
                ((info->codecModeSupport &
                  (moonlight::kCodecMaskHevc444 | moonlight::kCodecMaskHevc444_10 |
                   moonlight::kCodecMaskAv1_444 | moonlight::kCodecMaskAv1_444_10)) != 0U);
        }
        return caps;
    }
    if (const auto* conn = model_->wifi()->get(pcId); conn != nullptr) {
        const auto& scr = conn->hostScreenCapabilities();
        caps.supportsHdr = !scr.hasStrategyMetadata || scr.hdr10Supported;
        caps.supportsVirtualDisplay =
            !scr.hasStrategyMetadata ||
            (scr.virtualDisplayDriver.has_value() && scr.virtualDisplayDriver->installed);
        if (!scr.codecs.isEmpty()) {
            caps.supportsAv1 = scr.codecs.contains(QLatin1String("av1"));
            caps.supportsHevc = scr.codecs.contains(QLatin1String("hevc"));
            caps.supportsPyroWave = scr.pyrowave || scr.codecs.contains(QLatin1String("pyrowave"));
        } else if (scr.hasD103Capabilities) {
            caps.supportsPyroWave = scr.pyrowave;
        }
        caps.supportsChroma444 = client444 && scr.chroma444;
        caps.virtualDisplayMaxWidth = scr.virtualDisplayMaxWidth;
        caps.virtualDisplayMaxHeight = scr.virtualDisplayMaxHeight;
        caps.virtualDisplayMaxRefreshHz = scr.virtualDisplayMaxRefreshHz;
        caps.physicalMaxRefreshHz = scr.physicalMaxRefreshHz;
        if (scr.hasLiveReconfigureField) {
            caps.liveReconfigureSupported = scr.liveReconfigureSupported;
        }
        if (scr.maxAudioChannels > 0) {
            caps.maxAudioChannels = dish::screen::clampAudioChannelCount(scr.maxAudioChannels);
        }
    }
    return caps;
}

dish::screen::ResolvedStreamSettings
AppViewModel::resolveStreamSettingsFor(const QString& pcId, const QString& appId,
                                       const dish::screen::DisplayProbeInfo& display,
                                       bool includeLiveOverrides) const {
    return avSettings_.resolveFor(pcId, appId, display, hostCapabilitiesFor(pcId),
                                  includeLiveOverrides);
}

net::MoonlightStreamOptions AppViewModel::buildMoonlightStreamOptions(
    const QString& pcId, const dish::screen::ResolvedStreamSettings& resolved) const {
    net::MoonlightStreamOptions opts{};
    opts.decodeMedia = true;
    opts.width = resolved.effectiveWidth;
    opts.height = resolved.effectiveHeight;
    opts.fps = resolved.effectiveFps;
    opts.refreshRateX100 = resolved.effectiveRefreshRateX100;
    opts.bitrateKbps = resolved.effectiveMoonlightBitrateKbps;
    opts.audioChannels = resolved.effectiveAudioChannels;
    opts.hdr10 = resolved.effectiveHdr10;
    opts.chroma444 = (resolved.effectiveChroma == "444");
    opts.preferredCodec = resolved.codec;
    if (resolved.displayStrategy == "physical") {
        opts.virtualDisplay = false;
    } else if (resolved.displayStrategy == "virtual") {
        opts.virtualDisplay = true;
    } else {
        const auto info = model_->moonlight()->rememberedHostInfo(pcId);
        opts.virtualDisplay = info.has_value() && info->supportsVirtualDisplay;
    }
    return opts;
}

QString AppViewModel::autoDisplaySummary() const { return avSettings_.autoDisplaySummary(); }

void AppViewModel::refreshDisplayProbe() {
    void* hwnd = model_->mediaSupervisor() != nullptr
                     ? model_->mediaSupervisor()->targetPlayWindow()
                     : nullptr;
    if (avSettings_.refreshDisplayProbe(hwnd)) {
        emit displayProbeChanged();
        emit streamSettingsChanged();
    }
}

QVariantMap AppViewModel::globalStreamSettings() const {
    dish::screen::HostStreamCapabilities defaultCaps{};
    defaultCaps.supportsChroma444 = source::screen::ScreenVideoDecoder::supportsYuv444();
    return globalSettingsToVariantMap(avSettings_.globalSettings(defaultCaps));
}

void AppViewModel::saveGlobalStreamSettings(const QVariantMap& values) {
    avSettings_.saveGlobalSettings(overridesFromVariantMap(values));
    emit streamSettingsChanged();
    emit screenStateChanged();
}

void AppViewModel::resetGlobalStreamSettings() {
    avSettings_.resetGlobalSettings();
    emit streamSettingsChanged();
    emit screenStateChanged();
}

QVariantMap AppViewModel::perPcStreamSettings(const QString& pcId) const {
    return perPcSettingsToVariantMap(avSettings_.perPcSettings(pcId, hostCapabilitiesFor(pcId)));
}

void AppViewModel::savePerPcStreamSettings(const QString& pcId, const QVariantMap& values) {
    if (pcId.isEmpty()) { return; }
    avSettings_.savePerPcSettings(pcId, overridesFromVariantMap(values));
    emit streamQuickSettingsChanged(pcId);
    emit streamSettingsChanged();
    emit screenStateChanged();
}

void AppViewModel::resetPerPcStreamSettings(const QString& pcId) {
    if (pcId.isEmpty()) { return; }
    avSettings_.resetPerPcSettings(pcId);
    emit streamQuickSettingsChanged(pcId);
    emit streamSettingsChanged();
    emit screenStateChanged();
}

QVariantMap AppViewModel::perGameStreamSettings(const QString& pcId, const QString& appId) const {
    return perGameSettingsToVariantMap(
        avSettings_.perGameSettings(pcId, appId, hostCapabilitiesFor(pcId)));
}

void AppViewModel::savePerGameStreamSettings(const QString& pcId, const QString& appId,
                                             const QVariantMap& values) {
    if (pcId.isEmpty() || appId.isEmpty()) { return; }
    avSettings_.savePerGameSettings(pcId, appId, overridesFromVariantMap(values));
    emit streamSettingsChanged();
    emit appLibraryChanged(pcId);
    emit screenStateChanged();
}

void AppViewModel::resetPerGameStreamSettings(const QString& pcId, const QString& appId) {
    if (pcId.isEmpty() || appId.isEmpty()) { return; }
    avSettings_.resetPerGameSettings(pcId, appId);
    emit streamSettingsChanged();
    emit appLibraryChanged(pcId);
    emit screenStateChanged();
}

QVariantMap AppViewModel::liveStreamSettings(const QString& pcId, const QString& appId) const {
    return liveSettingsToVariantMap(
        avSettings_.liveSettings(pcId, appId, hostCapabilitiesFor(pcId), isMoonlightHost(pcId)));
}

void AppViewModel::dispatchLiveSettingsResult(const QString& pcId, const QString& appId,
                                              const composer::LiveSettingsApplyResult& res) {
    const auto& prev = res.previous;
    const auto& next = res.resolved;
    const auto path = res.path;

    if (next.sessionMode == "game" || next.sessionMode == "desktop") {
        setSessionInputMode(QString::fromStdString(next.sessionMode));
    }

    if (isMoonlightHost(pcId)) {
        if (moonlightPlayOpen_ && moonlightPlayHostId_ == pcId) {
            const auto prevOpts = buildMoonlightStreamOptions(pcId, prev);
            const auto nextOpts = buildMoonlightStreamOptions(pcId, next);
            if (moonlightStreamOptionsDiffer(prevOpts, nextOpts)) {
                moonlightSwitchingSettings_ = true;
                const QString targetApp = appId.isEmpty() ? moonlightPlayAppId_ : appId;
                model_->moonlight()->reconfigureActiveMedia(pcId, targetApp, nextOpts);
            }
        }
    } else if (auto* ms = model_->multiStream(); ms != nullptr) {
        const auto hostCaps = hostCapabilitiesFor(pcId);
        if (path == dish::screen::LiveApplyPath::FastPath1) {
            ms->applyLiveQuickSettings(pcId, next, path);
        } else if (path == dish::screen::LiveApplyPath::FastPath2 ||
                   path == dish::screen::LiveApplyPath::FastPath3) {
            if (hostCaps.liveReconfigureSupported) {
                ms->applyLiveQuickSettings(pcId, next, path);
            } else {
                ms->setReconfigureNotice(pcId, tr("Applies on next launch."));
            }
        }
    }

    emit streamQuickSettingsChanged(pcId);
    emit streamSettingsChanged();
    emit screenStateChanged();
}

void AppViewModel::applyLiveStreamSettings(const QString& pcId, const QString& appId,
                                           const QVariantMap& values) {
    if (pcId.isEmpty()) { return; }
    void* hwnd = model_->mediaSupervisor() != nullptr
                     ? model_->mediaSupervisor()->targetPlayWindow()
                     : nullptr;
    const auto display = source::screen::probeTargetDisplay(hwnd);
    const auto res =
        avSettings_.applyLivePatch(pcId, appId, overridesFromVariantMap(values), values.isEmpty(),
                                   display, hostCapabilitiesFor(pcId));
    dispatchLiveSettingsResult(pcId, appId, res);
}

void AppViewModel::resetLiveVideoSettings(const QString& pcId, const QString& appId) {
    if (pcId.isEmpty()) { return; }
    void* hwnd = model_->mediaSupervisor() != nullptr
                     ? model_->mediaSupervisor()->targetPlayWindow()
                     : nullptr;
    const auto display = source::screen::probeTargetDisplay(hwnd);
    const auto res =
        avSettings_.resetLiveVideoSettings(pcId, appId, display, hostCapabilitiesFor(pcId));
    dispatchLiveSettingsResult(pcId, appId, res);
}

void AppViewModel::resetLiveAudioSettings(const QString& pcId, const QString& appId) {
    if (pcId.isEmpty()) { return; }
    void* hwnd = model_->mediaSupervisor() != nullptr
                     ? model_->mediaSupervisor()->targetPlayWindow()
                     : nullptr;
    const auto display = source::screen::probeTargetDisplay(hwnd);
    const auto res =
        avSettings_.resetLiveAudioSettings(pcId, appId, display, hostCapabilitiesFor(pcId));
    dispatchLiveSettingsResult(pcId, appId, res);
}

void AppViewModel::promoteLiveSettingsToGame(const QString& pcId, const QString& appId) {
    if (!avSettings_.promoteLiveAllToGame(pcId, appId)) { return; }
    emit streamSettingsChanged();
    emit appLibraryChanged(pcId);
    emit screenStateChanged();
}

void AppViewModel::promoteLiveSettingsToPc(const QString& pcId) {
    if (!avSettings_.promoteLiveAllToPc(pcId)) { return; }
    emit streamQuickSettingsChanged(pcId);
    emit streamSettingsChanged();
    emit screenStateChanged();
}

void AppViewModel::promoteLiveVideoSettingsToGame(const QString& pcId, const QString& appId) {
    if (!avSettings_.promoteLiveVideoToGame(pcId, appId)) { return; }
    emit streamSettingsChanged();
    emit appLibraryChanged(pcId);
    emit screenStateChanged();
}

void AppViewModel::promoteLiveVideoSettingsToPc(const QString& pcId) {
    if (!avSettings_.promoteLiveVideoToPc(pcId)) { return; }
    emit streamQuickSettingsChanged(pcId);
    emit streamSettingsChanged();
    emit screenStateChanged();
}

void AppViewModel::promoteLiveAudioSettingsToGame(const QString& pcId, const QString& appId) {
    if (!avSettings_.promoteLiveAudioToGame(pcId, appId)) { return; }
    emit streamSettingsChanged();
    emit appLibraryChanged(pcId);
    emit screenStateChanged();
}

void AppViewModel::promoteLiveAudioSettingsToPc(const QString& pcId) {
    if (!avSettings_.promoteLiveAudioToPc(pcId)) { return; }
    emit streamQuickSettingsChanged(pcId);
    emit streamSettingsChanged();
    emit screenStateChanged();
}

void AppViewModel::refreshAppLibrary(const QString& pcId) {
    if (pcId.isEmpty()) { return; }
    if (isMoonlightHost(pcId)) {
        model_->moonlight()->refreshApps(pcId);
        return;
    }
    if (library_.isFetchInFlight(pcId)) { return; }
    library_.setFetchInFlight(pcId, true);
    const QString etag = library_.satelliteLibrary(pcId).etag;
    const QStringList langs = QLocale::system().uiLanguages();
    const QString acceptLang = (!langs.isEmpty() && !langs.first().trimmed().isEmpty())
                                   ? langs.first().trimmed()
                                   : QStringLiteral("en");
    QPointer<AppViewModel> self(this);
    const bool sent = model_->wifi()->fetchScreenLibrary(
        pcId, acceptLang, etag, [self, pcId](const models::ScreenLibraryDto& lib) {
            if (self == nullptr) { return; }
            self->library_.setFetchInFlight(pcId, false);
            if (lib.reachable && lib.httpStatus == 200) {
                self->library_.storeSatelliteLibrary(pcId, lib);
            } else if (lib.notModified && self->library_.hasSatelliteLibrary(pcId)) {
                auto cached = self->library_.satelliteLibrary(pcId);
                cached.scanning = false;
                if (!lib.etag.isEmpty()) { cached.etag = lib.etag; }
                self->library_.storeSatelliteLibrary(pcId, cached);
            }
            self->syncLibraryModelsFor(pcId, /*liveStateOnly=*/false);
            emit self->appLibraryChanged(pcId);
            emit self->screenStateChanged();
        });
    if (!sent) {
        library_.setFetchInFlight(pcId, false);
        library_.loadOfflineFallbackIfMissing(pcId);
        syncLibraryModelsFor(pcId, /*liveStateOnly=*/false);
    } else {
        emit appLibraryChanged(pcId);
    }
}

void AppViewModel::bindLibraryPc(const QString& pcId) {
    library_.setActivePcId(pcId);
    if (!pcId.isEmpty() && !isMoonlightHost(pcId)) { library_.loadOfflineFallbackIfMissing(pcId); }
    syncLibraryModelsFor(pcId, /*liveStateOnly=*/false);
}

void AppViewModel::toggleAppFavorite(const QString& pcId, const QString& appId) {
    if (pcId.isEmpty() || appId.isEmpty()) { return; }
    static_cast<void>(library_.toggleFavorite(pcId, appId));
    emit appLibraryChanged(pcId);
}

void AppViewModel::syncLibraryModelsFor(const QString& pcId, bool liveStateOnly) {
    if (pcId.isEmpty() || pcId != library_.activePcId()) { return; }
    if (liveStateOnly) {
        QString activeAppId;
        bool activeStarting = false;
        QString closingId;
        QString stillRunningId;
        if (isMoonlightHost(pcId)) {
            if (moonlightPlayOpen_ && moonlightPlayHostId_ == pcId) {
                activeAppId = moonlightPlayAppId_;
            }
        } else if (const auto* ms = model_->multiStream(); ms != nullptr) {
            const auto snap = ms->snapshotFor(pcId);
            if (snap.hasLiveState && snap.liveState.app.has_value()) {
                activeAppId = snap.liveState.app->id;
                activeStarting = snap.liveState.app->state == QLatin1String("starting");
            }
            if (snap.closingApp) { closingId = snap.closingAppId; }
            if (snap.appStillRunning) { stillRunningId = snap.stillRunningAppId; }
        }
        gamesModel_.updateLiveStates(activeAppId, activeStarting, closingId, stillRunningId);
        launchersModel_.updateLiveStates(activeAppId, activeStarting, closingId, stillRunningId);
        return;
    }

    QList<models::ScreenAppDto> merged;
    if (isMoonlightHost(pcId)) {
        QList<net::MoonlightApp> apps = library_.moonlightApps(pcId);
        if (apps.isEmpty()) { apps = model_->moonlight()->cachedAppsForHost(pcId); }
        const QString runningName = model_->moonlight()->runningAppName(pcId);
        const bool isLive = moonlightPlayOpen_ && moonlightPlayHostId_ == pcId;
        merged.reserve(apps.size());
        for (const auto& app : apps) {
            models::ScreenAppDto dto;
            dto.id = app.id;
            dto.name = app.title.isEmpty() ? app.id : app.title;
            const QString lowerTitle = dto.name.toLower();
            const bool isDesk = lowerTitle == QLatin1String("desktop") ||
                                lowerTitle == QLatin1String("virtual display");
            const bool isLauncher = lowerTitle.contains(QLatin1String("big picture")) ||
                                    lowerTitle.contains(QLatin1String("playnite"));
            dto.kind =
                isDesk ? QStringLiteral("desktop")
                       : (isLauncher ? QStringLiteral("steamBigPicture") : QStringLiteral("game"));
            dto.category = isDesk
                               ? QStringLiteral("desktop")
                               : (isLauncher ? QStringLiteral("launcher") : QStringLiteral("game"));
            dto.source = QStringLiteral("moonlight");
            dto.running = isLive && (moonlightPlayAppId_ == app.id ||
                                     (!runningName.isEmpty() && runningName == app.title));
            dto.closable = !isDesk;
            dto.installed = true;
            dto.hdrSupported = app.hdrSupported;
            dto.hasArt = true;
            dto.art.cover.available = true;
            dto.art.cover.aspect = QStringLiteral("2:3");
            merged.append(std::move(dto));
        }
    } else if (const auto* ms = model_->multiStream(); ms != nullptr) {
        const auto snap = ms->snapshotFor(pcId);
        QHash<QString, models::ScreenAppDto> byId;
        QStringList order;
        if (library_.hasSatelliteLibrary(pcId)) {
            for (const auto& app : library_.satelliteLibrary(pcId).apps) {
                if (app.id.isEmpty()) { continue; }
                if (!byId.contains(app.id)) { order.append(app.id); }
                byId.insert(app.id, app);
            }
        }
        const QList<models::ScreenAppDto>& screenApps =
            snap.hasLiveState && !snap.liveState.apps.isEmpty() ? snap.liveState.apps
                                                                : snap.rememberedApps;
        for (const auto& liveApp : screenApps) {
            if (liveApp.id.isEmpty()) { continue; }
            if (byId.contains(liveApp.id)) {
                auto& dst = byId[liveApp.id];
                dst.running = liveApp.running;
                dst.closing = liveApp.closing;
                dst.stillRunning = liveApp.stillRunning;
                if (!liveApp.closeState.isEmpty()) { dst.closeState = liveApp.closeState; }
            } else {
                order.append(liveApp.id);
                byId.insert(liveApp.id, liveApp);
            }
        }
        merged.reserve(order.size());
        for (const QString& id : order) { merged.append(byId.value(id)); }
    }
    const auto customSettingsIds = avSettings_.customizedAppIdsForPc(pcId);
    gamesModel_.setCustomSettingsAppIds(customSettingsIds);
    launchersModel_.setCustomSettingsAppIds(customSettingsIds);
    gamesModel_.setApps(pcId, merged);
    launchersModel_.setApps(pcId, merged);
}

bool AppViewModel::isAppLibraryScanning(const QString& pcId) const {
    if (pcId.isEmpty()) { return false; }
    if (isMoonlightHost(pcId)) {
        return model_->moonlight()->sessionUiInputs(pcId, QString()).appsInFlight;
    }
    return library_.isFetchInFlight(pcId) || library_.satelliteLibrary(pcId).scanning;
}

QVariantMap AppViewModel::appLibraryView(const QString& pcId, const QString& searchQuery,
                                         const QString& filterChip, const QString& sortMode) const {
    QVariantMap out;
    out[QStringLiteral("scanning")] = isAppLibraryScanning(pcId);
    out[QStringLiteral("totalCount")] = 0;
    out[QStringLiteral("availableSources")] = QStringList{};
    out[QStringLiteral("pinnedTop")] = QVariantList{};
    out[QStringLiteral("posters")] = QVariantList{};
    if (pcId.isEmpty()) { return out; }

    const QSet<QString> customIds = avSettings_.customizedAppIdsForPc(pcId);
    std::vector<dish::library::LibraryAppEntry> rawEntries;

    if (isMoonlightHost(pcId)) {
        QList<net::MoonlightApp> apps = library_.moonlightApps(pcId);
        if (apps.isEmpty()) { apps = model_->moonlight()->cachedAppsForHost(pcId); }
        const QString runningName = model_->moonlight()->runningAppName(pcId);
        const bool isLive = moonlightPlayOpen_ && moonlightPlayHostId_ == pcId;
        rawEntries.reserve(static_cast<std::size_t>(apps.size()));
        for (const auto& app : apps) {
            dish::library::LibraryAppEntry e;
            e.id = app.id.toStdString();
            e.name = app.title.isEmpty() ? app.id.toStdString() : app.title.toStdString();
            const QString lowerTitle = app.title.toLower();
            const bool isDesk = (lowerTitle == QLatin1String("desktop") ||
                                 lowerTitle == QLatin1String("virtual display"));
            const bool isLauncher = lowerTitle.contains(QLatin1String("big picture")) ||
                                    lowerTitle.contains(QLatin1String("playnite"));
            e.kind = isDesk ? "desktop" : (isLauncher ? "steamBigPicture" : "game");
            e.category = isDesk ? "desktop" : (isLauncher ? "launcher" : "game");
            e.source = "moonlight";
            e.running = isLive && (moonlightPlayAppId_ == app.id ||
                                   (!runningName.isEmpty() && runningName == app.title));
            e.closable = !isDesk;
            e.installed = true;
            e.hdrSupported = app.hdrSupported;
            e.hasCustomSettings = customIds.contains(app.id);
            e.hasCoverArt = true; // Moonlight /appasset fetched on demand with fallback
            rawEntries.push_back(std::move(e));
        }
    } else if (const auto* ms = model_->multiStream(); ms != nullptr) {
        const auto snap = ms->snapshotFor(pcId);
        QHash<QString, models::ScreenAppDto> mergedById;
        QStringList order;
        const auto addApps = [&](const QList<models::ScreenAppDto>& list) {
            for (const auto& app : list) {
                if (app.id.isEmpty()) { continue; }
                if (!mergedById.contains(app.id)) { order.append(app.id); }
                mergedById.insert(app.id, app);
            }
        };
        if (library_.hasSatelliteLibrary(pcId)) { addApps(library_.satelliteLibrary(pcId).apps); }
        // Live /api/screen state overlays running/closing status and any apps not yet in /library.
        const QList<models::ScreenAppDto>& screenApps =
            snap.hasLiveState && !snap.liveState.apps.isEmpty() ? snap.liveState.apps
                                                                : snap.rememberedApps;
        for (const auto& liveApp : screenApps) {
            if (liveApp.id.isEmpty()) { continue; }
            if (mergedById.contains(liveApp.id)) {
                auto& dst = mergedById[liveApp.id];
                dst.running = liveApp.running;
                dst.closing = liveApp.closing;
                dst.stillRunning = liveApp.stillRunning;
                if (!liveApp.closeState.isEmpty()) { dst.closeState = liveApp.closeState; }
            } else {
                order.append(liveApp.id);
                mergedById.insert(liveApp.id, liveApp);
            }
        }

        const QString closingAppId = snap.closingApp ? snap.closingAppId : QString();
        const QString stillRunningAppId = snap.appStillRunning ? snap.stillRunningAppId : QString();
        rawEntries.reserve(static_cast<std::size_t>(order.size()));
        for (const QString& appId : order) {
            const models::ScreenAppDto& app = mergedById[appId];
            dish::library::LibraryAppEntry e;
            e.id = app.id.toStdString();
            e.name = app.name.isEmpty() ? app.id.toStdString() : app.name.toStdString();
            e.sortTitle = app.sortTitle.toStdString();
            e.kind = app.kind.toStdString();
            e.source = app.source.toStdString();
            e.category = app.category.toStdString();
            e.running = app.running;
            e.stillRunning = app.stillRunning || app.closeState == QLatin1String("stillRunning") ||
                             (!stillRunningAppId.isEmpty() && app.id == stillRunningAppId);
            e.closing = !e.stillRunning &&
                        (app.closing || (!closingAppId.isEmpty() && app.id == closingAppId));
            e.closable = app.closable;
            e.installed = app.installed;
            e.favorite = app.favorite;
            e.hidden = app.hidden;
            e.hdrSupported = app.hdrSupported;
            e.hasCustomSettings = customIds.contains(app.id);
            e.lastPlayedEpochSec = app.lastPlayedEpochSec;
            e.playtimeMinutes = static_cast<std::uint32_t>(std::max(0, app.playtimeMinutes));
            e.sizeOnDiskBytes =
                static_cast<std::uint64_t>(std::max<qint64>(0, app.sizeOnDiskBytes));
            e.releaseYear = app.releaseYear;
            for (const auto& g : app.genres) { e.genres.push_back(g.toStdString()); }
            e.hasCoverArt = app.art.cover.available || app.hasArt;
            e.coverEtag =
                (!app.art.cover.etag.isEmpty() ? app.art.cover.etag : app.artEtag).toStdString();
            e.hasHeroArt = app.art.hero.available;
            e.heroEtag = app.art.hero.etag.toStdString();
            e.hasLogoArt = app.art.logo.available;
            e.logoEtag = app.art.logo.etag.toStdString();
            e.hasIconArt = app.art.icon.available;
            e.iconEtag = app.art.icon.etag.toStdString();
            e.sessionModeHint = app.sessionModeHint.toStdString();
            rawEntries.push_back(std::move(e));
        }
    }

    const auto sources = dish::library::collectAvailableSourceChips(rawEntries);
    QStringList sourceList;
    sourceList.reserve(static_cast<qsizetype>(sources.size()));
    for (const auto& s : sources) { sourceList.append(QString::fromStdString(s)); }

    const auto filtered = dish::library::filterAndSortLibrary(
        rawEntries, searchQuery.trimmed().toStdString(), filterChip.toStdString(),
        dish::library::parseLibrarySortMode(sortMode.toStdString()));

    QVariantList pinnedRows;
    pinnedRows.reserve(static_cast<qsizetype>(filtered.pinnedTop.size()));
    for (const auto& e : filtered.pinnedTop) {
        pinnedRows.append(libraryEntryToVariantMap(pcId, e));
    }
    QVariantList posterRows;
    posterRows.reserve(static_cast<qsizetype>(filtered.posters.size()));
    for (const auto& e : filtered.posters) { posterRows.append(libraryEntryToVariantMap(pcId, e)); }

    out[QStringLiteral("totalCount")] = static_cast<int>(rawEntries.size());
    out[QStringLiteral("availableSources")] = sourceList;
    out[QStringLiteral("pinnedTop")] = pinnedRows;
    out[QStringLiteral("posters")] = posterRows;
    return out;
}

QVariantList AppViewModel::libraryAppContextMenuItems(bool running, bool closable,
                                                      bool stillRunning, bool isDesktop) const {
    reducer::LibraryAppMenuState st;
    st.running = running;
    st.closable = closable;
    st.stillRunning = stillRunning;
    st.isDesktop = isDesktop;
    const auto items = reducer::deriveLibraryAppContextMenu(st);
    QVariantList out;
    out.reserve(static_cast<qsizetype>(items.size()));
    for (const auto& item : items) {
        QVariantMap row;
        row[QStringLiteral("id")] = libraryAppActionToken(item.action);
        row[QStringLiteral("group")] = static_cast<int>(item.group);
        row[QStringLiteral("destructive")] = item.destructive;
        out.append(row);
    }
    return out;
}

QVariantMap AppViewModel::streamQuickSettings(const QString& pcId) const {
    const auto playView = model_->multiStream() != nullptr ? model_->multiStream()->playWindowView()
                                                           : composer::PlayWindowView{};
    const QString appId = moonlightPlayOpen_ && moonlightPlayHostId_ == pcId
                              ? moonlightPlayAppId_
                              : (playView.pcId == pcId ? playView.appId : QString());
    return liveStreamSettings(pcId, appId);
}

void AppViewModel::saveStreamQuickSettings(const QString& pcId, const QVariantMap& values) {
    const auto playView = model_->multiStream() != nullptr ? model_->multiStream()->playWindowView()
                                                           : composer::PlayWindowView{};
    const QString appId = moonlightPlayOpen_ && moonlightPlayHostId_ == pcId
                              ? moonlightPlayAppId_
                              : (playView.pcId == pcId ? playView.appId : QString());
    applyLiveStreamSettings(pcId, appId, values);
}

void AppViewModel::resetStreamQuickSettings(const QString& pcId) {
    avSettings_.clearLiveSession();
    avSettings_.resetPerPcSettings(pcId);
    const auto playView = model_->multiStream() != nullptr ? model_->multiStream()->playWindowView()
                                                           : composer::PlayWindowView{};
    const QString appId = moonlightPlayOpen_ && moonlightPlayHostId_ == pcId
                              ? moonlightPlayAppId_
                              : (playView.pcId == pcId ? playView.appId : QString());
    if (playWindowOpen()) { applyLiveStreamSettings(pcId, appId, QVariantMap{}); }
    emit streamQuickSettingsChanged(pcId);
    emit streamSettingsChanged();
    emit screenStateChanged();
}

QString AppViewModel::activeFramePacingMode() const {
    QString pcId;
    QString appId;
    if (moonlightPlayOpen_ && !moonlightPlayHostId_.isEmpty()) {
        pcId = moonlightPlayHostId_;
        appId = moonlightPlayAppId_;
    } else if (const auto* ms = model_->multiStream(); ms != nullptr) {
        const auto snap = ms->playWindowView();
        if (snap.open && !snap.pcId.isEmpty()) {
            pcId = snap.pcId;
            appId = snap.appId;
        }
    }
    if (pcId.isEmpty()) { return QStringLiteral("auto"); }
    const auto resolved =
        resolveStreamSettingsFor(pcId, appId, avSettings_.cachedDisplayProbe(), true);
    return QString::fromStdString(resolved.pacingMode);
}

QString AppViewModel::pcWebUiUrl(const QString& pcId) const {
    for (const auto& row : model_->moonlight()->hostRows()) {
        if (row.id == pcId && !row.ip.isEmpty()) {
            return QStringLiteral("https://%1:47990").arg(row.ip);
        }
    }
    return {};
}

void AppViewModel::openPcWebUi(const QString& pcId) {
    const QString url = pcWebUiUrl(pcId);
    if (!url.isEmpty()) { openExternalUrl(url); }
}

void AppViewModel::pairMoonlightHostWithOtp(const QString& id, const QString& otp,
                                            const QString& passphrase) {
    model_->moonlight()->pairHostWithOtp(id, otp, passphrase);
}

bool AppViewModel::addCustomConnectionAuto(const QString& address, const QString& name,
                                           const QString& protocolOverride, int udpPort) {
    return model_->connections()->addCustomConnectionAuto(address, name, protocolOverride, udpPort);
}

QString AppViewModel::resolvePlayEscapeAction(bool confirmOpen, bool overlayOpen,
                                              bool isFullScreen) const {
    return playEscapeActionToken(
        dish::screen::resolvePlayEscape(confirmOpen, overlayOpen, isFullScreen));
}

QVariantMap AppViewModel::playWindowState() const {
    if (moonlightPlayOpen_ && !moonlightPlayHostId_.isEmpty()) {
        MoonlightPlayWindowInput in;
        in.pcId = moonlightPlayHostId_;
        in.pcLabel = moonlightPlayHostId_;
        if (const auto info = model_->moonlight()->rememberedHostInfo(moonlightPlayHostId_);
            info.has_value()) {
            in.pcLabel = info->name.isEmpty() ? info->ip : info->name;
        }
        in.appId = moonlightPlayAppId_;
        in.appName = moonlightPlayAppName_;
        in.session = model_->moonlight()->activeMediaSession();
        in.phase = model_->moonlight()->sessionPhase(moonlightPlayHostId_);
        const auto* sink = model_->moonlight()->activeMediaVideoSink();
        in.hasFrame = sink != nullptr && sink->hasFrame();
        if (in.hasFrame) {
            in.frameWidth = static_cast<int>(sink->videoWidth());
            in.frameHeight = static_cast<int>(sink->videoHeight());
            in.frameHdr10 = sink->isHdr10();
        }
        if (model_->mediaSupervisor() != nullptr) {
            in.counters = model_->mediaSupervisor()->moonlightMediaCounters(moonlightPlayHostId_);
        }
        in.switchingSettings = moonlightSwitchingSettings_;
        in.soundMuted = moonlightSoundMuted_;
        in.displayAudioChannels = avSettings_.cachedDisplayProbe().audioChannels;
        in.telemetryHudMode = uiPrefs_.telemetryHudMode();
        in.sessionInputMode = sessionInputMode();
        in.pointerLocked = pointerLocked_;
        in.framePacingMode = activeFramePacingMode();
        in.switchableApps = allAppsForPc(moonlightPlayHostId_);
        in.canSyncClipboard = uiPrefs_.clipboardSyncMode() != QLatin1String("off");
        return buildMoonlightPlayWindowState(in);
    }

    const auto* ms = model_->multiStream();
    if (ms == nullptr) { return {{QStringLiteral("open"), false}}; }
    SatellitePlayWindowInput in;
    in.snap = ms->playWindowView();
    in.pcLabel = in.snap.pcId;
    if (const auto* conn = model_->wifi()->get(in.snap.pcId); conn != nullptr) {
        in.pcLabel = conn->server().name.isEmpty() ? conn->server().ip : conn->server().name;
    }
    in.telemetryHudMode = uiPrefs_.telemetryHudMode();
    in.sessionInputMode = sessionInputMode();
    in.pointerLocked = pointerLocked_;
    in.framePacingMode = activeFramePacingMode();
    in.switchableApps = allAppsForPc(in.snap.pcId);
    in.canSyncClipboard = uiPrefs_.clipboardSyncMode() != QLatin1String("off");
    return buildSatellitePlayWindowState(in);
}

QVariantMap AppViewModel::screenStatsFor(const QString& pcId) const {
    return extractPlayStatsFields(playWindowState(), pcId);
}

QVariantList AppViewModel::playCards() const {
    QVariantList out;
    const auto* ms = model_->multiStream();
    if (ms == nullptr) { return out; }

    const auto satRows = model_->connections()->connections().value();
    for (const auto& r : satRows) {
        const QString pcId = QString::fromStdString(r.id);
        if (!ms->isVisibleInSession(pcId)) { continue; }
        SatellitePlayCardInput in;
        in.row = r;
        in.conn = model_->wifi()->get(pcId);
        in.snap = ms->snapshotFor(pcId);
        in.multiStreamInfo = ms->multiStreamInfoFor(pcId, false);
        in.playDestination = playDestinationFor(pcId);
        in.activeControllerCount = hostBoundSlotCount(pcId);
        in.maxControllers = hostSlotCapacityFor(pcId);
        in.canWake = canWakePc(pcId);
        in.customizedApps = avSettings_.customizedAppIdsForPc(pcId);
        out.append(buildSatellitePlayCard(in));
    }

    QSet<QString> satIps;
    QSet<QString> satMacs;
    for (const auto& r : satRows) {
        if (!r.ip.empty()) { satIps.insert(QString::fromStdString(r.ip)); }
        const QString mac = macAddressForPc(QString::fromStdString(r.id)).toUpper();
        if (!mac.isEmpty()) { satMacs.insert(mac); }
    }
    const QString thisDeviceLabel = tr("This PC");
    for (const auto& row : model_->moonlight()->hostRows()) {
        if (!row.paired) { continue; }
        const QString mac = row.macAddress.toUpper();
        if ((!row.ip.isEmpty() && satIps.contains(row.ip)) ||
            (!mac.isEmpty() && satMacs.contains(mac))) {
            continue;
        }
        MoonlightPlayCardInput in;
        in.row = row;
        in.sessionToken = moonlightSessionState(row.id, QString());
        in.cachedApps = library_.moonlightApps(row.id);
        if (in.cachedApps.isEmpty()) {
            in.cachedApps = model_->moonlight()->cachedAppsForHost(row.id);
        }
        if (const auto hostInfo = model_->moonlight()->rememberedHostInfo(row.id);
            hostInfo.has_value()) {
            in.preferredAppId = hostInfo->lastAppId;
            in.preferredAppName = hostInfo->lastAppName;
        }
        in.moonlightPlayOpen = moonlightPlayOpen_;
        in.moonlightPlayHostId = moonlightPlayHostId_;
        in.moonlightPlayAppId = moonlightPlayAppId_;
        in.thisDeviceLabel = thisDeviceLabel;
        in.activeControllerCount = hostBoundSlotCount(row.id);
        in.maxControllers = hostSlotCapacityFor(row.id);
        in.canWake = canWakePc(row.id);
        in.customizedApps = avSettings_.customizedAppIdsForPc(row.id);
        out.append(buildMoonlightPlayCard(in));
    }
    return out;
}

QVariantMap AppViewModel::pcScreenDetail(const QString& pcId) const {
    QVariantMap out;
    out[QStringLiteral("visible")] = false;
    const auto* ms = model_->multiStream();
    if (ms == nullptr || pcId.isEmpty() || isMoonlightHost(pcId)) { return out; }

    const auto satRows = model_->connections()->connections().value();
    const composer::ConnectionRow* matched = nullptr;
    for (const auto& r : satRows) {
        if (QString::fromStdString(r.id) == pcId) {
            matched = &r;
            break;
        }
    }
    if (matched == nullptr || matched->live == reducer::UiLinkState::Found ||
        !model_->wifi()->hasPersistedPairing(pcId)) {
        return out;
    }

    PcScreenDetailInput in;
    in.row = *matched;
    in.conn = model_->wifi()->get(pcId);
    in.snap = ms->snapshotFor(pcId);
    in.playWindowSnap = ms->playWindowView();
    in.customizedApps = avSettings_.customizedAppIdsForPc(pcId);
    return buildPcScreenDetail(in);
}

void AppViewModel::playScreenApp(const QString& pcId, const QString& appId) {
    if (isMoonlightHost(pcId)) {
        // Concurrent Sat/ML guard: stop active Satellite picture AND non-pinned
        // Satellite audio cleanly before launching Moonlight media.
        if (auto* media = model_->mediaSupervisor(); media != nullptr) {
            if (auto* ms = model_->multiStream(); ms != nullptr) {
                if (media->playWindowOpen()) { ms->closePlayWindow(); }
                if (!media->soundAlonePcId().isEmpty()) { ms->stopBackgroundSound(); }
            }
        }
        void* hwnd = model_->mediaSupervisor() != nullptr
                         ? model_->mediaSupervisor()->targetPlayWindow()
                         : nullptr;
        const auto display = source::screen::probeTargetDisplay(hwnd);
        avSettings_.setCachedDisplayProbe(display);
        const auto resolved = resolveStreamSettingsFor(pcId, appId, display, false);
        avSettings_.beginSessionWithResolved(resolved);
        if (resolved.sessionMode == "desktop" || resolved.sessionMode == "game") {
            setSessionInputMode(QString::fromStdString(resolved.sessionMode));
        }

        const net::MoonlightStreamOptions opts = buildMoonlightStreamOptions(pcId, resolved);

        QString appTitle;
        QList<net::MoonlightApp> apps = library_.moonlightApps(pcId);
        if (apps.isEmpty()) { apps = model_->moonlight()->cachedAppsForHost(pcId); }
        for (const auto& a : apps) {
            if (a.id == appId) {
                appTitle = a.title;
                break;
            }
        }
        if (appTitle.isEmpty()) { appTitle = model_->moonlight()->runningAppName(pcId); }
        if (appTitle.isEmpty()) { appTitle = appId; }

        moonlightPlayOpen_ = true;
        moonlightSwitchingSettings_ = false;
        moonlightPlayHostId_ = pcId;
        moonlightPlayAppId_ = appId;
        moonlightPlayAppName_ = std::move(appTitle);
        moonlightSoundMuted_ = false;
        remoteInput_.resetMoonlightButtons();

        model_->moonlight()->connectHostWithOptions(pcId, appId, opts);
        if (auto* media = model_->mediaSupervisor(); media != nullptr) {
            media->setMoonlightActive(true);
        }
        syncInputOwnership();
        emit screenStateChanged();
        emit raisePlayWindowRequested();
        return;
    }
    if (moonlightPlayOpen_) { closePlayWindow(); }
    if (auto* ms = model_->multiStream(); ms != nullptr) {
        const auto dest = playDestinations_.value(pcId);
        if (dest.kind == QLatin1String("cast") && !dest.targetId.isEmpty()) {
            ms->playAppOnCast(pcId, appId, dest.targetId);
        } else {
            ms->playApp(pcId, appId);
        }
    }
}

void AppViewModel::showScreenHere(const QString& pcId) {
    if (moonlightPlayOpen_) { closePlayWindow(); }
    if (auto* ms = model_->multiStream(); ms != nullptr) { ms->showHere(pcId); }
}

void AppViewModel::showScreenOnCast(const QString& pcId, const QString& targetId) {
    if (auto* ms = model_->multiStream(); ms != nullptr) { ms->showOnCast(pcId, targetId); }
}

void AppViewModel::stopScreenPicture(const QString& pcId) {
    if (isMoonlightHost(pcId)) {
        if (moonlightPlayHostId_ == pcId) {
            moonlightPlayOpen_ = false;
            moonlightPlayHostId_.clear();
            if (auto* media = model_->mediaSupervisor(); media != nullptr) {
                media->setMoonlightActive(false);
            }
            playUi_.clearAll();
            syncInputOwnership();
            emit screenStateChanged();
        }
        disconnectMoonlightHost(pcId);
        return;
    }
    if (auto* ms = model_->multiStream(); ms != nullptr) { ms->stopPicture(pcId); }
}

void AppViewModel::closePlayWindow() {
    avSettings_.clearLiveSession();
    moonlightSwitchingSettings_ = false;
    playUi_.clearAll();
    if (moonlightPlayOpen_) {
        const QString hostId = moonlightPlayHostId_;
        moonlightPlayOpen_ = false;
        moonlightPlayHostId_.clear();
        moonlightPlayAppId_.clear();
        moonlightPlayAppName_.clear();
        if (!hostId.isEmpty()) { model_->moonlight()->disconnectHost(hostId); }
        if (auto* media = model_->mediaSupervisor(); media != nullptr) {
            media->setMoonlightActive(false);
        }
        syncInputOwnership();
        emit screenStateChanged();
    }
    if (auto* ms = model_->multiStream(); ms != nullptr) {
        const QString activePcId = ms->playWindowView().pcId;
        ms->closePlayWindow();
        if (!activePcId.isEmpty()) { model_->releaseAutoBoundControllers(activePcId); }
    }
}

void AppViewModel::setScreenSoundHere(const QString& pcId, bool on) {
    if (isMoonlightHost(pcId)) {
        moonlightSoundMuted_ = !on;
        model_->moonlight()->setActiveMediaSoundEnabled(on);
        emit screenStateChanged();
        return;
    }
    if (on && moonlightPlayOpen_) { closePlayWindow(); }
    if (auto* ms = model_->multiStream(); ms != nullptr) { ms->setSoundHere(pcId, on); }
}

void AppViewModel::setScreenSoundWithScreen(const QString& pcId) {
    if (isMoonlightHost(pcId)) {
        moonlightSoundMuted_ = false;
        model_->moonlight()->setActiveMediaSoundEnabled(true);
        emit screenStateChanged();
        return;
    }
    if (auto* ms = model_->multiStream(); ms != nullptr) { ms->setSoundWithScreen(pcId); }
}

void AppViewModel::setScreenSoundOff(const QString& pcId) {
    if (isMoonlightHost(pcId)) {
        moonlightSoundMuted_ = true;
        model_->moonlight()->setActiveMediaSoundEnabled(false);
        emit screenStateChanged();
        return;
    }
    if (auto* ms = model_->multiStream(); ms != nullptr) { ms->setSoundOff(pcId); }
}

void AppViewModel::setScreenSoundLocalMuted(const QString& pcId, bool muted) {
    if (isMoonlightHost(pcId)) {
        moonlightSoundMuted_ = muted;
        model_->moonlight()->setActiveMediaSoundEnabled(!muted);
        emit screenStateChanged();
        return;
    }
    if (auto* ms = model_->multiStream(); ms != nullptr) { ms->setLocalSoundMuted(pcId, muted); }
}

void AppViewModel::closeScreenApp(const QString& pcId, const QString& appId, bool force) {
    if (isMoonlightHost(pcId)) {
        closePlayWindow();
        model_->moonlight()->cancelHostApp(pcId);
        return;
    }
    if (auto* ms = model_->multiStream(); ms != nullptr) { ms->closeApp(pcId, appId, force); }
}

void AppViewModel::forceCloseScreenApp(const QString& pcId, const QString& appId) {
    closeScreenApp(pcId, appId, /*force=*/true);
}

void AppViewModel::dismissStillRunningBanner(const QString& pcId) {
    if (auto* ms = model_->multiStream(); ms != nullptr) { ms->dismissStillRunningBanner(pcId); }
}

void AppViewModel::cancelPendingScreenPlay(const QString& pcId) {
    if (auto* ms = model_->multiStream(); ms != nullptr) { ms->cancelPendingPlay(pcId); }
}

void AppViewModel::setScreenTargetPickerOpen(const QString& pcId, bool open) {
    if (auto* ms = model_->multiStream(); ms != nullptr) { ms->setTargetPickerOpen(pcId, open); }
}

void AppViewModel::setPlayWindowState(bool visible, bool minimized) {
    if (auto* media = model_->mediaSupervisor(); media != nullptr) {
        media->setPlayWindowState(visible, minimized);
    }
}

void AppViewModel::prepareQuitStopScreen() {
    if (auto* power = model_->powerBridge(); power != nullptr) {
        QPointer<AppViewModel> self(this);
        power->prepareQuitStopScreen([self] {
            if (self != nullptr) { emit self->quitScreenStopFinished(); }
        });
    } else {
        emit quitScreenStopFinished();
    }
}

QVariantMap AppViewModel::playDestinationFor(const QString& pcId) const {
    QVariantMap out;
    if (pcId.isEmpty() || isMoonlightHost(pcId)) {
        out[QStringLiteral("kind")] = QStringLiteral("this_device");
        out[QStringLiteral("targetId")] = QString();
        out[QStringLiteral("label")] = tr("This PC");
        out[QStringLiteral("isNativeDish")] = false;
        return out;
    }
    const auto it = playDestinations_.constFind(pcId);
    if (it != playDestinations_.constEnd() && it->kind == QLatin1String("cast") &&
        !it->targetId.isEmpty()) {
        out[QStringLiteral("kind")] = QStringLiteral("cast");
        out[QStringLiteral("targetId")] = it->targetId;
        out[QStringLiteral("label")] = it->label.isEmpty() ? it->targetId : it->label;
        out[QStringLiteral("isNativeDish")] = false;
        if (const auto* ms = model_->multiStream(); ms != nullptr) {
            const auto snap = ms->snapshotFor(pcId);
            for (const auto& t : snap.castTargets) {
                if (t.id == it->targetId) {
                    out[QStringLiteral("label")] = t.name.isEmpty() ? t.id : t.name;
                    out[QStringLiteral("isNativeDish")] = t.nativeDish;
                    break;
                }
            }
        }
        return out;
    }
    out[QStringLiteral("kind")] = QStringLiteral("this_device");
    out[QStringLiteral("targetId")] = QString();
    out[QStringLiteral("label")] = tr("This PC");
    out[QStringLiteral("isNativeDish")] = false;
    return out;
}

void AppViewModel::setPlayDestination(const QString& pcId, const QString& kind,
                                      const QString& targetId, const QString& label) {
    if (pcId.isEmpty()) { return; }
    if (kind == QLatin1String("cast") && !targetId.isEmpty() && !isMoonlightHost(pcId)) {
        playDestinations_.insert(pcId, PlayDestinationChoice{QStringLiteral("cast"), targetId,
                                                             label.isEmpty() ? targetId : label});
    } else {
        playDestinations_.remove(pcId);
    }
    emit playDestinationChanged(pcId);
    emit screenStateChanged();
}

QVariantList AppViewModel::dedupedCastTargetsFor(const QString& pcId) const {
    const auto* ms = model_->multiStream();
    if (ms == nullptr) { return {}; }
    return castTargetsToVariantList(ms->dedupedCastTargetsFor(pcId, isMoonlightHost(pcId)));
}

void AppViewModel::setTvOverlayMode(const QString& pcId, const QString& mode) {
    if (auto* ms = model_->multiStream(); ms != nullptr) { ms->setTvOverlayMode(pcId, mode); }
}

void AppViewModel::pullCastStreamHere(const QString& pcId) { showScreenHere(pcId); }

void AppViewModel::moveScreenToDestination(const QString& pcId, const QString& kind,
                                           const QString& targetId) {
    if (pcId.isEmpty() || isMoonlightHost(pcId)) { return; }
    if (kind == QLatin1String("cast") && !targetId.isEmpty()) {
        setPlayDestination(pcId, QStringLiteral("cast"), targetId);
        showScreenOnCast(pcId, targetId);
    } else {
        setPlayDestination(pcId, QStringLiteral("this_device"));
        showScreenHere(pcId);
    }
}

QVariantMap AppViewModel::multiStreamInfoFor(const QString& pcId) const {
    const auto* ms = model_->multiStream();
    if (ms == nullptr) { return {}; }
    return multiStreamInfoToVariantMap(ms->multiStreamInfoFor(pcId, isMoonlightHost(pcId)));
}

QVariantMap AppViewModel::requestPlayOrJoin(const QString& pcId, const QString& appId) {
    auto* ms = model_->multiStream();
    const bool localPlayOnPc =
        playWindowOpen() && ((moonlightPlayOpen_ && moonlightPlayHostId_ == pcId) ||
                             (ms != nullptr && ms->playWindowView().pcId == pcId));
    const auto cta = ms != nullptr ? ms->deriveCtaFor(pcId, isMoonlightHost(pcId), localPlayOnPc)
                                   : dish::reducer::MultiStreamCtaProjection{};
    QVariantMap out;
    out[QStringLiteral("pcId")] = pcId;
    out[QStringLiteral("appId")] = appId;
    switch (cta.primary) {
    case dish::reducer::StreamCtaKind::Play:
        out[QStringLiteral("action")] = QStringLiteral("directPlay");
        if (!appId.isEmpty()) {
            playScreenApp(pcId, appId);
        } else {
            showScreenHere(pcId);
        }
        break;
    case dish::reducer::StreamCtaKind::ReturnToStream:
        // If user clicked a DIFFERENT app while already viewing this PC, switch to it cleanly.
        if (!appId.isEmpty()) {
            const QString curApp = moonlightPlayOpen_ && moonlightPlayHostId_ == pcId
                                       ? moonlightPlayAppId_
                                       : (ms != nullptr ? ms->playWindowView().appId : QString());
            if (curApp != appId) {
                out[QStringLiteral("action")] = QStringLiteral("directPlay");
                playScreenApp(pcId, appId);
                emit raisePlayWindowRequested();
                break;
            }
        }
        out[QStringLiteral("action")] = QStringLiteral("returnToStream");
        emit raisePlayWindowRequested();
        break;
    case dish::reducer::StreamCtaKind::JoinStream:
    case dish::reducer::StreamCtaKind::StartNewScreen:
        out[QStringLiteral("action")] = QStringLiteral("openJoinDialog");
        if (ms != nullptr) { ms->refreshDisplays(pcId); }
        break;
    case dish::reducer::StreamCtaKind::OpenRemote:
        // Launching a specific app while casting switches the app on the TV cleanly.
        if (!appId.isEmpty()) {
            out[QStringLiteral("action")] = QStringLiteral("directPlay");
            playScreenApp(pcId, appId);
        } else {
            out[QStringLiteral("action")] = QStringLiteral("openCompanionRemote");
        }
        break;
    case dish::reducer::StreamCtaKind::None:
    case dish::reducer::StreamCtaKind::LeaveStream:
    case dish::reducer::StreamCtaKind::PullHere:
    case dish::reducer::StreamCtaKind::StopCasting:
        out[QStringLiteral("action")] = QStringLiteral("directPlay");
        if (!appId.isEmpty()) {
            playScreenApp(pcId, appId);
        } else {
            showScreenHere(pcId);
        }
        break;
    }
    return out;
}

void AppViewModel::refreshDisplays(const QString& pcId) {
    if (auto* ms = model_->multiStream(); ms != nullptr) { ms->refreshDisplays(pcId); }
}

void AppViewModel::refreshRoster(const QString& pcId) {
    if (auto* ms = model_->multiStream(); ms != nullptr) { ms->refreshRoster(pcId); }
}

void AppViewModel::joinSharedStream(const QString& pcId, const QString& targetStreamId,
                                    const QString& /*appId*/) {
    if (moonlightPlayOpen_) { closePlayWindow(); }
    if (auto* ms = model_->multiStream(); ms != nullptr) {
        const QString displayId =
            ms->multiStreamInfoFor(pcId, isMoonlightHost(pcId)).otherActiveDisplayId;
        ms->joinSharedStream(pcId, displayId, targetStreamId);
    }
}

void AppViewModel::startVirtualDisplayStream(const QString& pcId, const QString& appId) {
    if (moonlightPlayOpen_) { closePlayWindow(); }
    if (auto* ms = model_->multiStream(); ms != nullptr) {
        ms->startVirtualDisplayStream(pcId, appId);
    }
}

void AppViewModel::startPhysicalDisplayStream(const QString& pcId, const QString& displayId,
                                              const QString& appId) {
    if (moonlightPlayOpen_) { closePlayWindow(); }
    if (auto* ms = model_->multiStream(); ms != nullptr) {
        ms->startPhysicalDisplayStream(pcId, displayId, appId);
    }
}

void AppViewModel::takeoverStreamAdmin(const QString& pcId, const QString& appId) {
    if (moonlightPlayOpen_) { closePlayWindow(); }
    if (auto* ms = model_->multiStream(); ms != nullptr) { ms->takeoverStreamAdmin(pcId, appId); }
}

void AppViewModel::leaveOwnStream(const QString& pcId) {
    if (isMoonlightHost(pcId)) {
        closePlayWindow();
        return;
    }
    playUi_.clearAll();
    if (auto* ms = model_->multiStream(); ms != nullptr) { ms->leaveOwnStream(pcId); }
    if (!pcId.isEmpty()) { model_->releaseAutoBoundControllers(pcId); }
}

void AppViewModel::setScreenAudioRouteV8(const QString& pcId, const QString& v8Route,
                                         const QString& audioSource) {
    if (isMoonlightHost(pcId)) {
        const bool mute = (v8Route == QLatin1String("off") || v8Route == QLatin1String("pc_only"));
        setScreenSoundLocalMuted(pcId, mute);
        return;
    }
    if (auto* ms = model_->multiStream(); ms != nullptr) {
        ms->setAudioRoute(pcId, v8Route, audioSource);
    }
}

void AppViewModel::setViewerInputPolicy(const QString& pcId, const QString& streamId,
                                        const QString& inputPolicy) {
    if (auto* ms = model_->multiStream(); ms != nullptr) {
        ms->setViewerInputPolicy(pcId, streamId, inputPolicy);
    }
}

void AppViewModel::setRosterPanicMute(const QString& pcId, bool paused) {
    if (auto* ms = model_->multiStream(); ms != nullptr) { ms->setRosterPanicMute(pcId, paused); }
}

void AppViewModel::removeViewerFromStream(const QString& pcId, const QString& streamId) {
    if (auto* ms = model_->multiStream(); ms != nullptr) {
        ms->removeViewerFromStream(pcId, streamId);
    }
}

bool AppViewModel::submitPairRelay(const QString& host, const QString& code, const QString& name) {
    const QString trimmedHost = host.trimmed();
    const QString trimmedCode = code.trimmed();
    if (trimmedHost.isEmpty()) { return false; }
    // Confirmation-gated action invoked ONLY after the user explicitly clicks
    // Pair in the Pair Relay confirmation dialog (never auto-invoked by URL).
    if (!trimmedCode.isEmpty()) {
        for (const auto& s : model_->wifi()->discoveredServers()) {
            if (s.ip == trimmedHost || s.id() == trimmedHost) {
                model_->wifi()->pairWithPin(s, trimmedCode);
                return true;
            }
        }
    }
    return addCustomConnectionAuto(trimmedHost, name, QStringLiteral("auto"));
}

QVariantList AppViewModel::controllerContextMenuItems(bool connected, bool bound, bool bindable,
                                                      bool registering, bool pathSupported,
                                                      bool directDesired,
                                                      bool claimInProgress) const {
    reducer::ControllerMenuState st;
    st.connected = connected;
    st.bound = bound;
    st.bindable = bindable;
    st.registering = registering;
    st.pathSupported = pathSupported;
    st.directDesired = directDesired;
    st.claimInProgress = claimInProgress;

    const auto items = reducer::deriveControllerContextMenu(st);
    QVariantList out;
    out.reserve(static_cast<qsizetype>(items.size()));
    for (const auto& item : items) {
        QVariantMap row;
        row[QStringLiteral("id")] = controllerActionToken(item.action);
        row[QStringLiteral("group")] = static_cast<int>(item.group);
        row[QStringLiteral("destructive")] = item.destructive;
        out.append(row);
    }
    return out;
}

QVariantList AppViewModel::bindingContextMenuItems(const QString& fixToken) const {
    reducer::BindingMenuState st;
    st.fix = bindingFixFromToken(fixToken);
    const auto items = reducer::deriveBindingContextMenu(st);
    QVariantList out;
    out.reserve(static_cast<qsizetype>(items.size()));
    for (const auto& item : items) {
        QVariantMap row;
        row[QStringLiteral("id")] = bindingActionToken(item.action);
        row[QStringLiteral("group")] = static_cast<int>(item.group);
        row[QStringLiteral("destructive")] = item.destructive;
        out.append(row);
    }
    return out;
}

QVariantList AppViewModel::pcContextMenuItems(bool paired, bool liveLink, bool connecting,
                                              bool pairing, bool needsPairing, bool serverBusy,
                                              bool isMoonlight, bool canOpenDetail) const {
    reducer::PcMenuState st;
    st.paired = paired;
    st.liveLink = liveLink;
    st.connecting = connecting;
    st.pairing = pairing;
    st.needsPairing = needsPairing;
    st.serverBusy = serverBusy;
    st.isMoonlight = isMoonlight;
    st.canOpenDetail = canOpenDetail;

    const auto items = reducer::derivePcContextMenu(st);
    QVariantList out;
    out.reserve(static_cast<qsizetype>(items.size()));
    for (const auto& item : items) {
        QVariantMap row;
        row[QStringLiteral("id")] = pcActionToken(item.action);
        row[QStringLiteral("group")] = static_cast<int>(item.group);
        row[QStringLiteral("destructive")] = item.destructive;
        out.append(row);
    }
    return out;
}

bool AppViewModel::requestWindowClose() {
    return model_->background()->closeRequested() == reducer::WindowCloseAction::HideToBackground;
}

void AppViewModel::setWindowVisible(bool visible) {
    model_->background()->setWindowVisible(visible);
    if (windowVisible_ == visible) { return; }
    windowVisible_ = visible;
    updateTelemetryTimerState();
}

void AppViewModel::setTelemetryActive(bool active) {
    if (telemetryActive_ == active) { return; }
    telemetryActive_ = active;
    updateTelemetryTimerState();
}

void AppViewModel::updateTelemetryTimerState() {
    const bool shouldRun = windowVisible_ && telemetryActive_;
    if (shouldRun == telemetryTimer_->isActive()) { return; }
    if (shouldRun) {
        onTelemetryTick();
        telemetryTimer_->start();
    } else {
        telemetryTimer_->stop();
    }
}

int AppViewModel::keepAwakeMode() const {
    return keepAwakeModeToInt(model_->keepAwakeStore()->mode());
}

void AppViewModel::setKeepAwakeMode(int mode) {
    model_->keepAwakeStore()->setMode(keepAwakeModeFromInt(mode));
}

int AppViewModel::keepAwakeTimeoutMinutes() const {
    return model_->keepAwakeStore()->idleTimeoutMinutes();
}

void AppViewModel::setKeepAwakeTimeoutMinutes(int minutes) {
    model_->keepAwakeStore()->setIdleTimeoutMinutes(minutes);
}

bool AppViewModel::keepDisplayAwake() const { return model_->keepAwakeStore()->keepDisplayAwake(); }

void AppViewModel::setKeepDisplayAwake(bool enabled) {
    model_->keepAwakeStore()->setKeepDisplayAwake(enabled);
}

QString AppViewModel::appVersion() const { return QStringLiteral(DISH_VERSION); }

bool AppViewModel::onboardingNeeded() const {
    return !model_->onboardingStore()->welcomeCompleted();
}

QString AppViewModel::donateSponsorsUrl() const {
    return QStringLiteral("https://github.com/sponsors/TinkerNorth");
}
QString AppViewModel::donateKofiUrl() const {
    return QStringLiteral("https://ko-fi.com/tinkernorth");
}
QString AppViewModel::donateBmacUrl() const {
    return QStringLiteral("https://buymeacoffee.com/tinkernorth");
}

// ── Deadzone settings ───────────────────────────────────────────────────────

QVariantList AppViewModel::deadzoneDevices() const {
    return deadzoneDeviceRows(model_->bridge(), model_->deadzoneRepository(),
                              model_->motionEnabledStore());
}

void AppViewModel::setDeadzones(const QString& deviceId, int stickFlat, int triggerFlat) {
    const input::deadzone::Deadzones dz{static_cast<std::int16_t>(stickFlat),
                                        static_cast<std::uint8_t>(triggerFlat)};
    // Persisting AND pushing into the live processor is what lets a slider move
    // re-tune the hot path without a re-attach.
    model_->deadzoneRepository()->setDeadzones(deviceId, dz);
    model_->applyDeadzones(deviceId, dz);
    emitDeadzonesIfChanged();
}

void AppViewModel::setMotionEnabled(const QString& deviceId, bool enabled) {
    const QString live = resolveLiveSlotId(deviceId);
    const QString target = live.isEmpty() ? deviceId : live;
    model_->motionEnabledStore()->setEnabled(target.toStdString(), enabled);
    if (target != deviceId) {
        model_->motionEnabledStore()->setEnabled(deviceId.toStdString(), enabled);
    }
    emitDeadzonesIfChanged();
}

// ── Configure-controls (raw-joystick remap) ──────────────────────────────────

QVariantMap AppViewModel::slotRemap(const QString& slotId) const {
    QVariantMap out;
    const auto vidPid = resolveSlotVidPid(model_, slotId);
    if (!vidPid.has_value()) { return out; }
    const auto [vendorId, productId] = *vidPid;
    const input::JoystickRemap r = model_->remapFor(vendorId, productId);

    // Button values are raw source-button indices, -1 meaning unassigned.
    using Btn = input::RemapButton;
    const auto btn = [&](Btn b) { return r.buttons[static_cast<int>(b)]; };
    out[QStringLiteral("a")] = btn(Btn::A);
    out[QStringLiteral("b")] = btn(Btn::B);
    out[QStringLiteral("x")] = btn(Btn::X);
    out[QStringLiteral("y")] = btn(Btn::Y);
    out[QStringLiteral("dpadUp")] = btn(Btn::DpadUp);
    out[QStringLiteral("dpadDown")] = btn(Btn::DpadDown);
    out[QStringLiteral("dpadLeft")] = btn(Btn::DpadLeft);
    out[QStringLiteral("dpadRight")] = btn(Btn::DpadRight);
    out[QStringLiteral("leftShoulder")] = btn(Btn::LeftShoulder);
    out[QStringLiteral("rightShoulder")] = btn(Btn::RightShoulder);
    out[QStringLiteral("back")] = btn(Btn::Back);
    out[QStringLiteral("start")] = btn(Btn::Start);
    out[QStringLiteral("leftThumb")] = btn(Btn::LeftThumb);
    out[QStringLiteral("rightThumb")] = btn(Btn::RightThumb);
    out[QStringLiteral("leftStickX")] = r.leftStickX;
    out[QStringLiteral("leftStickY")] = r.leftStickY;
    out[QStringLiteral("rightStickX")] = r.rightStickX;
    out[QStringLiteral("rightStickY")] = r.rightStickY;
    out[QStringLiteral("leftTrigger")] = triggerSourceToMap(r.leftTrigger);
    out[QStringLiteral("rightTrigger")] = triggerSourceToMap(r.rightTrigger);
    out[QStringLiteral("hatIndex")] = r.hatIndex;
    out[QStringLiteral("invertLeftY")] = r.invertLeftY;
    out[QStringLiteral("invertRightY")] = r.invertRightY;
    return out;
}

void AppViewModel::assignSlotInput(const QString& slotId, const QString& target, int kind,
                                   int index) {
    const auto vidPid = resolveSlotVidPid(model_, slotId);
    if (!vidPid.has_value()) { return; }
    const auto tgt = remapTargetFromString(target);
    if (!tgt.has_value()) { return; } // unknown target, forward-compat no-op
    const auto [vendorId, productId] = *vidPid;
    // Persisting pushes into the bridge, so it takes effect on the next report.
    const input::JoystickRemap next =
        input::withAssignment(model_->remapFor(vendorId, productId), *tgt, kind, index);
    model_->setJoystickRemap(vendorId, productId, next);
}

void AppViewModel::setSlotInvert(const QString& slotId, const QString& which, bool on) {
    const auto vidPid = resolveSlotVidPid(model_, slotId);
    if (!vidPid.has_value()) { return; }
    std::optional<input::InvertTarget> inv;
    if (which == QLatin1String("leftY")) {
        inv = input::InvertTarget::LeftY;
    } else if (which == QLatin1String("rightY")) {
        inv = input::InvertTarget::RightY;
    }
    if (!inv.has_value()) { return; } // unknown flag, no-op
    const auto [vendorId, productId] = *vidPid;
    const input::JoystickRemap next =
        input::withInvert(model_->remapFor(vendorId, productId), *inv, on);
    model_->setJoystickRemap(vendorId, productId, next);
}

void AppViewModel::resetSlotRemap(const QString& slotId) {
    const auto vidPid = resolveSlotVidPid(model_, slotId);
    if (!vidPid.has_value()) { return; }
    const auto [vendorId, productId] = *vidPid;
    model_->clearJoystickRemap(vendorId, productId);
}

void AppViewModel::startInputCapture(const QString& slotId) {
    captureMode_.startCapture(slotId);
    syncInputOwnership();
}

void AppViewModel::stopInputCapture() {
    captureMode_.stopCapture();
    syncInputOwnership();
}

// ── Bluetooth radio ─────────────────────────────────────────────────────────

void AppViewModel::refreshBluetoothState() {
    if (auto* bt = model_->bluetoothRadio(); bt != nullptr) { bt->refresh(); }
}

void AppViewModel::openBluetoothSettings() {
    // Routed through the same sink as every other external open, so a failure
    // raises the standard toast.
    openExternalUrl(QStringLiteral("ms-settings:bluetooth"));
}

// ── Capabilities ────────────────────────────────────────────────────────────

const models::ControllerSlot* AppViewModel::slotById(const QString& slotId) const {
    for (const auto& s : model_->state().slotList) {
        if (s.id == slotId) { return &s; }
    }
    return nullptr;
}

bool AppViewModel::catalogResolvedFor(const QString& hostId) const {
    return model_->hasCatalogFor(hostId);
}

QVariantList AppViewModel::capabilityForCandidate(const QString& slotId, int type,
                                                  const QString& hostKind, const QString& hostId,
                                                  const QString& desiredPath, bool motionOn,
                                                  bool rumbleOn, int touchpadMode, bool micOn,
                                                  bool speakerOn) const {
    CapabilityQueryContext ctx;
    ctx.slot = slotById(slotId);
    if (ctx.slot != nullptr) {
        const auto hw = model_->slotHardware(slotId);
        ctx.hw.hasTriggerRumble = hw.hasTriggerRumble;
        ctx.hw.hasTriggerEffects = hw.hasTriggerEffects;
        ctx.hw.hasPlayerLeds = hw.hasPlayerLeds;
        ctx.hw.hasExtendedButtons = hw.hasExtendedButtons;
        ctx.hw.hasMicLed = hw.hasMicLed;
        ctx.hw.sdlEffects = hw.sdlEffects;
        ctx.hw.hasMic = model_->slotCarriesMicSource(slotId);
        ctx.hw.hasSpeaker = model_->slotCarriesSpeakerSink(slotId);
        ctx.hw.hasHapticAudio = model_->slotCarriesHapticSink(slotId);
    }
    ctx.globalMotionOn = model_->featureSettings()->motionForwardingEnabled();
    ctx.globalRumbleOn = model_->featureSettings()->rumbleForwardingEnabled();
    ctx.globalTouchpadOn = model_->featureSettings()->touchpadForwardingEnabled();
    ctx.globalLightbarOn = model_->featureSettings()->lightbarFollowGame();
    ctx.hostKind = hostKind;
    ctx.hostId = hostId;
    ctx.type = type;
    ctx.desiredPath = desiredPath;
    if (hostKind != QLatin1String("moonlight") && hostKind != QLatin1String("bluetooth")) {
        ctx.hostResolved = model_->hasCatalogFor(hostId);
        if (ctx.hostResolved) { ctx.hostFeatures = model_->catalogHostFeatures(hostId); }
        ctx.hostAudio = model_->hostControllerAudioFor(hostId);
        ctx.typeDto = model_->catalogTypeFor(hostId, type);
    }
    ctx.userMotionOn = motionOn;
    ctx.userRumbleOn = rumbleOn;
    ctx.userLightbarOn = lightbarEnabledFor(slotId);
    ctx.userMicOn = micOn;
    ctx.userSpeakerOn = speakerOn;
    ctx.userTouchpadMode = touchpadMode;
    return buildCapabilityRows(ctx, /*canonical=*/false);
}

QVariantList AppViewModel::typeFeatureSummary(const QString& hostId, int type) const {
    return buildTypeFeatureSummary(model_->catalogTypeFor(hostId, type));
}

QVariantList AppViewModel::canonicalCapabilityForCandidate(
    const QString& slotId, int type, const QString& hostKind, const QString& hostId,
    const QString& desiredPath, bool motionOn, bool rumbleOn, int touchpadMode, bool micOn,
    bool speakerOn) const {
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    CapabilityQueryContext ctx;
    ctx.slot = slotById(target);
    if (ctx.slot != nullptr) {
        const auto hw = model_->slotHardware(target);
        ctx.hw.hasTriggerRumble = hw.hasTriggerRumble;
        ctx.hw.hasTriggerEffects = hw.hasTriggerEffects;
        ctx.hw.hasPlayerLeds = hw.hasPlayerLeds;
        ctx.hw.hasExtendedButtons = hw.hasExtendedButtons;
        ctx.hw.hasMicLed = hw.hasMicLed;
        ctx.hw.sdlEffects = hw.sdlEffects;
        ctx.hw.hasMic = model_->slotCarriesMicSource(target);
        ctx.hw.hasSpeaker = model_->slotCarriesSpeakerSink(target);
        ctx.hw.hasHapticAudio = model_->slotCarriesHapticSink(target);
    }
    ctx.globalMotionOn = model_->featureSettings()->motionForwardingEnabled();
    ctx.globalRumbleOn = model_->featureSettings()->rumbleForwardingEnabled();
    ctx.globalTouchpadOn = model_->featureSettings()->touchpadForwardingEnabled();
    ctx.globalLightbarOn = model_->featureSettings()->lightbarFollowGame();
    ctx.hostKind = hostKind;
    ctx.hostId = hostId;
    ctx.type = type;
    ctx.desiredPath = desiredPath;
    if (hostKind != QLatin1String("moonlight") && hostKind != QLatin1String("bluetooth")) {
        ctx.hostResolved = model_->hasCatalogFor(hostId);
        if (ctx.hostResolved) { ctx.hostFeatures = model_->catalogHostFeatures(hostId); }
        ctx.hostAudio = model_->hostControllerAudioFor(hostId);
        ctx.typeDto = model_->catalogTypeFor(hostId, type);
    }
    ctx.userMotionOn = motionOn;
    ctx.userRumbleOn = rumbleOn;
    ctx.userLightbarOn = lightbarEnabledFor(target);
    ctx.userMicOn = micOn;
    ctx.userSpeakerOn = speakerOn;
    ctx.userTouchpadMode = touchpadMode;
    return buildCapabilityRows(ctx, /*canonical=*/true);
}

// ── Host slot accounting ────────────────────────────────────────────────────

int AppViewModel::hostBoundSlotCount(const QString& connectionId) const {
    if (connectionId.isEmpty()) { return 0; }
    if (isMoonlightHost(connectionId)) { return model_->moonlight()->boundSlotCount(connectionId); }
    // A refused binding stays editable. Only the pads the PC kept occupy slots.
    if (const auto* conn = model_->wifi()->get(connectionId)) { return conn->ownSlots(); }
    return 0;
}

int AppViewModel::hostSlotCapacity() const { return reducer::kDefaultSatelliteMaxControllers; }

int AppViewModel::hostSlotCapacityFor(const QString& connectionId) const {
    if (connectionId.isEmpty()) { return reducer::kDefaultSatelliteMaxControllers; }
    if (isMoonlightHost(connectionId)) { return reducer::kMoonlightMaxControllers; }
    if (const auto* conn = model_->wifi()->get(connectionId)) { return conn->maxControllers(); }
    return reducer::kDefaultSatelliteMaxControllers;
}

int AppViewModel::hostOtherSlotCount(const QString& connectionId) const {
    if (connectionId.isEmpty() || isMoonlightHost(connectionId)) { return 0; }
    if (const auto* conn = model_->wifi()->get(connectionId)) { return conn->otherSlots(); }
    return 0;
}

QString AppViewModel::displacedSlotName(const QString& connectionId) const {
    if (hostBoundSlotCount(connectionId) < hostSlotCapacityFor(connectionId)) { return {}; }
    for (const auto& s : model_->state().slotList) {
        if (s.boundConnectionId.has_value() && *s.boundConnectionId == connectionId) {
            return s.name;
        }
    }
    return {};
}

bool AppViewModel::hasPerPcEmulateMemory(const QString& connectionId, const QString& slotId) const {
    if (connectionId.isEmpty() || slotId.isEmpty()) { return false; }
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    if (model_->typeStore()
            ->typeFor(connectionId.toStdString(), target.toStdString())
            .has_value()) {
        return true;
    }
    return target != slotId && model_->typeStore()
                                   ->typeFor(connectionId.toStdString(), slotId.toStdString())
                                   .has_value();
}

QVariantList AppViewModel::unifiedPcCards() const {
    std::vector<reducer::DiscoveredEndpoint> raw;
    const auto satRows = model_->connections()->connections().value();
    for (const auto& r : satRows) {
        const QString id = QString::fromStdString(r.id);
        if (!model_->wifi()->hasPersistedPairing(id)) { continue; }
        reducer::DiscoveredEndpoint ep{};
        ep.id = r.id;
        ep.name = r.label;
        ep.ipv4 = r.ip;
        ep.macAddress = macAddressForPc(id).toStdString();
        ep.protocol = net::HostProtocolKind::Satellite;
        ep.vendor = moonlight::HostVendor::Satellite;
        ep.paired = true;
        ep.online =
            (r.live != reducer::UiLinkState::Saved && r.live != reducer::UiLinkState::Stale);
        raw.push_back(std::move(ep));
    }
    for (const auto& mRow : model_->moonlight()->hostRows()) {
        reducer::DiscoveredEndpoint ep{};
        ep.id = mRow.id.toStdString();
        ep.name = mRow.name.toStdString();
        ep.ipv4 = mRow.ip.toStdString();
        ep.macAddress = macAddressForPc(mRow.id).toStdString();
        ep.vendor = moonlight::parseVendorWireToken(mRow.vendorToken.toStdString());
        ep.protocol = ep.vendor == moonlight::HostVendor::Punktfunk
                          ? net::HostProtocolKind::Punktfunk
                          : net::HostProtocolKind::GameStream;
        ep.paired = mRow.paired;
        ep.online = mRow.discovered;
        raw.push_back(std::move(ep));
    }
    const auto unified = reducer::deduplicateHosts(raw);
    QVariantList out;
    out.reserve(static_cast<qsizetype>(unified.size()));
    for (const auto& card : unified) {
        QVariantMap detail = pcDetail(QString::fromStdString(card.primaryId));
        if (detail.isEmpty()) { continue; }
        detail[QStringLiteral("hasMultipleProtocols")] = card.hasMultipleProtocols();
        QStringList altIds;
        for (const auto& ep : card.endpoints) {
            if (ep.id != card.primaryId) { altIds.append(QString::fromStdString(ep.id)); }
        }
        detail[QStringLiteral("alternateHostIds")] = altIds;
        out.append(std::move(detail));
    }
    return out;
}

int AppViewModel::countDirectProblemsForSlot(const models::ControllerSlot& slot,
                                             const QString& hostKind, const QString& hostId,
                                             int type) const {
    if (slot.bluetooth || !slot.pathSupported || slot.usbDirect || hostId.isEmpty()) { return 0; }
    const bool motionOn = motionEnabledFor(slot.id);
    const bool rumbleOn = rumbleEnabledFor(slot.id);
    const bool micOn = micEnabledFor(slot.id);
    const bool speakerOn = speakerEnabledFor(slot.id);
    int tpMode = 1;
    if (steamTrackpadsFor(slot.id) != QLatin1String("none")) {
        tpMode = trackpadPickDraftModeFor(slot.id);
    } else {
        const QString modeStr = touchpadModeFor(hostId);
        tpMode = modeStr == QLatin1String("off") ? 0 : modeStr == QLatin1String("mouse") ? 2 : 1;
    }
    const QVariantList stdRows =
        canonicalCapabilityForCandidate(slot.id, type, hostKind, hostId, QStringLiteral("standard"),
                                        motionOn, rumbleOn, tpMode, micOn, speakerOn);
    const QVariantList directRows =
        canonicalCapabilityForCandidate(slot.id, type, hostKind, hostId, QStringLiteral("direct"),
                                        motionOn, rumbleOn, tpMode, micOn, speakerOn);
    int count = 0;
    const qsizetype n = std::min(stdRows.size(), directRows.size());
    for (qsizetype i = 0; i < n; ++i) {
        const QVariantMap s = stdRows.at(i).toMap();
        const QVariantMap d = directRows.at(i).toMap();
        if (s.value(QStringLiteral("verdict")).toString() == QLatin1String("unavailable") &&
            s.value(QStringLiteral("failingLayer")).toString() == QLatin1String("link") &&
            d.value(QStringLiteral("verdict")).toString() == QLatin1String("available")) {
            ++count;
        }
    }
    return count;
}

QVariantMap AppViewModel::bindingRates(const QString& slotId) const {
    const auto* slot = slotById(slotId);
    return slot != nullptr ? buildBindingRates(*slot) : QVariantMap{};
}

QVariantList AppViewModel::bindingCards() const {
    QVariantList out;
    const auto satRows = model_->connections()->connections().value();
    const auto moonRows = model_->moonlight()->hostRows();
    const auto moonActive = model_->moonlight()->activeBindings();

    for (const auto& slot : model_->state().slotList) {
        const QString moonHost = model_->moonlight()->boundHostFor(slot.id);
        const bool isMoon = !moonHost.isEmpty();
        const QString boundId = isMoon ? moonHost : slot.boundConnectionId.value_or(QString());
        if (boundId.isEmpty()) { continue; }

        BindingCardInput in;
        in.slot = slot;
        in.isMoonlight = isMoon;
        in.boundConnectionId = boundId;
        in.emulateName = slot.emulateName;
        in.maxSlots =
            isMoon ? reducer::kMoonlightMaxControllers : reducer::kDefaultSatelliteMaxControllers;

        if (isMoon) {
            in.destLabel = moonlightHostLabel(moonRows, moonHost);
            in.moonlightSessionState = moonlightSessionState(moonHost, slot.id);
            in.moonlightBindingType = moonlightBindingType(slot.id);
            for (const auto& ab : moonActive) {
                if (ab.slotId == slot.id && QString::fromStdString(ab.hostId) == moonHost) {
                    in.slotNumber = ab.controllerNumber + 1;
                    break;
                }
            }
        } else {
            const std::string boundStd = boundId.toStdString();
            for (const auto& r : satRows) {
                if (r.id == boundStd) {
                    in.satRow = &r;
                    break;
                }
            }
            in.destLabel = in.satRow != nullptr
                               ? QString::fromStdString(in.satRow->label)
                               : (slot.boundStatus.has_value() ? slot.boundStatus->label : boundId);
            if (in.satRow != nullptr) {
                in.maxSlots = in.satRow->maxControllers;
                if (in.satRow->latencySamples > 0) {
                    in.latencyText = QString::fromStdString(
                        reducer::formatLatencyMs(in.satRow->latencyOneWayMs));
                }
            }
            const auto* conn = model_->wifi()->get(boundId);
            if (conn != nullptr) {
                in.maxSlots = conn->maxControllers();
                if (const auto desc = conn->descriptorFor(slot.id)) {
                    in.slotNumber = desc->ctrlIdx + 1;
                }
            }
            if (in.emulateName.isEmpty()) {
                const int resolvedType = model_->currentTypeFor(slot.id);
                in.emulateName =
                    catalogTypeName(model_->pickableTypesForConnection(boundId), resolvedType);
            }
            const auto registration = slot.bindingStatus();
            const bool claimInProgress = reducer::slotPathSwitching(
                slot.pathPhase, slot.desiredPath, slot.usbDirect, slot.liveRates.directPollHz,
                slot.directFailure.has_value(), slot.waitingForController);
            const bool satBackendDown = in.satRow != nullptr && !in.satRow->backendAvailable;
            const bool slotFull = registration == reducer::BindingStatus::Full ||
                                  (in.satRow != nullptr && in.satRow->serverBusy);
            const bool checking = slot.registering || claimInProgress ||
                                  registration == reducer::BindingStatus::Pending;
            const bool live = registration == reducer::BindingStatus::Confirmed && !checking &&
                              !satBackendDown && !slotFull;
            in.directProblemCount =
                live ? countDirectProblemsForSlot(slot, QStringLiteral("satellite"), boundId,
                                                  model_->currentTypeFor(slot.id))
                     : 0;
            in.mouseOffProblem =
                in.satRow != nullptr &&
                in.satRow->mouseControlStatus == reducer::MouseControlStatus::DisabledByHost &&
                touchpadModeFor(boundId) == QLatin1String("mouse") && slot.capabilities.hasTouchpad;
        }
        out.append(buildBindingCard(in));
    }
    return out;
}

QVariantList AppViewModel::controllerCards() const {
    QVariantList out;
    const auto satRows = model_->connections()->connections().value();
    const auto moonRows = model_->moonlight()->hostRows();

    for (const auto& slot : model_->state().slotList) {
        const auto hw = model_->slotHardware(slot.id);
        const QString moonHost = model_->moonlight()->boundHostFor(slot.id);
        const bool isMoon = !moonHost.isEmpty();
        const QString boundId = isMoon ? moonHost : slot.boundConnectionId.value_or(QString());

        ControllerCardInput in;
        in.slot = slot;
        in.hasTriggerRumble = hw.hasTriggerRumble;
        in.hasTriggerEffects = hw.hasTriggerEffects;
        in.hasMic = model_->slotCarriesMicSource(slot.id);
        in.hasSpeaker = model_->slotCarriesSpeakerSink(slot.id);
        in.hasHapticSink = model_->slotCarriesHapticSink(slot.id);
        in.isMoonlight = isMoon;
        in.boundConnectionId = boundId;

        if (!boundId.isEmpty()) {
            if (isMoon) {
                in.boundLabel = moonlightHostLabel(moonRows, moonHost);
                in.moonlightSessionState = moonlightSessionState(moonHost, slot.id);
            } else {
                const std::string boundStd = boundId.toStdString();
                for (const auto& r : satRows) {
                    if (r.id == boundStd) {
                        in.satRow = &r;
                        break;
                    }
                }
                in.boundLabel =
                    in.satRow != nullptr
                        ? QString::fromStdString(in.satRow->label)
                        : (slot.boundStatus.has_value() ? slot.boundStatus->label : boundId);
                in.directProblemCount = countDirectProblemsForSlot(
                    slot, QStringLiteral("satellite"), boundId, model_->currentTypeFor(slot.id));
            }
        }
        out.append(buildControllerCard(in));
    }
    return out;
}

QVariantMap AppViewModel::pcTelemetry(const QString& pcId) const {
    if (pcId.isEmpty()) { return {}; }
    if (isMoonlightHost(pcId)) {
        for (const auto& row : model_->moonlight()->hostRows()) {
            if (row.id != pcId) { continue; }
            return buildMoonlightPcTelemetry(row, moonlightSessionState(pcId, QString()),
                                             model_->moonlight()->boundSlotCount(pcId),
                                             model_->moonlight()->serverAppVersion(pcId));
        }
        return {};
    }
    const auto* conn = model_->wifi()->get(pcId);
    return conn != nullptr ? buildSatellitePcTelemetry(*conn) : QVariantMap{};
}

QVariantMap AppViewModel::editConnectionAddress(const QString& pcId, const QString& address,
                                                int udpPort) {
    QVariantMap out;
    if (pcId.isEmpty()) {
        out[QStringLiteral("ok")] = false;
        out[QStringLiteral("newId")] = QString();
        out[QStringLiteral("errorToken")] = QStringLiteral("notFound");
        return out;
    }
    if (isMoonlightHost(pcId)) {
        const auto res = model_->moonlight()->editHostAddress(pcId, address);
        if (res.ok) { reattachMoonlightBindings(); }
        out[QStringLiteral("ok")] = res.ok;
        out[QStringLiteral("newId")] = res.newId;
        out[QStringLiteral("errorToken")] = res.errorToken;
        return out;
    }
    QStringList boundSlots;
    const auto currentBindings = model_->hub()->bindings();
    for (auto it = currentBindings.cbegin(); it != currentBindings.cend(); ++it) {
        if (it.value() == pcId) { boundSlots.append(it.key()); }
    }
    const auto res = model_->wifi()->editRememberedAddress(pcId, address, udpPort);
    if (res.ok && !res.newId.isEmpty() && res.newId != pcId) {
        for (const QString& slotId : boundSlots) { model_->hub()->bind(slotId, res.newId); }
        avSettings_.migratePcId(pcId, res.newId);
    }
    out[QStringLiteral("ok")] = res.ok;
    out[QStringLiteral("newId")] = res.newId;
    out[QStringLiteral("errorToken")] = res.errorToken;
    return out;
}

QVariantMap AppViewModel::pcDetail(const QString& pcId) const {
    if (pcId.isEmpty()) { return {}; }

    for (const auto& row : model_->moonlight()->hostRows()) {
        if (row.id != pcId) { continue; }
        MoonlightPcDetailInput in;
        in.row = row;
        in.sessionToken = moonlightSessionState(pcId, QString());
        in.trustToken = moonlightTrust(pcId);
        in.runningAppName = moonlightRunningAppName(pcId);
        in.refusalMessage = moonlightRefusalMessage(pcId);
        in.ownSlots = model_->moonlight()->boundSlotCount(pcId);
        in.remembered = model_->moonlight()->rememberedHostInfo(pcId);
        for (const auto& s : model_->state().slotList) {
            if (model_->moonlight()->boundHostFor(s.id) == pcId) {
                QVariantMap b;
                b[QStringLiteral("slotId")] = s.id;
                b[QStringLiteral("name")] = s.name;
                b[QStringLiteral("emulateName")] = s.emulateName;
                b[QStringLiteral("usbDirect")] = s.usbDirect;
                b[QStringLiteral("bluetooth")] = s.bluetooth;
                in.boundControllers.append(b);
            }
        }
        in.webUiUrl = pcWebUiUrl(row.id);
        in.macAddress = macAddressForPc(row.id);
        in.canWake = canWakePc(row.id);
        return buildMoonlightPcDetail(in);
    }

    const auto satRows = model_->connections()->connections().value();
    for (const auto& r : satRows) {
        if (QString::fromStdString(r.id) != pcId) { continue; }
        const auto* conn = model_->wifi()->get(pcId);
        const int ownSlots = hostBoundSlotCount(pcId);
        SatellitePcDetailInput in;
        in.row = r;
        in.ownSlots = ownSlots;
        for (const auto& s : model_->state().slotList) {
            if (s.boundConnectionId.has_value() && *s.boundConnectionId == pcId) {
                QVariantMap b;
                b[QStringLiteral("slotId")] = s.id;
                b[QStringLiteral("name")] = s.name;
                b[QStringLiteral("emulateName")] = s.emulateName;
                b[QStringLiteral("usbDirect")] = s.usbDirect;
                b[QStringLiteral("bluetooth")] = s.bluetooth;
                in.boundControllers.append(b);
            }
        }
        for (const auto& rem : model_->wifi()->remembered()) {
            if (rem.id == pcId) {
                in.isRemembered = true;
                in.rememberedHostname = rem.hostname;
                in.rememberedHttpPort = rem.httpPort;
                break;
            }
        }
        in.hostMic = conn != nullptr && conn->hostMicAvailable();
        in.hostSpeaker = conn != nullptr && conn->hostSpeakerAvailable();
        in.hostHapticAudio = conn != nullptr && conn->hostHapticAudioAvailable();
        in.hasPersistedPairing = model_->wifi()->hasPersistedPairing(pcId);
        in.macAddress = macAddressForPc(pcId);
        in.canWake = canWakePc(pcId);
        return buildSatellitePcDetail(in);
    }

    if (const auto target = model_->wifi()->resolveServerTarget(pcId); target.has_value()) {
        return buildDiscoveredSatellitePcDetail(pcId, *target);
    }
    return {};
}

QVariantMap AppViewModel::slotDetail(const QString& slotId) const {
    const QString liveId = resolveLiveSlotId(slotId);
    const QString resolved = liveId.isEmpty() ? slotId : liveId;
    const auto* slot = slotById(resolved);
    if (slot == nullptr) { return {}; }
    const QString moonHost = model_->moonlight()->boundHostFor(slot->id);
    const bool isMoon = !moonHost.isEmpty();
    const QString boundId = isMoon ? moonHost : slot->boundConnectionId.value_or(QString());
    const auto hw = model_->slotHardware(slot->id);

    SlotDetailInput in;
    in.slot = *slot;
    in.isMoonlight = isMoon;
    in.boundConnectionId = boundId;
    if (isMoon) {
        in.boundLabel = moonlightHostLabel(model_->moonlight()->hostRows(), moonHost);
        in.boundLive = moonlightSessionState(moonHost, slot->id) == QLatin1String("live");
    } else if (slot->boundStatus.has_value()) {
        in.boundLabel = slot->boundStatus->label;
        in.boundLive = slot->bindingStatus() == reducer::BindingStatus::Confirmed;
    }
    in.hasTriggerRumble = hw.hasTriggerRumble;
    in.hasTriggerEffects = hw.hasTriggerEffects;
    in.hasPlayerLeds = hw.hasPlayerLeds;
    in.hasExtendedButtons = hw.hasExtendedButtons;
    in.hasMic = model_->slotCarriesMicSource(slot->id);
    in.hasSpeaker = model_->slotCarriesSpeakerSink(slot->id);
    in.hasHapticAudio = model_->slotCarriesHapticSink(slot->id);
    in.steamTrackpads = steamTrackpadsFor(slot->id);
    in.trackpadPick = trackpadPickFor(slot->id);
    in.trackpadPickChoices = trackpadPickChoicesFor(slot->id);
    in.touchpadMode = boundId.isEmpty() ? QStringLiteral("pad") : touchpadModeFor(boundId);
    in.motionOn = motionEnabledFor(slot->id);
    in.rumbleOn = rumbleEnabledFor(slot->id);
    in.lightbarOn = lightbarEnabledFor(slot->id);
    in.micOn = micEnabledFor(slot->id);
    in.speakerOn = speakerEnabledFor(slot->id);
    return buildSlotDetail(in);
}

QString AppViewModel::slotPathPhase(const QString& slotId) const {
    const QString liveId = resolveLiveSlotId(slotId);
    const QString resolved = liveId.isEmpty() ? slotId : liveId;
    const auto* slot = slotById(resolved);
    if (slot == nullptr) { return QStringLiteral("routed"); }
    return tokens::pathPhaseToken(slot->pathPhase);
}

QVariantMap AppViewModel::sessionHeaderSummary() const {
    return buildSessionHeaderSummary(unifiedPcCards(), streamingSlotCount_,
                                     model_->moonlight()->hasActiveSession(), keepAwakeReach_);
}

bool AppViewModel::customConnectionBusy() const {
    return model_->connections()->customConnectionBusy();
}

void AppViewModel::cancelCustomConnection() { model_->connections()->cancelCustomConnection(); }

bool AppViewModel::addManualSatellite(const QString& ip, const QString& name, int udpPort) {
    return addCustomConnection(QStringLiteral("satellite"), ip, name, udpPort);
}

bool AppViewModel::addCustomConnection(const QString& transport, const QString& address,
                                       const QString& name, int udpPort) {
    return model_->connections()->addCustomConnection(transport, address, name, udpPort);
}

// ── Binding-draft helpers ───────────────────────────────────────────────────

QString AppViewModel::resolveSlotIdForBind(const QString& slotId) const {
    return resolveLiveSlotIdInternal(slotId, /*requireBindable=*/true, /*preferDirectTwin=*/true);
}

QVariantList AppViewModel::destinationCandidatesForSlot(const QString& slotId) const {
    QVariantList out;
    const QString liveId = resolveLiveSlotId(slotId);
    const QString target = liveId.isEmpty() ? slotId : liveId;
    const auto* slot = slotById(target);
    const QString boundMoonId = model_->moonlight()->boundHostFor(target);
    const QString boundSatId = boundMoonId.isEmpty() && slot != nullptr
                                   ? slot->boundConnectionId.value_or(QString())
                                   : QString();

    const auto satRows = model_->connections()->connections().value();
    for (const auto& r : satRows) {
        const QString id = QString::fromStdString(r.id);
        const auto* conn = model_->wifi()->get(id);
        const bool isOwnBinding = !boundSatId.isEmpty() && boundSatId == id;
        bool boundElsewhere = false;
        if (!r.boundSlotId.empty()) {
            const QString bId = QString::fromStdString(r.boundSlotId);
            const QString resolvedBound = resolveLiveSlotId(bId);
            boundElsewhere = bId != target && bId != slotId && resolvedBound != target;
        }
        const int ownSlots = hostBoundSlotCount(id);
        const bool liveLink = reducer::isLiveLink(r.live);
        const bool atCapacity = (ownSlots + r.otherSlots) >= r.maxControllers;
        const bool ready = !boundElsewhere && liveLink && (!atCapacity || isOwnBinding);
        const bool available = !boundElsewhere && (liveLink || isOwnBinding);

        QVariantMap m;
        m[QStringLiteral("id")] = id;
        m[QStringLiteral("kind")] = QStringLiteral("satellite");
        m[QStringLiteral("label")] = QString::fromStdString(r.label);
        m[QStringLiteral("ip")] = QString::fromStdString(r.ip);
        m[QStringLiteral("udpPort")] = r.udpPort;
        m[QStringLiteral("dotColor")] = tokens::dotToken(r.dotColor);
        m[QStringLiteral("glyph")] = tokens::glyphToken(r.glyph);
        m[QStringLiteral("linkState")] = tokens::linkStateToken(r.live);
        m[QStringLiteral("chip")] = tokens::chipToken(r.chip);
        m[QStringLiteral("liveLink")] = liveLink;
        m[QStringLiteral("latencyText")] =
            r.latencySamples > 0
                ? QString::fromStdString(reducer::formatLatencyMs(r.latencyOneWayMs))
                : QString();
        m[QStringLiteral("latencySamples")] = r.latencySamples;
        m[QStringLiteral("tier")] = tokens::tierToken(r.tier);
        m[QStringLiteral("compat")] = tokens::compatToken(r.compat);
        m[QStringLiteral("ownSlots")] = ownSlots;
        m[QStringLiteral("otherSlots")] = r.otherSlots;
        m[QStringLiteral("maxControllers")] = r.maxControllers;
        m[QStringLiteral("available")] = available;
        m[QStringLiteral("paired")] = true;
        m[QStringLiteral("ready")] = ready;
        m[QStringLiteral("boundElsewhere")] = boundElsewhere;
        m[QStringLiteral("isOwnBinding")] = isOwnBinding;
        m[QStringLiteral("emulateType")] = emulateCurrentTypeForHost(id, target);
        m[QStringLiteral("hasLastUsed")] = hasPerPcEmulateMemory(id, target);
        m[QStringLiteral("hostMic")] = conn != nullptr && conn->hostMicAvailable();
        m[QStringLiteral("hostSpeaker")] = false;
        m[QStringLiteral("serverBusy")] = r.serverBusy;
        m[QStringLiteral("backendAvailable")] = r.backendAvailable;
        m[QStringLiteral("displacedSlotName")] =
            (!isOwnBinding && !boundElsewhere && atCapacity) ? displacedSlotName(id) : QString();
        const auto mouseSv = reducer::mouseControlStatusToken(r.mouseControlStatus);
        m[QStringLiteral("mouseControlStatus")] =
            QString::fromUtf8(mouseSv.data(), static_cast<qsizetype>(mouseSv.size()));
        out.append(m);
    }

    for (const auto& row : model_->moonlight()->hostRows()) {
        const QString session = moonlightSessionState(row.id, target);
        const bool blocksApply = moonlightSessionBlocksApply(row.id, target);
        const bool isProblem = moonlightSessionIsProblem(row.id, target);
        const int ownSlots = model_->moonlight()->boundSlotCount(row.id);
        const bool isOwnBinding = !boundMoonId.isEmpty() && boundMoonId == row.id;
        const bool isLive = isMoonlightRowLive(session, row);
        const QString normalizedLinkState = normalizedMoonlightLinkState(isLive, row);
        const bool reachableState =
            isLive || row.discovered || session == QLatin1String("joining") ||
            session == QLatin1String("newSession") || session == QLatin1String("appsLoading") ||
            session == QLatin1String("noApps");
        const bool ready = row.paired && !blocksApply && !isProblem && reachableState;

        QVariantMap m;
        m[QStringLiteral("id")] = row.id;
        m[QStringLiteral("kind")] = QStringLiteral("moonlight");
        m[QStringLiteral("label")] = row.name.isEmpty() ? row.ip : row.name;
        m[QStringLiteral("ip")] = row.ip;
        m[QStringLiteral("dotColor")] =
            isLive ? QStringLiteral("success")
                   : ((isProblem || blocksApply)
                          ? QStringLiteral("warning")
                          : (row.paired && row.discovered ? QStringLiteral("success")
                                                          : QStringLiteral("muted")));
        m[QStringLiteral("glyph")] = QStringLiteral("moonlight");
        m[QStringLiteral("linkState")] = normalizedLinkState;
        m[QStringLiteral("liveLink")] = isLive;
        m[QStringLiteral("latencyText")] = QString();
        m[QStringLiteral("latencySamples")] = 0;
        m[QStringLiteral("tier")] =
            tokens::tierToken(reducer::linkTierFor(reducer::ConnectionKind::Moonlight));
        m[QStringLiteral("compat")] = QStringLiteral("current");
        m[QStringLiteral("ownSlots")] = ownSlots;
        m[QStringLiteral("otherSlots")] = 0;
        m[QStringLiteral("maxControllers")] = reducer::kMoonlightMaxControllers;
        m[QStringLiteral("available")] = true;
        m[QStringLiteral("paired")] = row.paired;
        m[QStringLiteral("discovered")] = row.discovered;
        m[QStringLiteral("ready")] = ready;
        m[QStringLiteral("boundElsewhere")] = false;
        m[QStringLiteral("isOwnBinding")] = isOwnBinding;
        m[QStringLiteral("emulateType")] =
            isOwnBinding ? moonlightBindingType(target) : models::kMoonlightDeviceAuto;
        m[QStringLiteral("resolvedAutoType")] = moonlightResolvedAutoType(target);
        m[QStringLiteral("hasLastUsed")] = false;
        m[QStringLiteral("moonlightSessionState")] = session;
        m[QStringLiteral("moonlightSessionBlocksApply")] = blocksApply;
        m[QStringLiteral("moonlightSessionIsProblem")] = isProblem;
        m[QStringLiteral("moonlightTrust")] = moonlightTrust(row.id);
        m[QStringLiteral("moonlightAppName")] = row.appName;
        m[QStringLiteral("moonlightRunningApp")] = moonlightRunningAppName(row.id);
        m[QStringLiteral("moonlightRefusal")] = moonlightRefusalMessage(row.id);
        m[QStringLiteral("phase")] = row.phaseToken;
        out.append(m);
    }

    return out;
}

QVariantMap AppViewModel::smartPreselectionForSlot(const QString& slotId) const {
    const QString liveId = resolveLiveSlotId(slotId);
    const QString target = liveId.isEmpty() ? slotId : liveId;
    const auto* slot = slotById(target);
    SmartPreselectionResultInput in;
    in.boundMoonId = model_->moonlight()->boundHostFor(target);
    in.boundSatId = in.boundMoonId.isEmpty() && slot != nullptr
                        ? slot->boundConnectionId.value_or(QString())
                        : QString();
    in.currentlyBound = !in.boundMoonId.isEmpty() || !in.boundSatId.isEmpty();
    in.rawCandidates = destinationCandidatesForSlot(target);
    return buildSmartPreselection(
        in,
        [this, &target](const QString& hostId) {
            return emulateCurrentTypeForHost(hostId, target);
        },
        [this, &target](const QString& hostId) { return hasPerPcEmulateMemory(hostId, target); });
}

bool AppViewModel::isVerifiedModel(const QString& slotId) const {
    const auto* slot = slotById(slotId);
    return slot != nullptr && slot->verifiedModel;
}

QString AppViewModel::touchpadModeFor(const QString& connectionId) const {
    const auto pick = model_->touchpadModeStore()->modeFor(connectionId.toStdString());
    const bool hostAdvertisesMouse =
        reducer::hostAdvertisesMouseControl(model_->catalogHostFeatures(connectionId));
    return touchpadChoiceForPick(pick, reducer::mouseModeAvailable(hostAdvertisesMouse));
}

void AppViewModel::setTouchpadMode(const QString& connectionId, const QString& mode) {
    if (connectionId.isEmpty()) { return; }
    const auto pick = touchpadPickForChoice(mode);
    if (!pick.has_value()) { return; } // unrecognised mode, forward-compat no-op
    model_->touchpadModeStore()->setMode(connectionId.toStdString(), *pick);
}

QVariantMap AppViewModel::bindingFeatures(const QString& slotId) const {
    const auto* slot = slotById(slotId);
    if (slot == nullptr) { return {}; }
    const QString moon = model_->moonlight()->boundHostFor(slotId);
    const bool isMoon = !moon.isEmpty();
    const QString hostId = isMoon ? moon : slot->boundConnectionId.value_or(QString());
    if (hostId.isEmpty()) { return {}; }
    const QString kind = isMoon ? QStringLiteral("moonlight") : QStringLiteral("satellite");
    const int type = isMoon ? moonlightBindingType(slotId) : model_->currentTypeFor(slotId);
    const QString path = slot->usbDirect ? QStringLiteral("direct") : QStringLiteral("standard");
    const int touchpad = touchpadRoutingFor(slotId) == QLatin1String("pad") ? 1 : 0;
    const bool micLive = slot->micArmed && !slot->micMuted;
    const auto rows = canonicalCapabilityForCandidate(
        slotId, type, kind, hostId, path, motionEnabledFor(slotId), rumbleEnabledFor(slotId),
        touchpad, micEnabledFor(slotId), speakerEnabledFor(slotId));
    return activeDirections(rows, micLive);
}

QVariantList AppViewModel::savedConnectionCards(const bool availableOnly) const {
    QList<ConnectionCard> cards;
    const auto names = connectionModel_.roleNames();
    for (int i = 0; i < connectionModel_.count(); ++i) {
        const auto index = connectionModel_.index(i);
        QVariantMap row;
        for (auto role = names.cbegin(); role != names.cend(); ++role) {
            row.insert(QString::fromLatin1(role.value()), connectionModel_.data(index, role.key()));
        }
        const auto link = row.value(QStringLiteral("linkState")).toString();
        const auto id = row.value(QStringLiteral("connectionId")).toString();
        if (link == QLatin1String("found") || !model_->wifi()->hasPersistedPairing(id)) {
            continue;
        }
        row[QStringLiteral("pcKey")] = QStringLiteral("satellite:") + id;
        row[QStringLiteral("kind")] = QStringLiteral("satellite");
        const bool live = row.value(QStringLiteral("liveLink")).toBool();
        const bool ready = link == QLatin1String("ready");
        const int active = row.value(QStringLiteral("ownSlots")).toInt();
        const int other = row.value(QStringLiteral("otherSlots")).toInt();
        const int capacity = row.value(QStringLiteral("maxControllers")).toInt();
        const bool busy = row.value(QStringLiteral("serverBusy")).toBool();
        cards.append({row, live, ready, active, other, capacity, busy});
    }
    const auto bindings = model_->moonlight()->activeBindings();
    for (const auto& host : model_->moonlight()->hostRows()) {
        if (!host.paired) { continue; }
        const auto state = moonlightSessionState(host.id, QString());
        const bool live = isMoonlightRowLive(state, host);
        const bool ready = host.discovered && state != QLatin1String("dropped");
        const bool busy = state == QLatin1String("busyOther") || state == QLatin1String("hostFull");
        const auto hostId = host.id.toStdString();
        const auto active =
            std::count_if(bindings.begin(), bindings.end(),
                          [&hostId](const auto& binding) { return binding.hostId == hostId; });
        QVariantMap row;
        row[QStringLiteral("connectionId")] = host.id;
        row[QStringLiteral("pcKey")] = QStringLiteral("moonlight:") + host.id;
        row[QStringLiteral("kind")] = QStringLiteral("moonlight");
        row[QStringLiteral("label")] = host.name.isEmpty() ? host.ip : host.name;
        row[QStringLiteral("ip")] = host.ip;
        row[QStringLiteral("liveLink")] = live;
        row[QStringLiteral("linkState")] = normalizedMoonlightLinkState(live, host);
        row[QStringLiteral("moonlightSessionState")] = state;
        row[QStringLiteral("ownSlots")] = model_->moonlight()->boundSlotCount(host.id);
        row[QStringLiteral("otherSlots")] = 0;
        row[QStringLiteral("maxControllers")] = reducer::kMoonlightMaxControllers;
        row[QStringLiteral("mouseControlStatus")] = QStringLiteral("notSupported");
        row[QStringLiteral("serverBusy")] = busy;
        cards.append({row, live, ready, static_cast<int>(active), 0,
                      reducer::kMoonlightMaxControllers, busy});
    }
    return connectionCards(std::move(cards), availableOnly);
}

QString AppViewModel::touchpadRoutingFor(const QString& slotId) const {
    // The satellite table wins, as it does for the Home rows: a Moonlight record
    // can outlive a later satellite bind.
    const bool boundToSatellite = model_->hub()->bindings().contains(slotId);
    const auto moonlightBinding = model_->moonlight()->binding(slotId);
    const bool boundToMoonlight = !boundToSatellite && moonlightBinding.has_value();
    if (!boundToMoonlight) { return touchpadChoiceForMode(model_->declaredTouchpadMode(slotId)); }
    const auto hostPick =
        model_->touchpadModeStore()->modeFor(moonlightBinding->hostId.toStdString());
    return moonlightTouchpadRoutingOf(slotById(slotId), moonlightBinding->controllerType, hostPick);
}

bool AppViewModel::motionEnabledFor(const QString& slotId) const {
    if (slotId.isEmpty()) { return source::MotionEnabledStore::kDefaultEnabled; }
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    return model_->motionEnabledStore()->isEnabled(target.toStdString());
}

QString AppViewModel::steamTrackpadsFor(const QString& slotId) const {
    const QString live = resolveLiveSlotId(slotId);
    return steamTrackpadsToken(model_->steamTrackpadsFor(live.isEmpty() ? slotId : live));
}

QString AppViewModel::trackpadPickFor(const QString& slotId) const {
    const QString live = resolveLiveSlotId(slotId);
    return trackpadPickToken(model_->trackpadPickFor(live.isEmpty() ? slotId : live));
}

QStringList AppViewModel::trackpadPickChoicesFor(const QString& slotId) const {
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    const QString connectionId = model_->hub()->bindings().value(target);
    const bool hostAdvertisesMouse =
        reducer::hostAdvertisesMouseControl(model_->catalogHostFeatures(connectionId));
    return trackpadPickTokens(reducer::offeredTrackpadPicks(
        model_->steamTrackpadsFor(target), reducer::mouseModeAvailable(hostAdvertisesMouse)));
}

int AppViewModel::trackpadPickDraftModeFor(const QString& slotId) const {
    const QString live = resolveLiveSlotId(slotId);
    return trackpadPickDraftMode(model_->trackpadPickFor(live.isEmpty() ? slotId : live));
}

void AppViewModel::setTrackpadPick(const QString& slotId, const QString& pick) {
    if (slotId.isEmpty()) { return; }
    const QString live = resolveLiveSlotId(slotId);
    model_->setSlotTrackpadPick(live.isEmpty() ? slotId : live, pick.toStdString());
}

bool AppViewModel::rumbleEnabledFor(const QString& slotId) const {
    if (slotId.isEmpty()) { return source::RumbleEnabledStore::kDefaultEnabled; }
    const QString live = resolveLiveSlotId(slotId);
    return model_->rumbleEnabledStore()->isEnabled(live.isEmpty() ? slotId : live);
}

void AppViewModel::setRumbleEnabled(const QString& slotId, bool on) {
    if (slotId.isEmpty()) { return; }
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    model_->rumbleEnabledStore()->setEnabled(target, on);
    if (target != slotId) { model_->rumbleEnabledStore()->setEnabled(slotId, on); }
}

bool AppViewModel::lightbarEnabledFor(const QString& slotId) const {
    if (slotId.isEmpty()) { return source::LightbarEnabledStore::kDefaultEnabled; }
    const QString live = resolveLiveSlotId(slotId);
    return model_->lightbarEnabledStore()->isEnabled(live.isEmpty() ? slotId : live);
}

void AppViewModel::setLightbarEnabled(const QString& slotId, bool on) {
    if (slotId.isEmpty()) { return; }
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    model_->lightbarEnabledStore()->setEnabled(target, on);
    if (target != slotId) { model_->lightbarEnabledStore()->setEnabled(slotId, on); }
}

bool AppViewModel::micEnabledFor(const QString& slotId) const {
    if (slotId.isEmpty()) { return source::MicEnabledStore::kDefaultEnabled; }
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    return model_->micEnabledStore()->isEnabled(target.toStdString());
}

void AppViewModel::setMicEnabled(const QString& slotId, bool on) {
    if (slotId.isEmpty()) { return; }
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    model_->micEnabledStore()->setEnabled(target.toStdString(), on);
    if (target != slotId) { model_->micEnabledStore()->setEnabled(slotId.toStdString(), on); }
}

bool AppViewModel::speakerEnabledFor(const QString& slotId) const {
    if (slotId.isEmpty()) { return source::SpeakerEnabledStore::kDefaultEnabled; }
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    return model_->speakerEnabledStore()->isEnabled(target.toStdString());
}

void AppViewModel::setSpeakerEnabled(const QString& slotId, bool on) {
    if (slotId.isEmpty()) { return; }
    const QString live = resolveLiveSlotId(slotId);
    const QString target = live.isEmpty() ? slotId : live;
    model_->speakerEnabledStore()->setEnabled(target.toStdString(), on);
    if (target != slotId) { model_->speakerEnabledStore()->setEnabled(slotId.toStdString(), on); }
}

void AppViewModel::toggleSlotMicMute(const QString& slotId) {
    if (slotId.isEmpty()) { return; }
    model_->toggleSlotMicMute(slotId);
}

void AppViewModel::toggleAllMics() { model_->toggleAllMics(); }

QString AppViewModel::micIndicator() const {
    return tokens::micIndicatorToken(model_->micIndicator());
}

QString AppViewModel::discoverySourceFor(const QString& serverId) const {
    for (const auto& s : model_->wifi()->discoveredServers()) {
        if (s.id() == serverId) { return discoverySourceLabel(s.source); }
    }
    return {};
}

// ── Apply ───────────────────────────────────────────────────────────────────

bool AppViewModel::applyInFlight() const {
    return applyCoordinator_ != nullptr && applyCoordinator_->inFlight();
}
bool AppViewModel::applyCancellable() const {
    return applyCoordinator_ != nullptr && applyCoordinator_->cancellable();
}
QString AppViewModel::applyConnectionState() const {
    return applyStepToken(applyCoordinator_ != nullptr ? applyCoordinator_->state().connection
                                                       : reducer::ApplyStepState::Pending);
}
QString AppViewModel::applyDestinationState() const {
    return applyStepToken(applyCoordinator_ != nullptr ? applyCoordinator_->state().destination
                                                       : reducer::ApplyStepState::Pending);
}
int AppViewModel::applyElapsedMs() const {
    return applyCoordinator_ != nullptr ? applyCoordinator_->elapsedMsOnStep() : 0;
}

void AppViewModel::applyBinding(const QString& slotId, const QString& connectionId, int type,
                                const QString& desiredPath, bool motionOn, bool rumbleOn,
                                int touchpadMode, bool micOn, bool speakerOn) {
    if (applyCoordinator_ == nullptr) { return; }
    composer::ApplyBindingRequest req;
    req.slotId = slotId;
    req.connectionId = connectionId;
    req.type = type;
    req.desiredPath = desiredPath;
    req.motionOn = motionOn;
    req.rumbleOn = rumbleOn;
    req.touchpadMode = touchpadMode;
    req.micOn = micOn;
    req.speakerOn = speakerOn;
    applyCoordinator_->apply(req);
}

void AppViewModel::cancelApply() {
    if (applyCoordinator_ != nullptr) { applyCoordinator_->cancel(); }
}

// ── Licenses ────────────────────────────────────────────────────────────────

QVariantList AppViewModel::licenses() const {
    return licenseRows(ui::loadBundledLicenseManifest());
}

// ── Onboarding + external links ─────────────────────────────────────────────

void AppViewModel::markOnboardingComplete() {
    // onboardingSub_ emits onboardingNeededChanged on the store republish.
    model_->onboardingStore()->markWelcomeCompleted();
}

void AppViewModel::openExternalUrl(const QString& url) {
    if (url.isEmpty()) { return; }
    // The sink returns false when it could not hand the URL off, and errorMessage
    // is the QML toast channel. Without a sink, tests take the same path.
    const bool ok =
        externalOpenSink_ ? externalOpenSink_(url) : QDesktopServices::openUrl(QUrl(url));
    if (!ok) { emit errorMessage(tr("Couldn’t open browser")); }
}

// ── Auto-updater ────────────────────────────────────────────────────────────

QString AppViewModel::updatePhase() const { return updatePhaseToken(update_.phase); }

QString AppViewModel::updateVersion() const {
    return QString::fromStdString(update_.availableVersion);
}

double AppViewModel::updateProgress() const {
    switch (update_.phase) {
    case reducer::UpdatePhase::Downloading:
        // A length-less body is indeterminate rather than a bar stuck at zero.
        if (update_.totalBytes == 0) { return -1.0; }
        return static_cast<double>(update_.receivedBytes) / static_cast<double>(update_.totalBytes);
    case reducer::UpdatePhase::Verifying:
        // A 40 MB re-hash has no progress to report; the sweep says "working".
        return -1.0;
    case reducer::UpdatePhase::Ready:
        return 1.0;
    default:
        return 0.0;
    }
}

QString AppViewModel::updateReceivedText() const {
    return QLocale().formattedDataSize(static_cast<qint64>(update_.receivedBytes));
}

QString AppViewModel::updateTotalText() const {
    return QLocale().formattedDataSize(static_cast<qint64>(update_.totalBytes));
}

QString AppViewModel::updateErrorToken() const {
    // The error is recorded for the backoff ladder even when a valid stage keeps
    // the phase at Ready; only a genuinely failed phase surfaces it.
    if (update_.phase != reducer::UpdatePhase::Failed) { return {}; }
    return updateErrorTokenFor(update_.error);
}

QString AppViewModel::updateNotesUrl() const { return QString::fromStdString(update_.notesUrl); }

QDateTime AppViewModel::updateLastCheck() const { return model_->updates()->lastCheck(); }

QString AppViewModel::updatedFromVersion() const { return model_->updates()->updatedFromVersion(); }

void AppViewModel::setUpdateChecksEnabled(bool enabled) {
    model_->updatePreferenceStore()->setChecksEnabled(enabled);
}

void AppViewModel::setUpdateAutoDownload(bool enabled) {
    model_->updatePreferenceStore()->setAutoDownload(enabled);
}

void AppViewModel::checkForUpdatesNow() { model_->updates()->checkNow(); }

void AppViewModel::downloadUpdateNow() { model_->updates()->downloadNow(); }

void AppViewModel::restartToApplyUpdate() {
    model_->updates()->armPendingRestart();
    // A NORMAL close, from C++ so every entry point (pill popover, Settings)
    // takes the same path: Main.qml's onClosing runs the keep-awake confirm and
    // the wizard leave guard first, and the staged installer is spawned from
    // the coordinator's aboutToQuit hook only if the window actually goes.
    const QWindowList windows = QGuiApplication::topLevelWindows();
    for (QWindow* window : windows) {
        if (window != nullptr && window->isVisible()) {
            window->close();
            return;
        }
    }
}

void AppViewModel::skipUpdate() { model_->updates()->skipAvailableVersion(); }

void AppViewModel::openReleaseNotes() {
    const QString url = update_.notesUrl.empty() ? QString::fromLatin1(kReleasesPageUrl)
                                                 : QString::fromStdString(update_.notesUrl);
    openExternalUrl(url);
}

void AppViewModel::acknowledgeUpdated() {
    model_->updates()->acknowledgeUpdated();
    emit updateChanged();
}

// ── Diagnostics ─────────────────────────────────────────────────────────────

QVariantList AppViewModel::diagnosticsHosts() const {
    QVariantList out;
    for (const auto& link : model_->connections()->connections().value()) {
        const auto* conn = model_->wifi()->get(QString::fromStdString(link.id));
        const HostSessionFacts facts =
            conn != nullptr ? hostSessionFactsOf(*conn) : HostSessionFacts{};
        out.append(hostCardRow(link, facts));
    }
    return out;
}

// A slot drives one destination at a time, and the two host kinds keep separate
// tables, so the Moonlight side is asked first and the satellite side after.
QVariantMap AppViewModel::bindingDiagnostics(const QString& slotId) const {
    const auto* slot = slotById(slotId);
    if (slot == nullptr) { return {}; }
    const QString moonlightHost = model_->moonlight()->boundHostFor(slotId);
    if (!moonlightHost.isEmpty()) { return moonlightBindingDiagnostics(*slot, moonlightHost); }
    if (slot->boundConnectionId.has_value()) {
        return satelliteBindingDiagnostics(*slot, *slot->boundConnectionId);
    }
    return {{QStringLiteral("bound"), false}};
}

QVariantMap AppViewModel::satelliteBindingDiagnostics(const models::ControllerSlot& slot,
                                                      const QString& hostId) const {
    const auto* conn = model_->wifi()->get(hostId);
    const BindingWireFacts wire =
        conn != nullptr ? bindingWireFactsOf(*conn, slot.id) : BindingWireFacts{};
    const int type = bindingTypeOf(wire, model_->currentTypeForConnection(hostId, slot.id));
    const int touchpadPick = touchpadPickIndex(touchpadModeFor(hostId));
    QVariantMap row = bindingWireRow(wire);
    row[QStringLiteral("bound")] = true;
    row[QStringLiteral("hostKind")] = QStringLiteral("satellite");
    row[QStringLiteral("hostId")] = hostId;
    row[QStringLiteral("hostLabel")] = composer::boundHostLabelOf(slot);
    row[QStringLiteral("touchpadPick")] = touchpadPick;
    row[QStringLiteral("solvedType")] = type;
    row[QStringLiteral("typeName")] =
        catalogTypeName(model_->pickableTypesForConnection(hostId), type);
    row[QStringLiteral("capabilities")] =
        capabilityForCandidate(slot.id, type, QStringLiteral("satellite"), hostId,
                               tokens::desiredPathToken(slot.desiredPath),
                               motionEnabledFor(slot.id), rumbleEnabledFor(slot.id), touchpadPick,
                               micEnabledFor(slot.id), speakerEnabledFor(slot.id));
    return row;
}

// No descriptor and no ack on this path: GameStream declares a pad on arrival
// and reports nothing back, so the wire side stays undeclared. The type is the
// binding's own, the one its bind sends, and the touchpad pick reads off, the
// binding editor's own default for a Moonlight host.
QVariantMap AppViewModel::moonlightBindingDiagnostics(const models::ControllerSlot& slot,
                                                      const QString& hostId) const {
    const int type = moonlightBindingType(slot.id);
    QVariantMap row = bindingWireRow(BindingWireFacts{});
    row[QStringLiteral("bound")] = true;
    row[QStringLiteral("hostKind")] = QStringLiteral("moonlight");
    row[QStringLiteral("hostId")] = hostId;
    row[QStringLiteral("hostLabel")] = moonlightHostLabel(model_->moonlight()->hostRows(), hostId);
    row[QStringLiteral("touchpadPick")] = kTouchpadPickOff;
    row[QStringLiteral("solvedType")] = type;
    row[QStringLiteral("capabilities")] = capabilityForCandidate(
        slot.id, type, QStringLiteral("moonlight"), hostId,
        tokens::desiredPathToken(slot.desiredPath), motionEnabledFor(slot.id),
        rumbleEnabledFor(slot.id), kTouchpadPickOff, micEnabledFor(slot.id),
        speakerEnabledFor(slot.id));
    return row;
}

QVariantList AppViewModel::diagnosticsLog() const {
    return diagnosticsLogRows(model_->diagnosticsLog().value());
}

void AppViewModel::copyToClipboard(const QString& text) const {
    if (auto* clipboard = QGuiApplication::clipboard()) { clipboard->setText(text); }
}

void AppViewModel::startInputInspection(const QString& slotId) {
    if (diagnosticsSession_ != nullptr) { diagnosticsSession_->startInputInspection(slotId); }
    syncInputOwnership();
}

void AppViewModel::stopInputInspection() {
    if (diagnosticsSession_ != nullptr) { diagnosticsSession_->stopInputInspection(); }
    syncInputOwnership();
}

void AppViewModel::startStickTest(const QString& kind) {
    const auto parsed = stickTestKindFrom(kind);
    if (diagnosticsSession_ == nullptr || !parsed.has_value()) { return; }
    diagnosticsSession_->startStickTest(*parsed);
}

QStringList AppViewModel::benchItems(const QString& slotId) const {
    return benchItemsRow(model_->router()->feedbackInputs(slotId));
}

void AppViewModel::startBenchTest(const QString& slotId, const QString& test) {
    const auto parsed = benchTestFrom(test);
    if (slotId.isEmpty() || !parsed.has_value()) { return; }
    const bool offered = model_->benchOffers(slotId, reducer::benchItemOf(*parsed));
    if (!offered) { return; }
    model_->bench()->start(slotId, *parsed);
}

void AppViewModel::stopBenchTest(const QString& slotId) { model_->bench()->endNow(slotId); }

void AppViewModel::answerBenchTest(const QString& slotId, bool worked) {
    model_->bench()->answer(slotId, worked);
}

QVariantMap AppViewModel::benchState(const QString& slotId) const {
    const composer::FeedbackBenchCoordinator* bench = model_->bench();
    return benchStateRow(BenchStateInputs{bench->runFor(slotId), bench->micMeterFor(slotId),
                                          bench->unavailableFor(slotId)});
}

void AppViewModel::publishInputSnapshot(const QVariantMap& snapshot) {
    if (snapshot == inputSnapshot_) { return; }
    inputSnapshot_ = snapshot;
    emit inputSnapshotChanged();
}

void AppViewModel::publishStickTest(std::int64_t nowMs) {
    if (diagnosticsSession_ == nullptr) { return; }
    const QVariantMap next = stickTestRow(diagnosticsSession_->stickBench(), nowMs);
    if (next == stickTest_) { return; }
    stickTest_ = next;
    emit stickTestChanged();
}

// ── The controller database and the levels of Diagnostics ──────────────────

namespace {

// The database's strings in the language the app's translator was chosen for, else English.
std::string stringsLocale() {
    std::vector<std::string> languages;
    for (const QString& language : QLocale().uiLanguages()) {
        languages.push_back(language.toStdString());
    }
    return controllerdb::stringsLocaleFor(languages);
}

controllerdb::HostFacts hostFactsOf(const source::MachineIdentity& machine) {
    return controllerdb::HostFacts{machine.model.toStdString(), machine.windowsMajor};
}

composer::BundleControllerDb bundleDbOf(const source::controllerdb::ControllerDbStatus& status) {
    composer::BundleControllerDb db;
    db.bundledVersion = status.bundledVersion;
    db.activeVersion = status.activeVersion;
    db.source = status.source == controllerdb::DbSource::Cache ? "cache" : "bundled";
    db.lastCheckAtMs = status.lastCheckAtMs;
    if (status.lastCheckResult.has_value()) {
        db.lastCheckResult = std::string(controllerdb::checkResultToken(*status.lastCheckResult));
    }
    return db;
}

} // namespace

bool AppViewModel::controllerDbChecksEnabled() const {
    return model_->controllerDbPrefs()->checksEnabled();
}

void AppViewModel::setControllerDbChecksEnabled(bool enabled) {
    model_->controllerDbPrefs()->setChecksEnabled(enabled);
}

QVariantMap AppViewModel::controllerDb() const {
    return controllerDbRow(model_->controllerDbStatus().value());
}

void AppViewModel::checkControllerDbNow() { model_->checkControllerDbNow(); }

QString AppViewModel::machineModel() const { return model_->machine().model; }

QString AppViewModel::osVersion() const { return model_->machine().os; }

QVariantMap AppViewModel::controllerRecordFacts(const QString& slotId) const {
    const models::ControllerSlot* slot = slotById(slotId);
    RecordCardInputs inputs;
    inputs.identity = model_->attachedIdentity(slotId);
    inputs.catalog = model_->controllerCatalog();
    inputs.locale = stringsLocale();
    const bool overBluetooth = slot != nullptr && slot->bluetooth;
    inputs.transport =
        overBluetooth ? controllerdb::Transport::Bluetooth : controllerdb::Transport::Usb;
    inputs.host = hostFactsOf(model_->machine());
    QVariantMap row = controllerRecordRow(inputs);
    row[QStringLiteral("lastWrite")] = writeVerdictRow(model_->lastDirectWrite(slotId));
    row[QStringLiteral("lastTest")] =
        testOutcomeRow(model_->padOutcomes()->lastFor(slotId.toStdString()));
    return row;
}

QVariantMap AppViewModel::lastTestOutcome(const QString& slotId) const {
    return testOutcomeRow(model_->padOutcomes()->lastFor(slotId.toStdString()));
}

QVariantList AppViewModel::diagnosticsControllers() const {
    QVariantList out;
    for (const models::ControllerSlot& slot : model_->state().slotList) {
        QVariantMap row;
        row[QStringLiteral("slotId")] = slot.id;
        row[QStringLiteral("name")] = slot.name;
        row[QStringLiteral("recordId")] = QString();
        row[QStringLiteral("chip")] = QString();
        const auto identity = model_->attachedIdentity(slot.id);
        if (identity.has_value() && identity->record.has_value()) {
            const controllerdb::ControllerRecord& record = *identity->record;
            const std::string_view chip = controllerdb::verificationChipToken(record.verification);
            row[QStringLiteral("recordId")] = QString::fromStdString(record.id);
            row[QStringLiteral("chip")] =
                QString::fromLatin1(chip.data(), static_cast<qsizetype>(chip.size()));
        }
        row[QStringLiteral("usbDirect")] = slot.usbDirect;
        row[QStringLiteral("bluetooth")] = slot.bluetooth;
        out.append(row);
    }
    return out;
}

std::optional<composer::BundleOutput>
AppViewModel::bundleOutputOf(const models::ControllerSlot& slot) const {
    return buildBundleOutput(slot, model_->router(), model_->speakerEngine());
}

composer::BundleController
AppViewModel::bundleControllerOf(const models::ControllerSlot& slot) const {
    return buildBundleController(
        slot, [this](const QString& id) { return model_->attachedIdentity(id); },
        [this](const QString& id) { return model_->directDeviceFor(id); },
        [this](const QString& id) { return model_->lastDirectWrite(id); }, *model_->padOutcomes(),
        *model_->processor(), model_->router(), model_->speakerEngine(), model_->bridge());
}

composer::BundleSession AppViewModel::bundleSessionOf(const net::WifiConnection& conn) const {
    return buildBundleSession(
        conn, [this](const QString& id) { return model_->cachedCatalog(id); },
        [this](const QString& id) { return model_->attachedIdentity(id); });
}

composer::BundleHost AppViewModel::bundleSatelliteOf(const composer::ConnectionRow& link) const {
    const QString id = QString::fromStdString(link.id);
    return buildBundleSatellite(
        link, model_->wifi()->get(id),
        [this](const QString& cid) { return model_->cachedCatalog(cid); },
        [this](const QString& sid) { return model_->attachedIdentity(sid); },
        diagnosticsSession_.get());
}

composer::BundleHost AppViewModel::bundleMoonlightOf(const net::MoonlightHostRow& row) const {
    return buildBundleMoonlight(
        row, model_->moonlight()->serverAppVersion(row.id), model_->moonlight()->bindings(),
        [this](const QString& sid) { return model_->attachedIdentity(sid); });
}

// Nothing that identifies a host (its name, its address, its keys) is written: the labels and
// addresses go in only to be aliased in the log and scrubbed from a host's own snapshot.
// Only the capture of the controller the report names enters the file.
std::optional<diagnostics::Json> AppViewModel::captureFor(const QString& slotId,
                                                          const QString& reportSlotId) const {
    return diagnosticsSession_ != nullptr
               ? diagnosticsSession_->captureJsonFor(slotId, reportSlotId)
               : std::nullopt;
}

composer::BundleFacts
AppViewModel::diagnosticsBundleFacts(std::optional<composer::BundleReport> report,
                                     const QString& reportSlotId) const {
    composer::BundleFacts facts;
    facts.createdAtMs = QDateTime::currentMSecsSinceEpoch();
    facts.report = std::move(report);
    facts.appVersion = DISH_VERSION;
    const source::MachineIdentity& machine = model_->machine();
    facts.model = machine.model.toStdString();
    facts.os = machine.os.toStdString();
    facts.arch = machine.arch.toStdString();
    if (diagnosticsSession_ != nullptr) {
        facts.power = diagnostics::powerFactsOf(diagnosticsSession_->powerStatus());
        facts.usbHost = diagnostics::usbHostOf(diagnosticsSession_->usbHostControllers());
    }
    facts.controllerDb = bundleDbOf(model_->controllerDbStatus().value());

    for (const models::ControllerSlot& slot : model_->state().slotList) {
        composer::BundleController c = bundleControllerOf(slot);
        c.capture = captureFor(slot.id, reportSlotId);
        facts.controllers.push_back(std::move(c));
    }
    for (const auto& link : model_->connections()->connections().value()) {
        facts.hosts.push_back(bundleSatelliteOf(link));
        facts.hostLabels.push_back(link.label);
        facts.hostAddresses.push_back(link.ip);
    }
    for (const auto& row : model_->moonlight()->hostRows()) {
        if (!row.paired) { continue; }
        facts.hosts.push_back(bundleMoonlightOf(row));
        facts.hostLabels.push_back(row.name.toStdString());
        facts.hostAddresses.push_back(row.ip.toStdString());
    }
    for (const QVariant& row : diagnosticsLogRows(model_->diagnosticsLog().value())) {
        facts.log.push_back(bundleLogEventOf(row.toMap()));
    }
    return facts;
}

// Named for the person's local time, the way they will look for it in the folder.
QString AppViewModel::writeDiagnosticsBundle(const composer::BundleFacts& facts) {
    const std::string bundle = composer::buildDiagnosticsBundle(facts);
    const QDateTime now = QDateTime::currentDateTime();
    const diagnostics::CivilTime local{now.date().year(), now.date().month(),  now.date().day(),
                                       now.time().hour(), now.time().minute(), now.time().second()};
    const QString name = QString::fromStdString(diagnostics::bundleFileName(local));
    return source::saveDiagnosticsFile(source::diagnosticsFolder(), name,
                                       QByteArray::fromStdString(bundle));
}

void AppViewModel::readDeviceFacts() {
    if (diagnosticsSession_ != nullptr) { diagnosticsSession_->readDeviceFacts(); }
}

QString AppViewModel::saveDiagnostics() {
    readDeviceFacts();
    const QString path = writeDiagnosticsBundle(diagnosticsBundleFacts(std::nullopt));
    if (!path.isEmpty()) { source::revealInExplorer(path); }
    return path;
}

// ── Capture this controller ─────────────────────────────────────────────────

namespace {

std::string_view captureStateToken(const std::optional<diagnostics::CaptureProgress>& progress) {
    if (!progress.has_value()) { return "idle"; }
    switch (*progress) {
    case diagnostics::CaptureProgress::Capturing:
        return "capturing";
    case diagnostics::CaptureProgress::Captured:
        return "captured";
    case diagnostics::CaptureProgress::Failed:
        return "failed";
    }
    return "idle";
}

} // namespace

bool AppViewModel::captureController(const QString& slotId) {
    return diagnosticsSession_ != nullptr && diagnosticsSession_->captureController(slotId);
}

QVariantMap AppViewModel::controllerCapture() const {
    const std::string_view state = captureStateToken(
        diagnosticsSession_ != nullptr ? diagnosticsSession_->captureProgress() : std::nullopt);
    QVariantMap row;
    row[QStringLiteral("slotId")] =
        diagnosticsSession_ != nullptr ? diagnosticsSession_->captureSlotId() : QString();
    row[QStringLiteral("state")] =
        QString::fromLatin1(state.data(), static_cast<qsizetype>(state.size()));
    return row;
}

// ── Report a problem ────────────────────────────────────────────────────────

bool AppViewModel::reportReady() const {
    return diagnosticsSession_ != nullptr && diagnosticsSession_->reportReady();
}

void AppViewModel::prepareReport() {
    if (diagnosticsSession_ != nullptr) { diagnosticsSession_->prepareReport(); }
}

std::optional<composer::BundleReport>
AppViewModel::reportOf(const QString& category, const QString& text, const QString& slotId) const {
    const auto known = diagnostics::reportCategoryFromToken(category.toStdString());
    const diagnostics::ReportCategory picked = known.value_or(diagnostics::ReportCategory::Other);
    composer::BundleReport report;
    report.category = std::string(diagnostics::reportCategoryToken(picked));
    report.text = text.trimmed().toStdString();
    const models::ControllerSlot* slot = slotId.isEmpty() ? nullptr : slotById(slotId);
    if (slot != nullptr) {
        const auto identity = model_->attachedIdentity(slot->id);
        const std::optional<std::string> record =
            identity.has_value() && identity->record.has_value()
                ? std::optional<std::string>(identity->record->id)
                : std::nullopt;
        report.controller = diagnostics::reportControllerOf(record, slot->name.toStdString());
    }
    return report;
}

QString AppViewModel::reportPreview(const QString& category, const QString& text,
                                    const QString& slotId) const {
    const std::string bundle = composer::buildDiagnosticsBundle(
        diagnosticsBundleFacts(reportOf(category, text, slotId), slotId));
    return QString::fromStdString(bundle);
}

bool AppViewModel::sendReport(const QString& category, const QString& categoryWords,
                              const QString& text, const QString& slotId, const QString& summary) {
    const QString path =
        writeDiagnosticsBundle(diagnosticsBundleFacts(reportOf(category, text, slotId), slotId));
    if (path.isEmpty()) { return false; }
    source::DiagnosticsMail mail;
    mail.to = QString::fromLatin1(diagnostics::kSupportAddress.data(),
                                  static_cast<qsizetype>(diagnostics::kSupportAddress.size()));
    mail.subject = QString::fromStdString(diagnostics::reportSubject(
        categoryWords.toStdString(), DISH_VERSION, model_->machine().model.toStdString()));
    mail.body = QString::fromStdString(
        diagnostics::reportMailBody(text.toStdString(), summary.toStdString()));
    mail.attachmentPath = path;
    return model_->diagnosticsHandoff()->send(mail);
}

QString AppViewModel::postActionToast(const QString& message, const QString& severity,
                                      const QString& actionLabel, std::function<void()> onAction) {
    if (message.isEmpty()) { return {}; }
    if (!onAction || actionLabel.isEmpty()) {
        emit actionToast(message, severity, QString(), QString());
        return {};
    }
    const QString token = QStringLiteral("toast-action:%1").arg(nextToastActionId_++);
    while (toastActionOrder_.size() >= kMaxPendingToastActions) {
        toastActions_.erase(toastActionOrder_.front());
        toastActionOrder_.pop_front();
    }
    toastActions_[token] = std::move(onAction);
    toastActionOrder_.push_back(token);
    emit actionToast(message, severity, actionLabel, token);
    return token;
}

void AppViewModel::invokeToastAction(const QString& actionToken) {
    const auto it = toastActions_.find(actionToken);
    if (it == toastActions_.end()) { return; }
    auto action = std::move(it->second);
    toastActions_.erase(it);
    toastActionOrder_.erase(
        std::remove(toastActionOrder_.begin(), toastActionOrder_.end(), actionToken),
        toastActionOrder_.end());
    if (action) { action(); }
}

void AppViewModel::dismissToastAction(const QString& actionToken) {
    if (toastActions_.erase(actionToken) == 0U) { return; }
    toastActionOrder_.erase(
        std::remove(toastActionOrder_.begin(), toastActionOrder_.end(), actionToken),
        toastActionOrder_.end());
}

} // namespace dish::qml
