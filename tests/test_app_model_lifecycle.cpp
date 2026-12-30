// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Lifecycle & teardown UAF regression guards (Round 4 Wave 2):
// - Repeated AppModel construct / start / destroy cycles tear down in strict
//   reverse dependency order with zero dangling QObject children or observer callbacks.
// - SlotRouter::~SlotRouter() detaches GamepadInputProcessor::setSink(nullptr) before
//   waiting quiescent so late input publishes cannot dereference a dead router.
// - PowerLifecycleBridge::prepareQuitStopScreen() is strictly idempotent.
// - Destroying AppViewModel while an async Wifi/Moonlight callback is pending does not UAF.
// - The App singleton's QML factory never hands out an AppViewModel that has died.

#include "app/AppModel.h"
#include "app/SlotRouter.h"
#include "FakeWifiEffects.h"
#include "HotPathRig.h"
#include "Input/GamepadInputProcessor.h"
#include "InstalledCatalog.h"
#include "Network/ConnectionHub.h"
#include "Network/ConnectionStore.h"
#include "Network/WifiConnectionManager.h"
#include "composer/MultiStreamController.h"
#include "composer/PowerLifecycleBridge.h"
#include "qml/AppViewModel.h"
#include "qml/chrome/ForeignTypes.h"
#include "source/system/QtTimerScheduler.h"
#include "source/system/SleepMonitor.h"
#include "source/system/TaskbarGateway.h"
#include "source/system/WakeInhibitor.h"
#include "source/tray/NotifyIconShell.h"
#include "source/tray/Win32TrayIcon.h"

#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QString>

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include <vector>

namespace {

namespace hp = dish::test::hotpath;

class NoopWakeInhibitor final : public dish::source::WakeInhibitor {
  public:
    void apply(dish::reducer::KeepAwakeReach reach, const QString&) override { held_ = reach; }
    dish::reducer::KeepAwakeReach held() const override { return held_; }

  private:
    dish::reducer::KeepAwakeReach held_ = dish::reducer::KeepAwakeReach::None;
};

class AlwaysAwake final : public dish::source::SleepMonitor {
  public:
    void start() override {}
    void stop() override {}
};

class NoNotificationArea final : public dish::source::NotifyIconShell {
  public:
    bool notify(DWORD, NOTIFYICONDATAW&) override { return true; }
};

// These two count, outside themselves: a model that ignored one would have destroyed it.
class NoTaskbar final : public dish::source::TaskbarGateway {
  public:
    static inline int overlays = 0;
    void attachWindow(void*) override {}
    void setOverlay(const dish::reducer::TaskbarOverlayState&) override { ++overlays; }
    void setProgress(const dish::reducer::TaskbarProgressState&) override {}
    void setJumpList(const std::vector<dish::reducer::JumpListPcEntry>&) override {}
};

class NoUsbPads final : public hp::FakeDualSenseGateway {
  public:
    static inline std::atomic<int> scans{0}; // on a thread of the model's own
    std::vector<dish::source::usb::UsbDeviceInfo> enumerate() override {
        ++scans;
        return {};
    }
};

// A sweep that finds nobody and is still going whenever the model lets go of it.
QList<dish::models::MoonlightHost> scanUntilCancelled(const std::atomic<bool>* cancelled) {
    while (!cancelled->load()) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    return {};
}

// `wifi` must outlive the model.
std::unique_ptr<dish::AppModel> isolatedModel(dish::test::FakeWifiEffects& wifi) {
    return std::make_unique<dish::AppModel>(dish::AppModel::Surroundings{
        std::make_unique<NoopWakeInhibitor>(), std::make_unique<AlwaysAwake>(),
        std::make_unique<dish::source::Win32TrayIcon>(std::make_unique<NoNotificationArea>()),
        std::make_unique<NoTaskbar>(), std::make_unique<NoUsbPads>(), wifi.effects(),
        &scanUntilCancelled});
}

} // namespace

