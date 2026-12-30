// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Deterministic performance and idle-power guardrails:
// - applyUsbPollRates() updates USB poll Hz via slotRatesChanged() without triggering
//   AppModel::rebuild(), SlotRouter::republish(), AppViewModel::stateChanged(), or
//   AppViewModel::deadzonesChanged().
// - 1 Hz input rate ticks update only rate roles on SlotListModel with zero coarse churn.
// - SDLGamepadBridge drops off its 2,000 Hz pump cadence while attached pads are idle/unbound
//   and wakes immediately when high-rate demand engages.
// - SpeakerPlayoutEngine never holds its voice-table mutex across blocking WASAPI open/close.

#include "app/AppModel.h"
#include "FakeAudioGateway.h"
#include "HotPathRig.h"
#include "Input/GamepadInputProcessor.h"
#include "Input/SDLGamepadBridge.h"
#include "InstalledCatalog.h"
#include "IsolatedModel.h"
#include "Models/Models.h"
#include "app/SlotRouter.h"
#include "core/reducer/DirectPadKey.h"
#include "qml/AppViewModel.h"
#include "qml/SlotListModel.h"
#include "source/audio/SpeakerPlayoutEngine.h"
#include "source/inputrate/SlotInputRates.h"
#include "source/usb/UsbGamepadManager.h"

#include <catch2/catch_test_macros.hpp>

#include <QList>
#include <QModelIndex>
#include <QObject>
#include <QString>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace dish {

class AppModelTestAccess {
  public:
    using DirectPads = AppModel::DirectPads;
    static std::uint64_t rebuildCount(const AppModel& model) { return model.rebuildCount_; }
    static std::uint64_t routerPublishCount(const AppModel& model) {
        return model.router_ != nullptr ? model.router_->publishCount() : 0;
    }
    static void seedDirectSlot(AppModel& model, const models::ControllerSlot& slot) {
        model.state_.slotList.clear();
        model.state_.slotList.append(slot);
        emit model.stateChanged();
    }
    static bool applyUsbPollRates(AppModel& model, const AppModel::DirectPads& pads,
                                  std::int64_t nowMs,
                                  const std::function<std::int64_t(int)>& completions) {
        return model.applyUsbPollRatesWithReader(pads, nowMs, completions);
    }
    static void applyInputRates(AppModel& model, const source::SlotInputRatesMap& rates) {
        model.onInputRatesChanged(rates);
    }
};

} // namespace dish

namespace {

namespace hp = dish::test::hotpath;

bool bridgeListsPad(const dish::input::SDLGamepadBridge& bridge, const QString& id) {
    const auto devs = bridge.devices();
    return std::any_of(devs.begin(), devs.end(), [&id](const auto& d) { return d.id == id; });
}

class ReentrantCheckGateway final : public dish::test::FakeAudioGateway {
  public:
    dish::source::audio::SpeakerPlayoutEngine* engine = nullptr;
    std::atomic<int> openProbesPassed{0};
    std::atomic<int> closeProbesPassed{0};

    int openPlayback(const std::string& deviceName, int channels) override {
        if (engine != nullptr) {
            std::thread probe([this] { (void)engine->playingFor("probe-slot"); });
            probe.join();
            openProbesPassed.fetch_add(1, std::memory_order_relaxed);
        }
        return FakeAudioGateway::openPlayback(deviceName, channels);
    }

    void closePlayback(int handle) override {
        if (engine != nullptr) {
            std::thread probe([this] { (void)engine->playingFor("probe-slot"); });
            probe.join();
            closeProbesPassed.fetch_add(1, std::memory_order_relaxed);
        }
        FakeAudioGateway::closePlayback(handle);
    }
};

} // namespace

