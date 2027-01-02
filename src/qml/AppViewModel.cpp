// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/AppViewModel.h"

#include "app/AppModel.h"
#include "composer/BackgroundCoordinator.h"
#include "composer/PowerLifecycleBridge.h"
#include "composer/SleepCoordinator.h"
#include "qml/AppSettingsMaps.h"
#include "qml/AppViewModelWiring.h"
#include "qml/UserNoticeCopy.h"
#include "source/store/OnboardingPreferenceStore.h"

#include <QDesktopServices>
#include <QPointer>
#include <QUrl>

#include <cmath>
#include <utility>

#ifndef DISH_VERSION
#define DISH_VERSION "0.0.0"
#endif

namespace dish::qml {

AppViewModel::AppViewModel(dish::AppModel* model, QObject* parent)
    : QObject(parent), model_(model), avSettings_(this),
      inputOwnership_(model->processor(), &gamepadNav_, this), library_(this) {
    AppShellHandles handles;
    handles.model = model_;
    handles.uiPrefs = &uiPrefs_;
    handles.gamepadNav = &gamepadNav_;
    handles.avSettings = &avSettings_;
    handles.library = &library_;
    handles.connections = [this] { return connections_.get(); };
    handles.controllers = [this] { return controllers_.get(); };
    handles.setup = [this] { return setup_.get(); };
    handles.settings = [this] { return settings_.get(); };
    handles.libraryVm = [this] { return libraryVm_.get(); };
    handles.play = [this] { return play_.get(); };
    handles.keepAwakeReach = [this] { return keepAwakeReach_; };
    handles.refreshHandheldDetection = [this] { refreshHandheldDetection(); };
    handles.syncInputOwnership = [this] { syncInputOwnership(); };
    handles.openExternalUrl = [this](const QString& url) { openExternalUrl(url); };
    handles.postErrorMessage = [this](const QString& msg) { emit errorMessage(msg); };
    handles.postActionToast = [this](const QString& msg, const QString& sev, const QString& label,
                                     std::function<void()> onAction) {
        postActionToast(msg, sev, label, std::move(onAction));
    };

    updates_ = std::make_unique<UpdateViewModel>(makeUpdatePorts(handles), this);
    settings_ = std::make_unique<SettingsViewModel>(makeSettingsPorts(handles), this);
    connections_ = std::make_unique<ConnectionsViewModel>(makeConnectionsPorts(handles), this);
    controllers_ = std::make_unique<ControllersViewModel>(makeControllersPorts(handles), this);
    setup_ = std::make_unique<BindingSetupViewModel>(makeBindingSetupPorts(handles), this);
    applyCoordinator_ = std::make_unique<composer::ApplyBindingCoordinator>(
        makeApplyBindingPort(handles), model_->screenScheduler(), this);
    apply_ = std::make_unique<ApplyBindingViewModel>(applyCoordinator_.get(), this);
    libraryVm_ =
        std::make_unique<AppLibraryViewModel>(&library_, makeAppLibraryPorts(handles), this);
    play_ = std::make_unique<PlayViewModel>(makePlayViewModelPorts(handles), this);
    streamSettings_ = std::make_unique<StreamSettingsViewModel>(
        &avSettings_, makeStreamSettingsPorts(handles), this);
    diagnostics_ = std::make_unique<DiagnosticsViewModel>(makeDiagnosticsPorts(handles), this);

    // ── Cross-subsystem signals ──────────────────────────────────────────────
    QObject::connect(model_, &dish::AppModel::stateChanged, this, &AppViewModel::onStateChanged);
    QObject::connect(model_, &dish::AppModel::slotRatesChanged, this,
                     [this] { controllers_->onSlotRatesChanged(model_->state().slotList); });
    QObject::connect(model_, &dish::AppModel::noticeRaised, this,
                     [this](const dish::models::UserNotice& notice) {
                         const QString msg = formatUserNotice(notice);
                         if (!msg.isEmpty()) { emit errorMessage(msg); }
                     });
    QObject::connect(model_, &dish::AppModel::rawJoystickInput, controllers_.get(),
                     &ControllersViewModel::onRawJoystickInput);
    QObject::connect(model_, &dish::AppModel::catalogStateChanged, setup_.get(),
                     &BindingSetupViewModel::notifyCatalogStateChanged);
    QObject::connect(model_, &dish::AppModel::pairingFailed, connections_.get(),
                     &ConnectionsViewModel::notifyPairingFailed);
    QObject::connect(model_, &dish::AppModel::discoveryActiveChanged, this, [this] {
        connections_->notifyDiscoveryActiveChanged();
        const auto tally = computeConnectionTally(model_->state().connections);
        const QString next = summaryTextFor(tally.live, tally.total);
        if (next != summaryText_) {
            summaryText_ = next;
            emit stateChanged();
        }
    });
    if (auto* power = model_->powerBridge(); power != nullptr) {
        QObject::connect(power, &composer::PowerLifecycleBridge::releaseDesktopInputRequested,
                         play_.get(), &PlayViewModel::releaseDesktopInputRequested);
    }
    QObject::connect(&inputOwnership_, &composer::InputOwnershipCoordinator::pointerAbsGenerated,
                     play_.get(), &PlayViewModel::sendDesktopPointerAbs);
    QObject::connect(&inputOwnership_,
                     &composer::InputOwnershipCoordinator::virtualKeyboardToggleRequested,
                     play_.get(), &PlayViewModel::virtualKeyboardToggleRequested);
    QObject::connect(play_.get(), &PlayViewModel::playChromeInteractiveChanged, this, [this] {
        if (play_->playChromeInteractive()) { inputOwnership_.resetVirtualMouse(); }
    });
    QObject::connect(play_.get(), &PlayViewModel::screenStateChanged, this,
                     &AppViewModel::syncInputOwnership);
    QObject::connect(controllers_.get(), &ControllersViewModel::stateChanged, this,
                     &AppViewModel::syncInputOwnership);

    QObject::connect(model_->background(), &composer::BackgroundCoordinator::showWindowRequested,
                     this, &AppViewModel::showWindowRequested);
    QObject::connect(model_->background(),
                     &composer::BackgroundCoordinator::openDiagnosticsRequested, this,
                     &AppViewModel::openDiagnosticsRequested);
    QObject::connect(model_->background(), &composer::BackgroundCoordinator::openSettingsRequested,
                     this, &AppViewModel::openSettingsRequested);
    QObject::connect(model_->background(), &composer::BackgroundCoordinator::quitRequested, this,
                     &AppViewModel::quitRequested);
    QObject::connect(model_->sleepCoordinator(), &composer::SleepCoordinator::pausedWhileLidClosed,
                     this, &AppViewModel::pausedWhileLidClosed);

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

    keepAwakeSub_ = model_->wakeState().subscribe(
        [this](const composer::WakeState& wake) {
            if (const QString token = keepAwakeReachToken(wake.reach); token != keepAwakeReach_) {
                keepAwakeReach_ = token;
                emit stateChanged();
            }
        },
        true);

    gamepadNav_.setLayoutPreference(uiPrefs_.layoutPreference());
    QObject::connect(&gamepadNav_, &dish::input::GamepadNavBridge::handheldModeChanged, this,
                     [this] {
                         syncInputOwnership();
                         emit handheldModeChanged();
                     });
    QObject::connect(&gamepadNav_, &dish::input::GamepadNavBridge::modeToggleChordPressed,
                     play_.get(), &PlayViewModel::toggleSessionInputMode);
    QObject::connect(&gamepadNav_, &dish::input::GamepadNavBridge::guideChordPressed, play_.get(),
                     [this] { play_->sendSpecialKey(QStringLiteral("guide")); });

    controllers_->onSatelliteRowsChanged(model_->connections()->connections().value());
    onStateChanged();
}

AppViewModel::~AppViewModel() {
    if (model_ != nullptr) { QObject::disconnect(model_, nullptr, this, nullptr); }
    onboardingSub_ = {};
    keepAwakeSub_ = {};
    diagnostics_.reset();
    streamSettings_.reset();
    play_.reset();
    libraryVm_.reset();
    apply_.reset();
    applyCoordinator_.reset();
    setup_.reset();
    controllers_.reset();
    connections_.reset();
    settings_.reset();
    updates_.reset();
}

QString AppViewModel::statusTextFor(int live, int total, const QString& firstLabel) const {
    if (live == 0 && total == 0) { return tr("No connections yet"); }
    if (live == 0) { return tr("%n paired", "", total); }
    return live == 1 ? firstLabel : tr("%n online", "", live);
}

QString AppViewModel::summaryTextFor(int live, int total) const {
    if (live == 0 && total == 0) {
        return model_->isDiscoveryActive() ? tr("Looking for PCs on your network…")
                                           : tr("Add a connection");
    }
    return live == 0 ? tr("%n paired", "", total) : tr("%1 of %n online", "", total).arg(live);
}

void AppViewModel::onStateChanged() {
    const auto& st = model_->state();
    connections_->onModelStateChanged(st.connections, st.pairingTarget);
    controllers_->onModelStateChanged(st.slotList, st.connections);
    const auto tally = computeConnectionTally(st.connections);
    statusText_ = statusTextFor(tally.live, tally.total, tally.firstLabel);
    summaryText_ = summaryTextFor(tally.live, tally.total);
    busy_ = st.busy;
    refreshHandheldDetection();
    emit stateChanged();
}

void AppViewModel::refreshHandheldDetection() {
    gamepadNav_.updateDetection(
        collectHandheldInputs(*model_, uiPrefs_, gamepadNav_, forceHandheld_));
    syncInputOwnership();
}

void AppViewModel::syncInputOwnership() {
    dish::reducer::GamepadOwnershipInputs in{};
    in.handheldMode = handheldMode();
    in.mainWindowFocused = windowVisible_;
    in.playSurfaceOpen = play_ != nullptr && play_->playWindowOpen();
    in.playChromeInteractive = play_ != nullptr && (play_->playChromeInteractive() ||
                                                    play_->overlay()->chromeInteractive());
    in.playDesktopInputMode =
        play_ != nullptr && play_->sessionInputMode() == QLatin1String("desktop");
    in.hasLiveSatelliteBinding = controllers_ != nullptr && controllers_->streamingSlotCount() > 0;
    in.onInputDiagnosticsOrRemap = (controllers_ != nullptr && controllers_->isCapturing()) ||
                                   (diagnostics_ != nullptr && diagnostics_->isInspecting());
    QStringList slotIds;
    const auto& slotList = model_->state().slotList;
    slotIds.reserve(slotList.size());
    for (const auto& s : slotList) { slotIds.append(s.id); }
    inputOwnership_.updateContext(in, slotIds,
                                  settings_ != nullptr && settings_->virtualMouseSwapSticks());
}

QString AppViewModel::appVersion() const { return QStringLiteral(DISH_VERSION); }

bool AppViewModel::onboardingNeeded() const {
    return !model_->onboardingStore()->welcomeCompleted();
}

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

bool AppViewModel::handheldMode() const { return gamepadNav_.handheldMode(); }

void AppViewModel::setForceHandheld(bool force) {
    if (forceHandheld_ == force) { return; }
    forceHandheld_ = force;
    refreshHandheldDetection();
}

void AppViewModel::markOnboardingComplete() { model_->onboardingStore()->markWelcomeCompleted(); }

void AppViewModel::openExternalUrl(const QString& url) {
    if (url.isEmpty()) { return; }
    const bool ok =
        externalOpenSink_ ? externalOpenSink_(url) : QDesktopServices::openUrl(QUrl(url));
    if (!ok) { emit errorMessage(tr("Couldn’t open browser")); }
}

void AppViewModel::setInitialDeepLink(const QString& deepLink) {
    pendingDeepLink_ = deepLinkToVariantMap(deepLink);
}

void AppViewModel::handleActivation(const QString& deepLink) {
    emit showWindowRequested();
    const QVariantMap route = deepLinkToVariantMap(deepLink);
    if (!route.isEmpty()) { emit deepLinkRequested(route); }
}

void AppViewModel::announceStartupNotices() {
    if (model_ == nullptr) { return; }
    if (model_->identityRenewed()) {
        postActionToast(formatUserNotice({models::UserNoticeKind::InstallIdentityRenewed}),
                        QStringLiteral("warning"), {}, {});
    } else if (model_->identityMixed()) {
        postActionToast(formatUserNotice({models::UserNoticeKind::InstallIdentityResetIncomplete}),
                        QStringLiteral("warning"), {}, {});
    }
}

QVariantMap AppViewModel::takePendingDeepLink() {
    QVariantMap out = pendingDeepLink_;
    pendingDeepLink_.clear();
    return out;
}

void AppViewModel::setArtworkCache(std::shared_ptr<repository::IOfflineAppLibraryStore> cache) {
    if (libraryVm_ != nullptr) { libraryVm_->setArtworkCache(std::move(cache)); }
}

QVariantMap AppViewModel::restoredWindowGeometry() const {
    return computeRestoredWindowGeometry(uiPrefs_);
}

void AppViewModel::saveWindowGeometry(int x, int y, int width, int height, bool maximized) {
    if (width <= 0 || height <= 0) { return; }
    uiPrefs_.setWindowGeometry(source::WindowGeometry{true, x, y, width, height, maximized});
}

QVariantMap AppViewModel::restoredPlayWindowGeometry(int hostX, int hostY, int hostW,
                                                     int hostH) const {
    return computeRestoredPlayWindowGeometry(uiPrefs_, hostX, hostY, hostW, hostH);
}

void AppViewModel::savePlayWindowGeometry(int x, int y, int width, int height) {
    if (width <= 0 || height <= 0) { return; }
    uiPrefs_.setPlayWindowGeometry(source::WindowGeometry{true, x, y, width, height, false});
}

bool AppViewModel::requestWindowClose() {
    return model_->background()->closeRequested() == reducer::WindowCloseAction::HideToBackground;
}

void AppViewModel::setWindowVisible(bool visible) {
    model_->background()->setWindowVisible(visible);
    if (diagnostics_ != nullptr) { diagnostics_->setWindowVisible(visible); }
    if (windowVisible_ == visible) { return; }
    windowVisible_ = visible;
    syncInputOwnership();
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

QString AppViewModel::postActionToast(const QString& message, const QString& severity,
                                      const QString& actionLabel, std::function<void()> onAction) {
    QString token;
    if (onAction && !actionLabel.isEmpty()) {
        token = QStringLiteral("toast-%1").arg(nextToastActionId_++);
        toastActions_.emplace(token, std::move(onAction));
        toastActionOrder_.push_back(token);
        while (toastActionOrder_.size() > kMaxPendingToastActions) {
            toastActions_.erase(toastActionOrder_.front());
            toastActionOrder_.pop_front();
        }
    }
    emit actionToast(message, severity, actionLabel, token);
    return token;
}

void AppViewModel::invokeToastAction(const QString& actionToken) {
    if (actionToken.isEmpty()) { return; }
    const auto it = toastActions_.find(actionToken);
    if (it == toastActions_.end()) { return; }
    auto cb = std::move(it->second);
    toastActions_.erase(it);
    if (cb) { cb(); }
}

void AppViewModel::dismissToastAction(const QString& actionToken) {
    if (!actionToken.isEmpty()) { toastActions_.erase(actionToken); }
}

} // namespace dish::qml