TEST_CASE("AppModel survives repeated construct, start, and ordered teardown cycles",
          "[lifecycle][appmodel]") {
    dish::test::ensureApp();

    dish::test::FakeWifiEffects wifi;
    for (int cycle = 0; cycle < 2; ++cycle) {
        auto model = isolatedModel(wifi);
        model->start();
        QCoreApplication::processEvents();
        CHECK(model->moonlight()->isScanning());
        CHECK(wifi.scansStarted() == cycle + 1);
        CHECK(model->wifi() != nullptr);
        CHECK(model->hub() != nullptr);
        CHECK(model->router() != nullptr);
        CHECK(model->screenRegistry() != nullptr);
        CHECK(model->mediaSupervisor() != nullptr);
        CHECK(model->multiStream() != nullptr);
        CHECK(model->powerBridge() != nullptr);
        model.reset();
        QCoreApplication::processEvents();
    }
}

TEST_CASE("A started model shows itself on the taskbar it was handed", "[lifecycle][appmodel]") {
    // Not checked with the Jump List: a model with a taskbar of its own would write the real one.
    dish::test::ensureApp();
    dish::test::FakeWifiEffects wifi;
    const auto model = isolatedModel(wifi);
    const int before = NoTaskbar::overlays;
    model->start();
    CHECK(NoTaskbar::overlays > before);
}

TEST_CASE("A started model looks for USB pads through the gateway it was handed",
          "[lifecycle][appmodel]") {
    dish::test::ensureApp();
    dish::test::FakeWifiEffects wifi;
    const auto model = isolatedModel(wifi);
    const int before = NoUsbPads::scans;
    model->start();
    CHECK(hp::pumpUntil([&] { return NoUsbPads::scans > before; }));
}

TEST_CASE("SlotRouter destructor detaches GamepadInputProcessor sink cleanly",
          "[lifecycle][slotrouter]") {
    dish::test::ensureApp();

    dish::input::GamepadInputProcessor processor;
    dish::net::ConnectionStore store;
    dish::net::WifiConnectionManager wifi(&store);
    dish::net::ConnectionHub hub(&wifi, &store);

    {
        dish::SlotRouter::Dependencies deps;
        deps.hub = &hub;
        deps.wifi = &wifi;
        deps.processor = &processor;
        dish::SlotRouter router(deps);
        router.attach();
    }

    // Publishing input after SlotRouter destruction must not dereference a dangling sink.
    dish::input::GamepadInputProcessor::DeviceState state{};
    state.wButtons = dish::input::GamepadInputProcessor::Buttons::kA;
    processor.publish("slot-after-destroy", state);
    CHECK(processor.actuationCount() >= 1U);
}

TEST_CASE("PowerLifecycleBridge::prepareQuitStopScreen is strictly idempotent",
          "[lifecycle][power]") {
    dish::test::ensureApp();

    dish::composer::PowerLifecycleBridge bridge(nullptr, nullptr, nullptr, nullptr, nullptr,
                                                nullptr, nullptr, nullptr);
    CHECK_FALSE(bridge.isShutDown());

    int doneCalls = 0;
    bridge.prepareQuitStopScreen([&] { ++doneCalls; });
    CHECK(bridge.isShutDown());
    CHECK(doneCalls == 1);

    // Second invocation (e.g. QCoreApplication::aboutToQuit racing approveClose()) must
    // still invoke its completion callback immediately without re-running teardown.
    bridge.prepareQuitStopScreen([&] { ++doneCalls; });
    CHECK(bridge.isShutDown());
    CHECK(doneCalls == 2);
}

TEST_CASE("AppViewModel destruction cancels pending async custom-connection callback safely",
          "[lifecycle][appvm]") {
    dish::test::ensureApp();

    dish::test::FakeWifiEffects wifi;
    auto model = isolatedModel(wifi);
    std::function<void(const QStringList&)> capturedResolve;
    model->moonlight()->setCustomProbeEffectsForTest(
        [&](const QString&, QObject*, std::function<void(const QStringList&)> done) {
            capturedResolve = std::move(done);
        },
        [](const QString&, int, QObject*,
           std::function<void(const dish::net::MoonlightXmlResponse&)>) {});

    {
        dish::qml::AppViewModel vm(model.get());
        CHECK(vm.connections()->addCustomConnection(QStringLiteral("moonlight"),
                                                    QStringLiteral("127.0.0.1"),
                                                    QStringLiteral("Test PC"), 0));
    }

    // Fire the deferred async resolver AFTER AppViewModel is already destroyed: must not crash.
    if (capturedResolve) { capturedResolve(QStringList{QStringLiteral("127.0.0.1")}); }
    QCoreApplication::processEvents();
    SUCCEED();
}

