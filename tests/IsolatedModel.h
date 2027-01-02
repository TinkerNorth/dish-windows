// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// A whole AppModel for a test, with a stand-in for everything of this PC it would reach.

#pragma once

#include "app/AppModel.h"
#include "core/controllerdb/PadModel.h"
#include "FakeWifiEffects.h"
#include "HotPathRig.h"
#include "source/controllerdb/ControllerDbStore.h"
#include "source/inputrate/SlotInputRates.h"
#include "source/system/SleepMonitor.h"
#include "source/system/TaskbarGateway.h"
#include "source/system/WakeInhibitor.h"
#include "source/tray/NotifyIconShell.h"
#include "source/tray/Win32TrayIcon.h"
#include "repository/MachineAnchorPort.h"

#include <QString>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace dish::test {

// Leaving something out never means the real one.
static_assert(!std::is_default_constructible_v<AppModel>);

class NoopWakeInhibitor final : public source::WakeInhibitor {
  public:
    void apply(reducer::KeepAwakeReach reach, const QString&) override { held_ = reach; }
    reducer::KeepAwakeReach held() const override { return held_; }

  private:
    reducer::KeepAwakeReach held_ = reducer::KeepAwakeReach::None;
};

class AlwaysAwake final : public source::SleepMonitor {
  public:
    void start() override {}
    void stop() override {}
};

class NoNotificationArea final : public source::NotifyIconShell {
  public:
    bool notify(DWORD, NOTIFYICONDATAW&) override { return true; }
};

// These two count, outside themselves: a model that ignored one would have destroyed it.
class NoTaskbar final : public source::TaskbarGateway {
  public:
    static inline int overlays = 0;
    void attachWindow(void*) override {}
    void setOverlay(const reducer::TaskbarOverlayState&) override { ++overlays; }
    void setProgress(const reducer::TaskbarProgressState&) override {}
    void setJumpList(const std::vector<reducer::JumpListPcEntry>&) override {}
};

class NoUsbPads final : public hotpath::FakeDualSenseGateway {
  public:
    static inline const controllerdb::PadModelResolver* models = nullptr; // the last model's
    // On a thread of the model's own, and as long as one is held.
    static inline std::atomic<int> scans{0};
    static inline std::atomic<bool> held{false};
    explicit NoUsbPads(const controllerdb::PadModelResolver& handedOver) { models = &handedOver; }
    std::vector<source::usb::UsbDeviceInfo> enumerate() override {
        ++scans;
        held.wait(true);
        return {};
    }
};

// A sweep that finds nobody and is still going whenever the model lets go of it.
inline QList<models::MoonlightHost> scanUntilCancelled(const std::atomic<bool>* cancelled) {
    while (!cancelled->load()) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    return {};
}

class InMemoryMachineAnchor final : public repository::MachineAnchorPort {
  public:
    explicit InMemoryMachineAnchor(std::string guid = "11111111-2222-3333-4444-555555555555")
        : machineGuid_{reducer::AnchorReadStatus::Ok, std::move(guid)} {}

    reducer::AnchorRead readMachineGuid() const override { return machineGuid_; }
    reducer::AnchorRead readLocalAnchor() const override { return localAnchor_; }
    bool writeLocalAnchor(const std::string& token) override {
        if (!allowWrite) { return false; }
        localAnchor_ = {reducer::AnchorReadStatus::Ok, token};
        return true;
    }

    reducer::AnchorRead machineGuid_;
    reducer::AnchorRead localAnchor_{reducer::AnchorReadStatus::Missing, {}};
    bool allowWrite = true;
};

// Shared process-local in-memory anchor for isolatedModel() so repeated test startups
// on the private hive stay on one fake machine without touching HKLM or %LOCALAPPDATA%.
inline std::shared_ptr<InMemoryMachineAnchor> defaultTestMachineAnchor() {
    static auto anchor = std::make_shared<InMemoryMachineAnchor>();
    return anchor;
}

// `wifi` must outlive the model.
inline std::unique_ptr<AppModel>
isolatedModel(FakeWifiEffects& wifi,
              std::unique_ptr<source::SleepMonitor> power = std::make_unique<AlwaysAwake>(),
              std::chrono::milliseconds goodbyeWait = std::chrono::milliseconds{0},
              std::shared_ptr<repository::MachineAnchorPort> anchor = defaultTestMachineAnchor(),
              std::shared_ptr<QSettings> connectionSettings = nullptr) {
    return std::make_unique<AppModel>(AppModel::Surroundings{
        std::make_unique<NoopWakeInhibitor>(), std::move(power),
        std::make_unique<source::Win32TrayIcon>(std::make_unique<NoNotificationArea>()),
        std::make_unique<NoTaskbar>(),
        [](const controllerdb::PadModelResolver& m) { return std::make_unique<NoUsbPads>(m); },
        wifi.effects(), &scanUntilCancelled, std::move(anchor), std::move(connectionSettings),
        goodbyeWait});
}

} // namespace dish::test

namespace dish {

// What a case has to see or set inside a model.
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
    static source::controllerdb::ControllerDbStore& controllerDb(AppModel& model) {
        return *model.controllerDbStore_;
    }
};

} // namespace dish
