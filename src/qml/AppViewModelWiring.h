// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Composition-root wiring helpers for AppViewModel: builds narrow port structs
// for each of the 10 QML_FOREIGN sub-facades plus stateless deep-link, window
// geometry, stream-capability, and handheld-detection adapters.

#pragma once

#include "Models/Models.h"
#include "Network/MoonlightManager.h"
#include "composer/ApplyBindingCoordinator.h"
#include "core/reducer/HandheldMode.h"
#include "core/screen/StreamQuickSettings.h"
#include "qml/AppLibraryViewModel.h"
#include "qml/BindingSetupViewModel.h"
#include "qml/ConnectionsViewModel.h"
#include "qml/ControllersViewModel.h"
#include "qml/DiagnosticsViewModel.h"
#include "qml/PlayViewModel.h"
#include "qml/SettingsViewModel.h"
#include "qml/StreamSettingsViewModel.h"
#include "qml/UpdateViewModel.h"

#include <QString>
#include <QVariantMap>

#include <functional>

namespace dish {
class AppModel;
} // namespace dish

namespace dish::composer {
class AppLibraryCoordinator;
class AudioVideoSettingsController;
} // namespace dish::composer

namespace dish::input {
class GamepadNavBridge;
} // namespace dish::input

namespace dish::source {
class UiPreferenceStore;
} // namespace dish::source

namespace dish::qml {

struct AppShellHandles {
    dish::AppModel* model = nullptr;
    source::UiPreferenceStore* uiPrefs = nullptr;
    dish::input::GamepadNavBridge* gamepadNav = nullptr;
    composer::AudioVideoSettingsController* avSettings = nullptr;
    composer::AppLibraryCoordinator* library = nullptr;
    std::function<ConnectionsViewModel*()> connections;
    std::function<ControllersViewModel*()> controllers;
    std::function<BindingSetupViewModel*()> setup;
    std::function<SettingsViewModel*()> settings;
    std::function<AppLibraryViewModel*()> libraryVm;
    std::function<PlayViewModel*()> play;
    std::function<QString()> keepAwakeReach;
    std::function<void()> refreshHandheldDetection;
    std::function<void()> syncInputOwnership;
    std::function<void(const QString&)> openExternalUrl;
    std::function<void(const QString&)> postErrorMessage;
    std::function<void(const QString&, const QString&, const QString&, std::function<void()>)>
        postActionToast;
};

struct ConnectionTallySummary {
    int live = 0;
    int total = 0;
    QString firstLabel;
};

ConnectionTallySummary computeConnectionTally(const QList<models::ConnectionSummary>& conns);
QVariantMap deepLinkToVariantMap(const QString& rawUrl);
QVariantMap computeRestoredWindowGeometry(const source::UiPreferenceStore& uiPrefs);
QVariantMap computeRestoredPlayWindowGeometry(const source::UiPreferenceStore& uiPrefs, int hostX,
                                              int hostY, int hostW, int hostH);
reducer::HandheldDetectionInputs collectHandheldInputs(const dish::AppModel& model,
                                                       const source::UiPreferenceStore& uiPrefs,
                                                       dish::input::GamepadNavBridge& gamepadNav,
                                                       bool forceHandheld);

dish::screen::HostStreamCapabilities computeHostCapabilities(dish::AppModel& model,
                                                             const QString& pcId, bool isMoonlight);
net::MoonlightStreamOptions
computeMoonlightStreamOptions(dish::AppModel& model, const QString& pcId,
                              const dish::screen::ResolvedStreamSettings& resolved);

UpdateViewModelPorts makeUpdatePorts(const AppShellHandles& h);
SettingsViewModelPorts makeSettingsPorts(const AppShellHandles& h);
ConnectionsPorts makeConnectionsPorts(const AppShellHandles& h);
ControllersPorts makeControllersPorts(const AppShellHandles& h);
BindingSetupPorts makeBindingSetupPorts(const AppShellHandles& h);
composer::ApplyBindingPort makeApplyBindingPort(const AppShellHandles& h);
AppLibraryPorts makeAppLibraryPorts(const AppShellHandles& h);
StreamSettingsPorts makeStreamSettingsPorts(const AppShellHandles& h);
PlayViewModelPorts makePlayViewModelPorts(const AppShellHandles& h);
DiagnosticsPorts makeDiagnosticsPorts(const AppShellHandles& h);

} // namespace dish::qml
