// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Composition and seam-injection tests for AppModel (WIN-12 & WIN-19).
// Verifies that AppModel wires every ConnectionHub capability callback at
// construction time and delegates all OS/hardware queries through Surroundings.

#include "app/AppModel.h"

#include "core/model/Protocol.h"
#include "InstalledCatalog.h"
#include "IsolatedModel.h"

#include <catch2/catch_test_macros.hpp>

#include <QString>

#include <memory>

using dish::AppModel;
using dish::test::FakeWifiEffects;
using dish::test::isolatedModel;

TEST_CASE(
    "AppModel composition: ConnectionHub receives all 11 capability callbacks at construction",
    "[app-model][composition]") {
    dish::test::ensureApp();
    FakeWifiEffects wifi;
    auto model = isolatedModel(wifi);

    REQUIRE(model->hub() != nullptr);
    CHECK(model->hub()->hasAllCapabilityCallbacks());
    CHECK(model->router() != nullptr);
    CHECK(model->usbManager() != nullptr);
    CHECK(model->screenTransport() != nullptr);
    CHECK(model->mediaSupervisor() != nullptr);
    CHECK(model->multiStream() != nullptr);
    CHECK(model->powerBridge() != nullptr);
    CHECK(model->bluetoothRadio() != nullptr);
    CHECK(model->diagnosticsHandoff() != nullptr);
    CHECK(model->startupGateway() != nullptr);
}

