// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Thin QML composition root (`App` singleton): exposes shell-level properties,
// window/deep-link/toast lifecycle, and the 10 domain QML_FOREIGN sub-facades
// plus GamepadNavBridge. Lives in dish_app_qml with zero QtQuick dependency.

#pragma once

#include "Input/GamepadNavBridge.h"
#include "Models/Models.h"
#include "architecture/Observable.h"
#include "composer/AppLibraryCoordinator.h"
#include "composer/ApplyBindingCoordinator.h"
#include "composer/AudioVideoSettingsController.h"
#include "composer/InputOwnershipCoordinator.h"
#include "composer/WakeStateComposer.h"
#include "qml/AppLibraryViewModel.h"
#include "qml/ApplyBindingViewModel.h"
#include "qml/BindingSetupViewModel.h"
#include "qml/ConnectionsViewModel.h"
#include "qml/ControllersViewModel.h"
#include "qml/DiagnosticsViewModel.h"
#include "qml/PlayViewModel.h"
#include "qml/SettingsViewModel.h"
#include "qml/StreamSettingsViewModel.h"
#include "qml/UpdateViewModel.h"
#include "source/store/OnboardingPreferenceStore.h"
#include "source/store/UiPreferenceStore.h"

#include <QList>
#include <QObject>
#include <QString>
#include <QVariantMap>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>

namespace dish {
class AppModel;
} // namespace dish

namespace dish::repository {
class IOfflineAppLibraryStore;
} // namespace dish::repository

namespace dish::qml {

class AppViewModel : public QObject {
    Q_OBJECT

    // ── Domain sub-facades (CONSTANT pointers; QML_FOREIGN in ForeignTypes.h) ─
    Q_PROPERTY(dish::qml::ConnectionsViewModel* connections READ connections CONSTANT)
    Q_PROPERTY(dish::qml::ControllersViewModel* controllers READ controllers CONSTANT)
    Q_PROPERTY(dish::qml::BindingSetupViewModel* setup READ setup CONSTANT)
    Q_PROPERTY(dish::qml::ApplyBindingViewModel* apply READ apply CONSTANT)
    Q_PROPERTY(dish::qml::SettingsViewModel* settings READ settings CONSTANT)
    Q_PROPERTY(dish::qml::StreamSettingsViewModel* streamSettings READ streamSettings CONSTANT)
    Q_PROPERTY(dish::qml::AppLibraryViewModel* library READ library CONSTANT)
    Q_PROPERTY(dish::qml::PlayViewModel* play READ play CONSTANT)
    Q_PROPERTY(dish::qml::DiagnosticsViewModel* diagnostics READ diagnostics CONSTANT)
    Q_PROPERTY(dish::qml::UpdateViewModel* updates READ updates CONSTANT)
    Q_PROPERTY(dish::input::GamepadNavBridge* gamepadNav READ gamepadNav CONSTANT)

    // ── Shell state ──────────────────────────────────────────────────────────
    Q_PROPERTY(QString statusText READ statusText NOTIFY stateChanged)
    Q_PROPERTY(QString summaryText READ summaryText NOTIFY stateChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)
    Q_PROPERTY(QString appVersion READ appVersion CONSTANT)
    Q_PROPERTY(bool onboardingNeeded READ onboardingNeeded NOTIFY onboardingNeededChanged)
    Q_PROPERTY(bool startInBackground READ startInBackground CONSTANT)
    Q_PROPERTY(
        bool railCollapsed READ railCollapsed WRITE setRailCollapsed NOTIFY railCollapsedChanged)
    Q_PROPERTY(double uiScale READ uiScale WRITE setUiScale NOTIFY uiScaleChanged)
    Q_PROPERTY(bool handheldMode READ handheldMode NOTIFY handheldModeChanged)
    Q_PROPERTY(QString keepAwakeReach READ keepAwakeReach NOTIFY stateChanged)

  public:
    explicit AppViewModel(dish::AppModel* model, QObject* parent = nullptr);
    ~AppViewModel() override;

    ConnectionsViewModel* connections() { return connections_.get(); }
    ControllersViewModel* controllers() { return controllers_.get(); }
    BindingSetupViewModel* setup() { return setup_.get(); }
    ApplyBindingViewModel* apply() { return apply_.get(); }
    SettingsViewModel* settings() { return settings_.get(); }
    StreamSettingsViewModel* streamSettings() { return streamSettings_.get(); }
    AppLibraryViewModel* library() { return libraryVm_.get(); }
    PlayViewModel* play() { return play_.get(); }
    DiagnosticsViewModel* diagnostics() { return diagnostics_.get(); }
    UpdateViewModel* updates() { return updates_.get(); }
    dish::input::GamepadNavBridge* gamepadNav() { return &gamepadNav_; }

