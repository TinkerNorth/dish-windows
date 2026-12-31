// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// QML type identities for the view-model types that live in dish_core.
//
// dish_core deliberately links no Qml: the tests exercise AppViewModel and the
// two role models without the Quick stack, so those classes cannot carry
// QML_ELEMENT themselves. These QML_FOREIGN declarations do it for them from
// the Dish target, which is the Dish.Chrome module's backing target, so
// qmltyperegistrar writes the types into the module's generated qmltypes. That
// is what lets qmllint resolve `App.statusText` and friends statically instead
// of reporting every one of them as an unqualified access.
//
// They do NOT replace the runtime registrations in QmlEntryPoint. Under this
// target's LTCG the generated QQmlModuleRegistration initializer is stripped,
// so a declarative-only name may never reach the engine at all. App's create()
// therefore hands back the very instance QmlEntryPoint registered by value:
// whichever of the two registrations the engine resolves, QML sees one object.

#pragma once

#include "Input/GamepadNavBridge.h"
#include "qml/AppLibraryModel.h"
#include "qml/AppLibraryViewModel.h"
#include "qml/AppViewModel.h"
#include "qml/ApplyBindingViewModel.h"
#include "qml/BindingSetupViewModel.h"
#include "qml/ConnectionListModel.h"
#include "qml/ConnectionsViewModel.h"
#include "qml/ControllersViewModel.h"
#include "qml/DiagnosticsViewModel.h"
#include "qml/PlayTelemetryModel.h"
#include "qml/PlayUiController.h"
#include "qml/PlayViewModel.h"
#include "qml/SettingsViewModel.h"
#include "qml/SlotListModel.h"
#include "qml/StreamSettingsViewModel.h"
#include "qml/UpdateViewModel.h"

#include <QPointer>
#include <QtQml/qqmlregistration.h>

class QJSEngine;
class QQmlEngine;

namespace dish::chrome {

// The application view model, spelled `App` in QML.
struct AppViewModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::AppViewModel)
    QML_NAMED_ELEMENT(App)
    QML_SINGLETON

  public:
    // QmlEntryPoint owns the instance on its stack and publishes it here before
    // the engine exists, so the factory below can never be asked first.
    static void setInstance(dish::qml::AppViewModel* instance) { s_instance = instance; }

    static dish::qml::AppViewModel* create(QQmlEngine*, QJSEngine*) { return s_instance; }

  private:
    inline static QPointer<dish::qml::AppViewModel> s_instance;
};

// Uncreatable: instances are only ever vended through App.slotModel /
// App.connectionModel, but QML must be able to name the type in a delegate.
struct SlotListModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::SlotListModel)
    QML_NAMED_ELEMENT(SlotListModel)
    QML_UNCREATABLE("SlotListModel is owned by AppViewModel")
};

struct ConnectionListModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::ConnectionListModel)
    QML_NAMED_ELEMENT(ConnectionListModel)
    QML_UNCREATABLE("ConnectionListModel is owned by AppViewModel")
};

struct GamepadNavBridgeForeign {
    Q_GADGET
    QML_FOREIGN(dish::input::GamepadNavBridge)
    QML_NAMED_ELEMENT(GamepadNavBridge)
    QML_UNCREATABLE("GamepadNavBridge is owned by AppViewModel")
};

struct AppLibraryModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::AppLibraryModel)
    QML_NAMED_ELEMENT(AppLibraryModel)
    QML_UNCREATABLE("AppLibraryModel is owned by AppViewModel")
};

struct PlayUiControllerForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::PlayUiController)
    QML_NAMED_ELEMENT(PlayUiController)
    QML_UNCREATABLE("PlayUiController is owned by AppViewModel")
};

struct UpdateViewModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::UpdateViewModel)
    QML_NAMED_ELEMENT(UpdateViewModel)
    QML_UNCREATABLE("UpdateViewModel is owned by AppViewModel")
};

struct ApplyBindingViewModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::ApplyBindingViewModel)
    QML_NAMED_ELEMENT(ApplyBindingViewModel)
    QML_UNCREATABLE("ApplyBindingViewModel is owned by AppViewModel")
};

struct SettingsViewModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::SettingsViewModel)
    QML_NAMED_ELEMENT(SettingsViewModel)
    QML_UNCREATABLE("SettingsViewModel is owned by AppViewModel")
};

struct StreamSettingsViewModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::StreamSettingsViewModel)
    QML_NAMED_ELEMENT(StreamSettingsViewModel)
    QML_UNCREATABLE("StreamSettingsViewModel is owned by AppViewModel")
};

struct AppLibraryViewModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::AppLibraryViewModel)
    QML_NAMED_ELEMENT(AppLibraryViewModel)
    QML_UNCREATABLE("AppLibraryViewModel is owned by AppViewModel")
};

struct ConnectionsViewModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::ConnectionsViewModel)
    QML_NAMED_ELEMENT(ConnectionsViewModel)
    QML_UNCREATABLE("ConnectionsViewModel is owned by AppViewModel")
};

struct ControllersViewModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::ControllersViewModel)
    QML_NAMED_ELEMENT(ControllersViewModel)
    QML_UNCREATABLE("ControllersViewModel is owned by AppViewModel")
};

struct BindingSetupViewModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::BindingSetupViewModel)
    QML_NAMED_ELEMENT(BindingSetupViewModel)
    QML_UNCREATABLE("BindingSetupViewModel is owned by AppViewModel")
};

struct PlayViewModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::PlayViewModel)
    QML_NAMED_ELEMENT(PlayViewModel)
    QML_UNCREATABLE("PlayViewModel is owned by AppViewModel")
};

struct PlayTelemetryModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::PlayTelemetryModel)
    QML_NAMED_ELEMENT(PlayTelemetryModel)
    QML_UNCREATABLE("PlayTelemetryModel is owned by PlayViewModel")
};

struct DiagnosticsViewModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::DiagnosticsViewModel)
    QML_NAMED_ELEMENT(DiagnosticsViewModel)
    QML_UNCREATABLE("DiagnosticsViewModel is owned by AppViewModel")
};

} // namespace dish::chrome