TEST_CASE("AppModel composition: OS seams delegate to injected Surroundings without touching host",
          "[app-model][composition]") {
    dish::test::ensureApp();
    FakeWifiEffects wifi;
    auto model = isolatedModel(
        wifi, std::make_unique<dish::test::AlwaysAwake>(), std::chrono::milliseconds{0}, nullptr,
        nullptr,
        std::make_unique<dish::net::HTTPClient>(new dish::test::FakeSatelliteRest, nullptr));

    // Injected machine identity and hardware probes.
    CHECK(model->machine().model == QStringLiteral("Test PC"));
    CHECK(model->machine().os == QStringLiteral("Windows 11 Test"));
    CHECK_FALSE(model->readPowerStatus().has_value());
    CHECK(model->countUsbHostControllers() == 2);

    // Injected startup gateway toggles in memory without touching HKCU Run.
    CHECK(model->startupGateway()->status() == dish::source::StartupStatus::Disabled);
    CHECK(model->startupGateway()->setEnabled(true));
    CHECK(model->startupGateway()->status() == dish::source::StartupStatus::Enabled);

    // High-resolution timer uses injected SchedulerGateway once the model is started.
    model->start();
    CHECK_FALSE(model->isHighResTimerHeld());
    model->setInputInspectionActive(true);
    CHECK(model->isHighResTimerHeld());
    model->setInputInspectionActive(false);
    CHECK_FALSE(model->isHighResTimerHeld());

    // Joystick remap override round-trip and clear.
    dish::input::JoystickRemap custom;
    const auto aIdx = static_cast<std::size_t>(dish::input::RemapButton::A);
    custom.buttons[aIdx] = 7;
    model->setJoystickRemap(0x1234, 0x5678, custom);
    CHECK(model->remapFor(0x1234, 0x5678).buttons[aIdx] == 7);
    model->clearJoystickRemap(0x1234, 0x5678);
    CHECK(model->remapFor(0x1234, 0x5678).buttons[aIdx] ==
          dish::input::JoystickRemap{}.buttons[aIdx]);

    // Default-constructed Surroundings leaves every port seam empty with default goodbye wait.
    AppModel::Surroundings empty{};
    CHECK(empty.audio == nullptr);
    CHECK(empty.mediaViewer == nullptr);
    CHECK(empty.mediaControls == nullptr);
    CHECK(empty.startup == nullptr);
    CHECK(empty.scheduler == nullptr);
    CHECK(empty.controllerDb == nullptr);
    CHECK(empty.crashBackend == nullptr);
    CHECK(empty.goodbyeWait == std::chrono::milliseconds{1000});

    // Binding a slot through ConnectionHub exercises all 11 AppModel capability callbacks
    // across both enabled and disabled motion/rumble forwarding states.
    dish::models::DiscoveredServer srv;
    srv.name = QStringLiteral("Composition PC");
    srv.ip = QStringLiteral("10.0.0.42");
    srv.udpPort = 9877;
    srv.machineId = QStringLiteral("m-comp-1");
    model->wifi()->connectTo(srv);
    auto* const conn = model->wifi()->get(srv.id());
    REQUIRE(conn != nullptr);
    model->featureSettings()->setMotionForwardingEnabled(true);
    model->featureSettings()->setRumbleForwardingEnabled(true);
    model->hub()->bind(QStringLiteral("sdl:1"), srv.id());
    const auto desc = conn->descriptorFor(QStringLiteral("sdl:1"));
    REQUIRE(desc.has_value());
    CHECK(desc->type == dish::proto::kControllerTypeXbox);

    model->featureSettings()->setMotionForwardingEnabled(false);
    model->featureSettings()->setRumbleForwardingEnabled(false);
    model->hub()->bind(QStringLiteral("sdl:1"), srv.id());
    const auto descDisabled = conn->descriptorFor(QStringLiteral("sdl:1"));
    REQUIRE(descDisabled.has_value());
    CHECK((descDisabled->caps & dish::proto::kCapMotion) == 0U);
    CHECK((descDisabled->caps & dish::proto::kCapRumble) == 0U);

    // Null optional probe seams degrade cleanly to std::nullopt.
    AppModel nullProbeModel(AppModel::Surroundings{
        .inhibitor = std::make_unique<dish::test::NoopWakeInhibitor>(),
        .sleepMonitor = std::make_unique<dish::test::AlwaysAwake>(),
        .tray = std::make_unique<dish::source::Win32TrayIcon>(
            std::make_unique<dish::test::NoNotificationArea>()),
        .taskbar = std::make_unique<dish::test::NoTaskbar>(),
        .usb =
            [](const dish::controllerdb::PadModelResolver& m) {
                return std::make_unique<dish::test::NoUsbPads>(m);
            },
        .wifi = wifi.effects(),
        .moonlightScan = &dish::test::scanUntilCancelled,
        .machineAnchor = std::make_shared<dish::test::InMemoryMachineAnchor>(),
        .connectionSettings = nullptr,
        .httpClient =
            std::make_unique<dish::net::HTTPClient>(new dish::test::FakeSatelliteRest, nullptr),
        .audio = nullptr,
        .mediaViewer = std::make_unique<dish::test::FakeMediaViewerPort>(),
        .mediaControls = std::make_unique<dish::test::FakeSystemMediaControlsPort>(),
        .startup = std::make_unique<dish::test::NoopStartupGateway>(),
        .scheduler = nullptr,
        .controllerDb = std::make_unique<dish::test::NoopControllerDbPort>(),
        .crashBackend = std::make_unique<dish::test::NoopCrashReportingBackend>(),
        .bluetoothProbe = [] { return dish::source::BluetoothRadioState{false, false}; },
        .mailShell = dish::test::noopMailShell(),
        .machineIdentity = dish::test::testMachineIdentity(),
        .readPowerStatus = nullptr,
        .countUsbHostControllers = nullptr,
        .goodbyeWait = std::chrono::milliseconds{0}});
    CHECK_FALSE(nullProbeModel.readPowerStatus().has_value());
    CHECK_FALSE(nullProbeModel.countUsbHostControllers().has_value());
    nullProbeModel.start();
    nullProbeModel.setInputInspectionActive(true);
    CHECK_FALSE(nullProbeModel.isHighResTimerHeld());
    nullProbeModel.setInputInspectionActive(false);

    // Controller mic indicator & toggleAllMics safe with zero armed slots.
    CHECK(model->micIndicator() == dish::reducer::MicIndicatorState::Hidden);
    model->toggleAllMics();
    CHECK(model->micIndicator() == dish::reducer::MicIndicatorState::Hidden);
}
