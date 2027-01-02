// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Direct unit tests for all 10 QML_FOREIGN sub-facades + PlayTelemetryModel
// constructed over narrow stub/fake ports with ZERO AppModel dependency
// (Round 4 Wave 5/6 contract + ERR-R4-12).

#include "InstalledCatalog.h"
#include "Models/Models.h"
#include "composer/AppLibraryCoordinator.h"
#include "composer/ApplyBindingCoordinator.h"
#include "composer/AudioVideoSettingsController.h"
#include "composer/MediaPipelineSupervisor.h"
#include "composer/MultiStreamController.h"
#include "qml/AppLibraryViewModel.h"
#include "qml/ApplyBindingViewModel.h"
#include "qml/BindingSetupViewModel.h"
#include "qml/ConnectionsViewModel.h"
#include "qml/ControllersViewModel.h"
#include "qml/DiagnosticsViewModel.h"
#include "qml/PlayTelemetryModel.h"
#include "qml/PlayViewModel.h"
#include "qml/SettingsViewModel.h"
#include "qml/StreamSettingsViewModel.h"
#include "qml/UpdateViewModel.h"
#include "source/store/UiPreferenceStore.h"

#include <catch2/catch_test_macros.hpp>

#include <QList>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <memory>

TEST_CASE("All 10 QML_FOREIGN sub-facades construct and serve domain state without AppModel",
          "[qml][facades][direct]") {
    dish::test::ensureApp();

    // 1. UpdateViewModel
    {
        QString openedUrl;
        dish::qml::UpdateViewModelPorts ports;
        ports.openExternalUrl = [&](const QString& url) { openedUrl = url; };
        dish::qml::UpdateViewModel vm(std::move(ports));
        CHECK(vm.updatePhase() == QStringLiteral("idle"));
        CHECK_FALSE(vm.updateRequired());
        CHECK(vm.updateVersion().isEmpty());
    }

    // 2. ApplyBindingViewModel
    {
        dish::composer::ApplyBindingCoordinator coord(dish::composer::ApplyBindingPort{}, nullptr);
        dish::qml::ApplyBindingViewModel vm(&coord);
        CHECK_FALSE(vm.applyInFlight());
        CHECK(vm.applyElapsedMs() == 0);
        vm.cancelApply();
    }

    // 3. SettingsViewModel
    {
        dish::source::UiPreferenceStore uiPrefs;
        int hudChanges = 0;
        dish::qml::SettingsViewModelPorts ports;
        ports.uiPrefs = &uiPrefs;
        ports.onTelemetryHudChanged = [&] { ++hudChanges; };
        dish::qml::SettingsViewModel vm(std::move(ports));
        CHECK_FALSE(vm.donateSponsorsUrl().isEmpty());
        CHECK_FALSE(vm.donateKofiUrl().isEmpty());
        CHECK_FALSE(vm.donateBmacUrl().isEmpty());
        vm.setClipboardSyncMode(QStringLiteral("manual"));
        CHECK(vm.clipboardSyncMode() == QStringLiteral("manual"));
        vm.setTelemetryHudMode(QStringLiteral("compact"));
        CHECK(vm.telemetryHudMode() == QStringLiteral("compact"));
        CHECK(vm.playTelemetryHudEnabled());
        CHECK(hudChanges >= 1);
        vm.setTelemetryHudMode(QStringLiteral("off"));
        CHECK_FALSE(vm.playTelemetryHudEnabled());
        vm.setThemeAppliedSink({});
    }

    // 4. StreamSettingsViewModel
    {
        dish::composer::AudioVideoSettingsController av;
        dish::qml::StreamSettingsPorts ports;
        dish::qml::StreamSettingsViewModel vm(&av, std::move(ports));
        const QVariantMap global = vm.globalStreamSettings();
        CHECK(global.contains(QStringLiteral("autoDisplaySummary")));
        CHECK(global.contains(QStringLiteral("hasOverrides")));
        vm.saveGlobalStreamSettings(QVariantMap{{QStringLiteral("hdr"), QStringLiteral("off")}});
        vm.resetGlobalStreamSettings();
    }

    // 5. AppLibraryViewModel
    {
        dish::composer::AppLibraryCoordinator library;
        dish::qml::AppLibraryPorts ports;
        dish::qml::AppLibraryViewModel vm(&library, std::move(ports));
        REQUIRE(vm.gamesModel() != nullptr);
        REQUIRE(vm.launchersModel() != nullptr);
        vm.bindLibraryPc(QStringLiteral("mid:test-pc"));
        const QVariantMap view = vm.appLibraryView(QStringLiteral("mid:test-pc"), QString(),
                                                   QStringLiteral("all"), QStringLiteral("recent"));
        CHECK(view.contains(QStringLiteral("totalCount")));
        CHECK(view.contains(QStringLiteral("posters")));
        const QVariantList menu = vm.libraryAppContextMenuItems(false, false, false, false);
        CHECK_FALSE(menu.isEmpty());
    }

    // 6. BindingSetupViewModel
    {
        QString openedExternal;
        dish::qml::BindingSetupPorts ports;
        ports.catalogState = [] {
            dish::source::CatalogState st;
            st.phase = dish::core::AsyncPhase::Error;
            st.error = dish::source::CatalogError::Unreachable;
            return st;
        };
        ports.isMoonlightHost = [](const QString& id) {
            return id.startsWith(QLatin1String("ml:"));
        };
        ports.openExternalUrl = [&](const QString& url) { openedExternal = url; };
        dish::qml::BindingSetupViewModel vm(std::move(ports));
        CHECK_FALSE(vm.emulateLoading());
        CHECK_FALSE(vm.emulateError().isEmpty());
        CHECK(vm.moonlightTypeOptions().size() == 4);
        CHECK(vm.hostSlotCapacityFor(QStringLiteral("ml:host-1")) == 4);
        CHECK(vm.hostSlotCapacityFor(QStringLiteral("mid:sat-1")) == 16);
        vm.openBluetoothSettings();
        CHECK(openedExternal == QStringLiteral("ms-settings:bluetooth"));
    }

    // 7. ConnectionsViewModel
    {
        dish::qml::ConnectionsPorts ports;
        dish::qml::ConnectionsViewModel vm(std::move(ports));
        CHECK(vm.moonlightMaxControllers() == 4);
        CHECK(vm.satellitePinDigits() >= 4);
        CHECK(vm.connectionModel() != nullptr);

        int pairingSucceededCount = 0;
        QObject::connect(&vm, &dish::qml::ConnectionsViewModel::pairingSucceeded,
                         [&] { ++pairingSucceededCount; });

        dish::models::ConnectionSummary online;
        online.id = QStringLiteral("mid:desk-1");
        online.label = QStringLiteral("Desk PC");
        online.live = dish::models::LinkState::Connected;
        online.trust = dish::reducer::SatelliteTrust::Paired;
        dish::models::ConnectionSummary keyless;
        keyless.id = QStringLiteral("mid:keyless-1");
        keyless.label = QStringLiteral("Backup PC");
        keyless.live = dish::models::LinkState::Saved;
        keyless.trust = dish::reducer::SatelliteTrust::NotPaired;
        dish::models::DiscoveredServer target;
        target.name = QStringLiteral("Living Room");
        target.machineId = QStringLiteral("living-1");

        vm.onModelStateChanged({online, keyless}, target);
        CHECK(vm.onlineCount() == 1);
        CHECK(vm.connectionCount() == 1);
        CHECK(vm.firstOnlineName() == QStringLiteral("Desk PC"));
        CHECK(vm.pairingActive());
        CHECK(vm.pairingServerName() == QStringLiteral("Living Room"));
        CHECK(pairingSucceededCount == 1);
        CHECK_FALSE(
            vm.pcContextMenuItems(true, true, false, false, false, false, false, true).isEmpty());
    }

    // 8. ControllersViewModel
    {
        dish::models::ControllerSlot slot;
        slot.id = QStringLiteral("sdl:1");
        slot.name = QStringLiteral("Test Pad");
        slot.bindable = true;
        slot.liveRates.gamepadHz = 125;

        dish::qml::ControllersPorts ports;
        ports.allSlots = [&] { return QList<dish::models::ControllerSlot>{slot}; };
        ports.slotById = [&](const QString& sid) -> const dish::models::ControllerSlot* {
            return sid == slot.id ? &slot : nullptr;
        };
        dish::qml::ControllersViewModel vm(std::move(ports));
        int stateSignals = 0;
        int rateSignals = 0;
        int deadzoneSignals = 0;
        QObject::connect(&vm, &dish::qml::ControllersViewModel::stateChanged,
                         [&] { ++stateSignals; });
        QObject::connect(&vm, &dish::qml::ControllersViewModel::slotRatesChanged,
                         [&] { ++rateSignals; });
        QObject::connect(&vm, &dish::qml::ControllersViewModel::deadzonesChanged,
                         [&] { ++deadzoneSignals; });

        vm.onModelStateChanged({slot}, {});
        CHECK(vm.slotCount() == 1);
        CHECK(vm.unboundControllerCount() == 1);
        CHECK(vm.defaultPadSlotId() == QStringLiteral("sdl:1"));
        CHECK(stateSignals == 1);

        // 1 Hz rate tick updates SlotListModel in-place with ZERO stateChanged / deadzonesChanged.
        slot.liveRates.gamepadHz = 250;
        vm.onSlotRatesChanged({slot});
        CHECK(stateSignals == 1);
        CHECK(deadzoneSignals == 0);
        CHECK(rateSignals == 1);
        CHECK(vm.slotModel()->rowCount() == 1);
        CHECK(vm.slotPathPhase(QStringLiteral("sdl:1")) == QStringLiteral("routed"));
        CHECK_FALSE(
            vm.controllerContextMenuItems(true, false, true, false, true, false, false).isEmpty());
        CHECK_FALSE(vm.bindingContextMenuItems(QStringLiteral("reconnect")).isEmpty());
    }

    // 9. DiagnosticsViewModel
    {
        dish::qml::DiagnosticsPorts ports;
        ports.machine.model = QStringLiteral("TestRig");
        ports.machine.os = QStringLiteral("Windows 11");
        ports.machine.arch = QStringLiteral("x86_64");
        dish::qml::DiagnosticsViewModel vm(std::move(ports));
        CHECK(vm.machineModel() == QStringLiteral("TestRig"));
        CHECK(vm.osVersion() == QStringLiteral("Windows 11"));
        CHECK_FALSE(vm.reportReady());
        CHECK(vm.controllerCapture().value(QStringLiteral("state")).toString() ==
              QStringLiteral("idle"));
        CHECK_FALSE(vm.reportPreview(QStringLiteral("other"), QStringLiteral("hello"), QString())
                        .isEmpty());
        vm.setTelemetryActive(true);
        vm.setWindowVisible(false);
        vm.setTelemetryActive(false);
    }
}