    QString statusText() const { return statusText_; }
    QString summaryText() const { return summaryText_; }
    bool busy() const { return busy_; }
    QString appVersion() const;
    bool onboardingNeeded() const;
    bool startInBackground() const { return startInBackground_; }
    void setStartInBackground(bool startInBackground) { startInBackground_ = startInBackground; }
    bool railCollapsed() const;
    double uiScale() const;
    bool handheldMode() const;
    void setForceHandheld(bool force);
    QString keepAwakeReach() const { return keepAwakeReach_; }

    void setInitialDeepLink(const QString& deepLink);
    void handleActivation(const QString& deepLink);
    void setArtworkCache(std::shared_ptr<repository::IOfflineAppLibraryStore> cache);

    using ExternalOpenSink = std::function<bool(const QString& url)>;
    void setExternalOpenSink(ExternalOpenSink sink) { externalOpenSink_ = std::move(sink); }
    QString postActionToast(const QString& message, const QString& severity,
                            const QString& actionLabel, std::function<void()> onAction);

    Q_INVOKABLE void setRailCollapsed(bool collapsed);
    Q_INVOKABLE void setUiScale(double scale);
    Q_INVOKABLE void markOnboardingComplete();
    Q_INVOKABLE void openExternalUrl(const QString& url);
    Q_INVOKABLE QVariantMap takePendingDeepLink();
    Q_INVOKABLE QVariantMap restoredWindowGeometry() const;
    Q_INVOKABLE void saveWindowGeometry(int x, int y, int width, int height, bool maximized);
    Q_INVOKABLE QVariantMap restoredPlayWindowGeometry(int hostX, int hostY, int hostW,
                                                       int hostH) const;
    Q_INVOKABLE void savePlayWindowGeometry(int x, int y, int width, int height);
    Q_INVOKABLE bool requestWindowClose();
    Q_INVOKABLE void setWindowVisible(bool visible);
    Q_INVOKABLE void invokeToastAction(const QString& actionToken);
    Q_INVOKABLE void dismissToastAction(const QString& actionToken);
    Q_INVOKABLE void prepareQuitStopScreen();

  signals:
    void stateChanged();
    void errorMessage(const QString& message);
    void actionToast(const QString& message, const QString& severity, const QString& actionLabel,
                     const QString& actionToken);
    void onboardingNeededChanged();
    void showWindowRequested();
    void openDiagnosticsRequested();
    void openSettingsRequested();
    void deepLinkRequested(const QVariantMap& route);
    void quitRequested();
    void railCollapsedChanged();
    void uiScaleChanged();
    void handheldModeChanged();
    void pausedWhileLidClosed();
    void quitScreenStopFinished();

  private:
    struct ConnectionTally {
        int live = 0;
        int total = 0;
        QString firstLabel;
    };
    static ConnectionTally tallyConnections(const QList<models::ConnectionSummary>& conns);
    QString statusTextFor(const ConnectionTally& tally) const;
    QString summaryTextFor(const ConnectionTally& tally) const;
    void onStateChanged();
    void refreshHandheldDetection();
    void syncInputOwnership();

    dish::AppModel* model_ = nullptr;
    source::UiPreferenceStore uiPrefs_;
    dish::input::GamepadNavBridge gamepadNav_;
    composer::AudioVideoSettingsController avSettings_;
    composer::InputOwnershipCoordinator inputOwnership_;
    composer::AppLibraryCoordinator library_;
    std::unique_ptr<composer::ApplyBindingCoordinator> applyCoordinator_;

    std::unique_ptr<UpdateViewModel> updates_;
    std::unique_ptr<SettingsViewModel> settings_;
    std::unique_ptr<ConnectionsViewModel> connections_;
    std::unique_ptr<ControllersViewModel> controllers_;
    std::unique_ptr<BindingSetupViewModel> setup_;
    std::unique_ptr<ApplyBindingViewModel> apply_;
    std::unique_ptr<AppLibraryViewModel> libraryVm_;
    std::unique_ptr<PlayViewModel> play_;
    std::unique_ptr<StreamSettingsViewModel> streamSettings_;
    std::unique_ptr<DiagnosticsViewModel> diagnostics_;

    QString statusText_;
    QString summaryText_;
    bool busy_ = false;
    bool onboardingNeeded_ = false;
    bool startInBackground_ = false;
    bool windowVisible_ = true;
    bool forceHandheld_ = false;
    QString keepAwakeReach_ = QStringLiteral("off");
    QVariantMap pendingDeepLink_;
    ExternalOpenSink externalOpenSink_;

    arch::Observable<source::OnboardingState>::Subscription onboardingSub_;
    arch::Observable<composer::WakeState>::Subscription keepAwakeSub_;

    static constexpr std::size_t kMaxPendingToastActions = 16;
    std::uint64_t nextToastActionId_ = 1;
    std::map<QString, std::function<void()>> toastActions_;
    std::deque<QString> toastActionOrder_;
};

} // namespace dish::qml
