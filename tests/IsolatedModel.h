// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// A whole AppModel for a test, with a stand-in for everything of this PC it would reach.

#pragma once

#include "app/AppModel.h"
#include "FakeWifiEffects.h"
#include "HotPathRig.h"
#include "source/system/SleepMonitor.h"
#include "source/system/TaskbarGateway.h"
#include "source/system/WakeInhibitor.h"
#include "source/tray/NotifyIconShell.h"
#include "source/tray/Win32TrayIcon.h"

#include <QString>

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include <type_traits>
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
    static inline std::atomic<int> scans{0}; // on a thread of the model's own
    std::vector<source::usb::UsbDeviceInfo> enumerate() override {
        ++scans;
        return {};
    }
};

// A sweep that finds nobody and is still going whenever the model lets go of it.
inline QList<models::MoonlightHost> scanUntilCancelled(const std::atomic<bool>* cancelled) {
    while (!cancelled->load()) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    return {};
}

// `wifi` must outlive the model.
inline std::unique_ptr<AppModel> isolatedModel(FakeWifiEffects& wifi) {
    return std::make_unique<AppModel>(AppModel::Surroundings{
        std::make_unique<NoopWakeInhibitor>(), std::make_unique<AlwaysAwake>(),
        std::make_unique<source::Win32TrayIcon>(std::make_unique<NoNotificationArea>()),
        std::make_unique<NoTaskbar>(), std::make_unique<NoUsbPads>(), wifi.effects(),
        &scanUntilCancelled});
}

} // namespace dish::test