TEST_CASE("PlayTelemetryModel isolates 2 Hz statsTick from PlayViewModel::screenStateChanged and "
          "~PlayViewModel clears MultiStreamController::settingsResolver",
          "[qml][facades][play][telemetry][lifecycle]") {
    dish::test::ensureApp();

    dish::composer::MediaPipelineSupervisor media(nullptr, nullptr, nullptr, nullptr, nullptr,
                                                  nullptr, nullptr);
    dish::composer::MultiStreamController multiStream(nullptr, nullptr, &media, nullptr);
    CHECK_FALSE(multiStream.hasSettingsResolver());

    {
        dish::qml::PlayViewModelPorts ports;
        ports.mediaSupervisor = &media;
        ports.multiStream = &multiStream;
        dish::qml::PlayViewModel playVm(std::move(ports));

        CHECK(multiStream.hasSettingsResolver());
        REQUIRE(playVm.overlay() != nullptr);
        REQUIRE(playVm.telemetry() != nullptr);

        int telemetryTicks = 0;
        int screenStateSignals = 0;
        QObject::connect(playVm.telemetry(), &dish::qml::PlayTelemetryModel::screenStatsChanged,
                         [&] { ++telemetryTicks; });
        QObject::connect(&playVm, &dish::qml::PlayViewModel::screenStateChanged,
                         [&] { ++screenStateSignals; });

        // 10 consecutive 2 Hz stats ticks must emit 10 PlayTelemetryModel::screenStatsChanged()
        // and ZERO coarse PlayViewModel::screenStateChanged() fan-outs.
        for (int i = 0; i < 10; ++i) { emit media.statsTick(); }
        CHECK(telemetryTicks == 10);
        CHECK(screenStateSignals == 0);

        // PlayViewModel mode, pointer lock, destination, and escape resolution work standalone.
        CHECK(playVm.sessionInputMode() == QStringLiteral("game"));
        playVm.toggleSessionInputMode();
        CHECK(playVm.sessionInputMode() == QStringLiteral("desktop"));
        playVm.setPointerLocked(true);
        CHECK(playVm.pointerLocked());
        playVm.setPlayDestination(QStringLiteral("mid:desk-1"), QStringLiteral("cast"),
                                  QStringLiteral("tv-1"), QStringLiteral("Living Room TV"));
        const QVariantMap dest = playVm.playDestinationFor(QStringLiteral("mid:desk-1"));
        CHECK(dest.value(QStringLiteral("kind")).toString() == QStringLiteral("cast"));
        CHECK(dest.value(QStringLiteral("targetId")).toString() == QStringLiteral("tv-1"));
        CHECK(playVm.resolvePlayEscapeAction(false, true, false) ==
              QStringLiteral("dismissOverlay"));
    }

    // Destroying PlayViewModel MUST clear MultiStreamController's settingsResolver hook.
    CHECK_FALSE(multiStream.hasSettingsResolver());
}