TEST_CASE("applyUsbPollRates and 1 Hz input rate ticks never trigger AppModel rebuild, router "
          "republish, AppViewModel stateChanged, or deadzonesChanged",
          "[perf][appmodel][appvm]") {
    dish::test::ensureApp();
    dish::test::FakeWifiEffects wifi;
    const auto model = dish::test::isolatedModel(wifi);
    dish::qml::AppViewModel vm(model.get());

    const dish::reducer::DirectPadKey key{0x054C, 0x0CE6};
    const QString slotId = QString::fromStdString(dish::reducer::directSlotId(key));

    dish::models::ControllerSlot directSlot;
    directSlot.id = slotId;
    directSlot.name = QStringLiteral("DualSense Wireless Controller");
    directSlot.vendorId = key.vendorId;
    directSlot.productId = key.productId;
    directSlot.usbDirect = true;
    dish::AppModelTestAccess::seedDirectSlot(*model, directSlot);

    int modelStateSignals = 0;
    int modelRateSignals = 0;
    int vmStateSignals = 0;
    int vmDeadzoneSignals = 0;
    int slotDataChanges = 0;
    int slotModelResets = 0;
    int slotRowsMutated = 0;
    QList<int> lastSlotRoles;

    QObject::connect(model.get(), &dish::AppModel::stateChanged, [&] { ++modelStateSignals; });
    QObject::connect(model.get(), &dish::AppModel::slotRatesChanged, [&] { ++modelRateSignals; });
    QObject::connect(&vm, &dish::qml::AppViewModel::stateChanged, [&] { ++vmStateSignals; });
    QObject::connect(vm.controllers(), &dish::qml::ControllersViewModel::deadzonesChanged,
                     [&] { ++vmDeadzoneSignals; });
    QObject::connect(vm.controllers()->slotModel(), &QAbstractItemModel::modelAboutToBeReset,
                     [&] { ++slotModelResets; });
    QObject::connect(vm.controllers()->slotModel(), &QAbstractItemModel::rowsInserted,
                     [&] { ++slotRowsMutated; });
    QObject::connect(vm.controllers()->slotModel(), &QAbstractItemModel::rowsRemoved,
                     [&] { ++slotRowsMutated; });
    QObject::connect(vm.controllers()->slotModel(), &QAbstractItemModel::dataChanged,
                     [&](const QModelIndex&, const QModelIndex&, const QList<int>& roles) {
                         ++slotDataChanges;
                         lastSlotRoles = roles;
                     });

    const std::uint64_t rebuildsBefore = dish::AppModelTestAccess::rebuildCount(*model);
    const std::uint64_t publishesBefore = dish::AppModelTestAccess::routerPublishCount(*model);

    const dish::AppModelTestAccess::DirectPads pads{
        dish::source::usb::UsbGamepadManager::DirectPad{key, /*syntheticId=*/42}};

    // Baseline sample, then 1000 Hz, then ±1 Hz jitter ticks (999 Hz, 1001 Hz).
    std::int64_t count = 1000;
    const auto reader = [&count](int) -> std::int64_t { return count; };
    CHECK_FALSE(dish::AppModelTestAccess::applyUsbPollRates(*model, pads, 1000, reader));
    count += 1000;
    CHECK(dish::AppModelTestAccess::applyUsbPollRates(*model, pads, 2000, reader));
    count += 999;
    CHECK(dish::AppModelTestAccess::applyUsbPollRates(*model, pads, 3000, reader));
    count += 1001;
    CHECK(dish::AppModelTestAccess::applyUsbPollRates(*model, pads, 4000, reader));

    CHECK(dish::AppModelTestAccess::rebuildCount(*model) == rebuildsBefore);
    CHECK(dish::AppModelTestAccess::routerPublishCount(*model) == publishesBefore);
    CHECK(modelStateSignals == 0);
    CHECK(vmStateSignals == 0);
    CHECK(vmDeadzoneSignals == 0);
    CHECK(slotModelResets == 0);
    CHECK(slotRowsMutated == 0);
    CHECK(modelRateSignals == 3);
    CHECK(slotDataChanges == 3);
    CHECK(lastSlotRoles.contains(dish::qml::SlotListModel::PollHzRole));
    CHECK_FALSE(lastSlotRoles.contains(dish::qml::SlotListModel::ClaimInProgressRole));
    CHECK(
        vm.controllers()
            ->slotModel()
            ->data(vm.controllers()->slotModel()->index(0, 0), dish::qml::SlotListModel::PollHzRole)
            .toInt() == 1001);

    // 1 Hz input-rate ticks patch SlotListModel without stateChanged() or deadzonesChanged().
    dish::source::SlotInputRatesMap rates;
    rates[slotId.toStdString()] = dish::source::SlotInputRates{250, 250, 500, 500};
    dish::AppModelTestAccess::applyInputRates(*model, rates);

    CHECK(dish::AppModelTestAccess::rebuildCount(*model) == rebuildsBefore);
    CHECK(dish::AppModelTestAccess::routerPublishCount(*model) == publishesBefore);
    CHECK(modelStateSignals == 0);
    CHECK(vmStateSignals == 0);
    CHECK(vmDeadzoneSignals == 0);
    CHECK(slotModelResets == 0);
    CHECK(slotRowsMutated == 0);
    CHECK(modelRateSignals == 4);
    CHECK(slotDataChanges == 4);
    CHECK(lastSlotRoles.contains(dish::qml::SlotListModel::GamepadHzRole));
    CHECK(vm.controllers()
              ->slotModel()
              ->data(vm.controllers()->slotModel()->index(0, 0),
                     dish::qml::SlotListModel::GamepadHzRole)
              .toInt() == 250);
}