TEST_CASE("The App singleton's QML factory forgets an AppViewModel that has died",
          "[lifecycle][appvm]") {
    dish::test::ensureApp();
    using dish::chrome::AppViewModelForeign;

    dish::test::FakeWifiEffects wifi;
    const auto model = isolatedModel(wifi);
    {
        dish::qml::AppViewModel vm(model.get());
        AppViewModelForeign::setInstance(&vm);
        CHECK(AppViewModelForeign::create(nullptr, nullptr) == &vm);
    }
    CHECK(AppViewModelForeign::create(nullptr, nullptr) == nullptr);
}

TEST_CASE("AppModel teardown while started with Moonlight hosts does not restart discovery or "
          "timers",
          "[lifecycle][appmodel]") {
    dish::test::ensureApp();

    dish::test::FakeWifiEffects wifi;
    auto model = isolatedModel(wifi);
    model->start();
    model->moonlight()->addManualHost(QStringLiteral("192.0.2.11"),
                                      QStringLiteral("Test Moonlight"));
    model->setPriorityDiscoveryActive(true);
    QCoreApplication::processEvents();

    int discoveryChangedDuringTeardown = 0;
    QObject::connect(model.get(), &dish::AppModel::discoveryActiveChanged, model.get(),
                     [&] { ++discoveryChangedDuringTeardown; });

    // Destroy while started + discovery active + Moonlight host registered: disconnecting hosts
    // must NOT re-enter reconcileForegroundDiscovery() or restart discovery/timers.
    model.reset();
    QCoreApplication::processEvents();
    CHECK(discoveryChangedDuringTeardown == 0);
}

TEST_CASE("AppViewModel destructor clears MultiStreamController settings resolver hook",
          "[lifecycle][appvm]") {
    dish::test::ensureApp();

    dish::test::FakeWifiEffects wifi;
    auto model = isolatedModel(wifi);
    REQUIRE(model->multiStream() != nullptr);
    CHECK_FALSE(model->multiStream()->hasSettingsResolver());
    {
        dish::qml::AppViewModel vm(model.get());
        CHECK(model->multiStream()->hasSettingsResolver());
    }
    // After AppViewModel dies, the settings resolver callback MUST be cleared so multiStream
    // never dereferences a dangling AppViewModel `this`.
    CHECK_FALSE(model->multiStream()->hasSettingsResolver());
    QCoreApplication::processEvents();
}

TEST_CASE("QtTimerScheduler safely cancels repeating timer inside its own callback and defers "
          "single-shot timer deletion",
          "[lifecycle][timer]") {
    dish::test::ensureApp();

    dish::source::QtTimerScheduler scheduler;
    int repeatFires = 0;
    dish::ports::TimerHandle repeatHandle = dish::ports::kInvalidTimerHandle;
    repeatHandle = scheduler.scheduleRepeating(1, [&] {
        ++repeatFires;
        scheduler.cancel(repeatHandle);
    });

    int onceFires = 0;
    const auto onceHandle = scheduler.scheduleOnce(1, [&] { ++onceFires; });

    QElapsedTimer deadline;
    deadline.start();
    while (deadline.elapsed() < 2000 && (repeatFires < 1 || onceFires < 1)) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }
    // Pump extra ticks to confirm the canceled repeating timer never fires again and deleteLater
    // completes cleanly.
    QElapsedTimer settle;
    settle.start();
    while (settle.elapsed() < 30) { QCoreApplication::processEvents(QEventLoop::AllEvents, 5); }

    CHECK(repeatFires == 1);
    CHECK(onceFires == 1);
    CHECK_FALSE(scheduler.isActive(repeatHandle));
    CHECK_FALSE(scheduler.isActive(onceHandle));
}
