// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// A whole AppModel for a test, with a stand-in for everything of this PC it would reach.

#pragma once

#include "app/AppModel.h"
#include "core/controllerdb/PadModel.h"
#include "FakeSatelliteRest.h"
#include "FakeWifiEffects.h"
#include "HotPathRig.h"
#include "fakes/FakeMediaViewerPort.h"
#include "repository/MachineAnchorPort.h"
#include "source/audio/AudioDeviceGateway.h"
#include "source/controllerdb/ControllerDbGateway.h"
#include "source/controllerdb/ControllerDbStore.h"
#include "source/inputrate/SlotInputRates.h"
#include "source/system/SleepMonitor.h"
#include "source/system/StartupRegistration.h"
#include "source/system/TaskbarGateway.h"
#include "source/system/ThreadPriority.h"
#include "source/system/WakeInhibitor.h"
#include "source/tray/NotifyIconShell.h"
#include "source/tray/Win32TrayIcon.h"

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

class NoopAudioGateway final : public source::audio::AudioDeviceGateway {
  public:
    std::vector<std::string> captureDeviceNames() override { return {}; }
    std::vector<std::string> playbackDeviceNames() override { return {}; }
    int playbackDeviceChannels(const std::string&) override { return 0; }
    int openCapture(const std::string&,
                    std::function<void(const std::int16_t*, std::size_t)>) override {
        return source::audio::kNoAudioDevice;
    }
    void closeCapture(int) override {}
    int openPlayback(const std::string&, int) override { return source::audio::kNoAudioDevice; }
    bool queuePlayback(int, const std::int16_t*, std::size_t) override { return false; }
    std::size_t queuedPlaybackBytes(int) override { return 0; }
    void resumePlayback(int) override {}
    void closePlayback(int) override {}
};

class NoopStartupGateway final : public source::StartupGateway {
  public:
    source::StartupStatus status() const override { return status_; }
    bool setEnabled(bool enabled) override {
        status_ = enabled ? source::StartupStatus::Enabled : source::StartupStatus::Disabled;
        return true;
    }

  private:
    source::StartupStatus status_ = source::StartupStatus::Disabled;
};

class NoopSchedulerGateway final : public source::SchedulerGateway {
  public:
    void* joinGamesTask() override { return nullptr; }
    void leaveGamesTask(void*) override {}
    std::optional<int> threadPriority() override { return std::nullopt; }
    bool setThreadPriority(int) override { return true; }
    bool beginTimerPeriod(unsigned periodMs) override {
        lastPeriodMs = periodMs;
        ++begins;
        return true;
    }
    void endTimerPeriod(unsigned periodMs) override {
        lastPeriodMs = periodMs;
        ++ends;
    }
    unsigned lastPeriodMs = 0;
    int begins = 0;
    int ends = 0;
};

class NoopControllerDbPort final : public source::controllerdb::ControllerDbPort {
  public:
    void get(const QString&, const QByteArray&, Callback done) override {
        if (done) {
            source::controllerdb::DbReply reply{};
            reply.status = 304;
            done(reply);
        }
    }
    void cancel() override {}
};

class NoopCrashReportingBackend final : public composer::CrashReportingBackend {
  public:
    void setEnabled(bool enabled) override { enabled_ = enabled; }
    bool enabled_ = false;
};

inline source::MailShell noopMailShell() {
    return {[](const source::DiagnosticsMail&) -> std::optional<unsigned long> { return 0UL; },
            [](const QByteArray&) {}, [](const QString&) {}};
}

inline source::MachineIdentity testMachineIdentity() {
    return source::MachineIdentity{QStringLiteral("Test PC"), QStringLiteral("Windows 11 Test"),
                                   QStringLiteral("x86_64"), 11};
}

// `wifi` must outlive the model.
// Each call gets a fresh per-instance InMemoryMachineAnchor unless the caller
// passes a shared one explicitly, so test cases in the same shard never couple
// through a process-wide mutable anchor singleton.
inline std::unique_ptr<AppModel>
isolatedModel(FakeWifiEffects& wifi,
              std::unique_ptr<source::SleepMonitor> power = std::make_unique<AlwaysAwake>(),
              std::chrono::milliseconds goodbyeWait = std::chrono::milliseconds{0},
              std::shared_ptr<repository::MachineAnchorPort> anchor = nullptr,
              std::shared_ptr<QSettings> connectionSettings = nullptr,
              std::unique_ptr<net::HTTPClient> httpClient = nullptr) {
    if (anchor == nullptr) { anchor = std::make_shared<InMemoryMachineAnchor>(); }
    return std::make_unique<AppModel>(AppModel::Surroundings{
        .inhibitor = std::make_unique<NoopWakeInhibitor>(),
        .sleepMonitor = std::move(power),
        .tray = std::make_unique<source::Win32TrayIcon>(std::make_unique<NoNotificationArea>()),
        .taskbar = std::make_unique<NoTaskbar>(),
        .usb =
            [](const controllerdb::PadModelResolver& m) { return std::make_unique<NoUsbPads>(m); },
        .wifi = wifi.effects(),
        .moonlightScan = &scanUntilCancelled,
        .machineAnchor = std::move(anchor),
        .connectionSettings = std::move(connectionSettings),
        .httpClient = std::move(httpClient),
        .audio = std::make_unique<NoopAudioGateway>(),
        .mediaViewer = std::make_unique<FakeMediaViewerPort>(),
        .mediaControls = std::make_unique<FakeSystemMediaControlsPort>(),
        .startup = std::make_unique<NoopStartupGateway>(),
        .scheduler = std::make_unique<NoopSchedulerGateway>(),
        .controllerDb = std::make_unique<NoopControllerDbPort>(),
        .crashBackend = std::make_unique<NoopCrashReportingBackend>(),
        .bluetoothProbe = [] { return source::BluetoothRadioState{false, false}; },
        .mailShell = noopMailShell(),
        .machineIdentity = testMachineIdentity(),
        .readPowerStatus = []() -> std::optional<diagnostics::PowerStatusBytes> {
            return std::nullopt;
        },
        .countUsbHostControllers = []() -> std::optional<int> { return 2; },
        .goodbyeWait = goodbyeWait});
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