TEST_CASE("SDLGamepadBridge drops off 2,000 Hz pacing while an attached pad is unbound and idle",
          "[perf][sdl-bridge][idle-power]") {
    dish::test::ensureApp();
    dish::input::GamepadInputProcessor processor;
    dish::input::SDLGamepadBridge bridge(&processor);
    bridge.setAllowSdlVirtualForTest(true);
    SDL_GetTicks64();
    bridge.start();
    REQUIRE(hp::pumpUntil([] { return SDL_WasInit(SDL_INIT_GAMECONTROLLER) != 0; }));

    std::optional<hp::VirtualPad> pad;
    pad.emplace("Idle pacing pad");
    REQUIRE(pad->ok());
    const QString padId = pad->deviceId();
    REQUIRE(hp::pumpUntil([&] { return bridgeListsPad(bridge, padId); }));

    // Attached but unbound and not inspecting -> coarse idle wait (~20 Hz max, never 2 kHz).
    REQUIRE(hp::pumpUntil([&] { return !bridge.isHighRatePumping(); }, 500));
    const std::uint64_t idleStart = bridge.pumpCycles();
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    const std::uint64_t idleCycles = bridge.pumpCycles() - idleStart;
    CHECK(idleCycles <= 25U);

    // Activating high-rate demand wakes the bridge immediately and engages fast pumping.
    bridge.setHighRateActive(true);
    REQUIRE(hp::pumpUntil([&] { return bridge.isHighRatePumping(); }, 500));
    const std::uint64_t activeStart = bridge.pumpCycles();
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    const std::uint64_t activeCycles = bridge.pumpCycles() - activeStart;
    CHECK(activeCycles >= 50U);

    // Clearing demand drops back to coarse idle cadence.
    bridge.setHighRateActive(false);
    REQUIRE(hp::pumpUntil([&] { return !bridge.isHighRatePumping(); }, 500));

    // Regression: when all attached pads are suppressed (e.g. Direct-claimed USB twin) while
    // high-rate demand is active, the SDL thread must sleep on idle cadence (zero busy-spin) and
    // wake immediately once suppression is lifted.
    bridge.setSuppressedDeviceIds({padId.toStdString()});
    bridge.setHighRateActive(true);
    REQUIRE(hp::pumpUntil([&] { return !bridge.isHighRatePumping(); }, 500));
    const std::uint64_t suppressedStart = bridge.pumpCycles();
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    const std::uint64_t suppressedCycles = bridge.pumpCycles() - suppressedStart;
    CHECK(suppressedCycles <= 25U);

    // Lifting suppression wakes the idle SDL thread immediately into high-rate pumping.
    bridge.setSuppressedDeviceIds({});
    REQUIRE(hp::pumpUntil([&] { return bridge.isHighRatePumping(); }, 500));
    bridge.setHighRateActive(false);
    REQUIRE(hp::pumpUntil([&] { return !bridge.isHighRatePumping(); }, 500));

    pad.reset();
    REQUIRE(hp::pumpUntil([&] { return !bridgeListsPad(bridge, padId); }));
    bridge.stop();
}

TEST_CASE("SpeakerPlayoutEngine does not hold its voice-table lock across openPlayback or "
          "closePlayback",
          "[perf][audio][playout]") {
    ReentrantCheckGateway gateway;
    dish::source::audio::SpeakerPlayoutEngine engine(&gateway, {},
                                                     dish::source::audio::PlayoutDispatch::Inline);
    gateway.engine = &engine;

    dish::source::audio::SpeakerVoiceTarget target;
    target.connectionId = "sat-1";
    target.controllerIndex = 0;
    target.slotId = "slot-1";
    target.playbackDeviceName = "Controller Speaker";
    target.lane = dish::source::audio::PlayoutLane::Speaker;
    target.deviceChannels = 2;

    engine.reconcile({target});
    CHECK(gateway.openProbesPassed.load() == 1);
    CHECK(engine.playingFor("slot-1"));

    engine.reconcile({});
    CHECK(gateway.closeProbesPassed.load() == 1);
    CHECK_FALSE(engine.playingFor("slot-1"));
}
