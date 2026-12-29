// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Owns the Diagnostics session workflows: Input Inspector + StickBench polling,
// Direct controller 20-report capture, host snapshot collection, and power/USB
// device-fact reads. Pure Qt6::Core: zero QVariant*, zero tr().

#pragma once

#include "Input/GamepadInputProcessor.h"
#include "composer/HostSnapshotCollector.h"
#include "core/diagnostics/DeviceFacts.h"
#include "core/diagnostics/Json.h"
#include "core/diagnostics/ReportCapture.h"
#include "core/diagnostics/UsbDescriptors.h"
#include "core/input/StickHealth.h"
#include "core/ports/IClock.h"
#include "core/reducer/BenchRuns.h"

#include <QObject>
#include <QString>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace dish::composer {

struct DiagnosticsSessionPort {
    std::function<void(bool active)> setInputInspectionActive;
    std::function<input::GamepadInputProcessor::Inspection(const std::string& slotId)> inspectInput;
    std::function<void(const QString& slotId, reducer::BenchTest test)> startBench;
    std::function<void(const QString& slotId, reducer::BenchTest test)> endBenchTest;
    std::function<void(const QString& slotId, reducer::BenchTest test)> cancelBench;

    std::function<bool(const QString& slotId)> armDirectCapture;
    std::function<std::vector<diagnostics::CapturedReport>(const QString& slotId)>
        directCapturedReports;
    std::function<std::optional<diagnostics::UsbHardwareFacts>(const QString& slotId)>
        directHardwareFacts;

    std::function<std::vector<std::string>()> askableLiveSatellites;
    std::function<std::optional<diagnostics::PowerStatusBytes>()> readPowerStatus;
    std::function<std::optional<int>()> countUsbHostControllers;
};

class DiagnosticsSessionCoordinator : public QObject {
    Q_OBJECT

  public:
    static constexpr int kInspectionPollMs = 33;
    static constexpr int kCapturePollMs = 100;
    static constexpr int kCapturePolls = 20;

    DiagnosticsSessionCoordinator(DiagnosticsSessionPort port, HostSnapshotGateway* snapshotGateway,
                                  ports::IClock* clock, ports::ITimerScheduler* scheduler,
                                  QObject* parent = nullptr);
    ~DiagnosticsSessionCoordinator() override;

    DiagnosticsSessionCoordinator(const DiagnosticsSessionCoordinator&) = delete;
    DiagnosticsSessionCoordinator& operator=(const DiagnosticsSessionCoordinator&) = delete;

    // ── Input Inspector & StickBench ─────────────────────────────────────────
    void startInputInspection(const QString& slotId);
    void stopInputInspection();
    void startStickTest(input::StickTestKind kind);
    bool isInspecting() const noexcept { return !inspectedSlotId_.isEmpty(); }
    QString inspectedSlotId() const { return inspectedSlotId_; }
    const input::StickBench& stickBench() const noexcept { return stickBench_; }
    std::int64_t steadyNowMs() const noexcept;

    // ── Direct Controller Capture ────────────────────────────────────────────
    bool captureController(const QString& slotId);
    QString captureSlotId() const { return captureSlotId_; }
    std::optional<diagnostics::CaptureProgress> captureProgress() const noexcept {
        return captureProgress_;
    }
    std::optional<diagnostics::Json> captureJsonFor(const QString& slotId,
                                                    const QString& reportSlotId) const;

    // ── Support Report Preparation & Device Facts ────────────────────────────
    bool reportReady() const noexcept { return reportReady_; }
    void readDeviceFacts();
    void prepareReport();
    const HostSnapshots& hostSnapshots() const noexcept { return hostSnapshots_; }
    std::optional<diagnostics::PowerStatusBytes> powerStatus() const noexcept {
        return powerStatus_;
    }
    std::optional<int> usbHostControllers() const noexcept { return usbHostControllers_; }

    void stop();

  signals:
    void inputSampled(const dish::input::GamepadInputProcessor::Inspection& inspected);
    void stickBenchChanged(std::int64_t nowMs);
    void controllerCaptureChanged();
    void reportReadyChanged();

  private:
    struct StoredCapture {
        diagnostics::UsbHardwareFacts hardware;
        std::vector<diagnostics::RestReport> reports;
    };

    static reducer::BenchTest benchTestOfStickKind(input::StickTestKind kind);
    void dropStickTest();
    void onInspectionTick();
    void onCaptureTick();
    void finishCapture(diagnostics::CaptureProgress progress);
    void onHostSnapshots(int generation, HostSnapshots snapshots);

    DiagnosticsSessionPort port_;
    HostSnapshotCollector snapshotCollector_;
    ports::IClock* clock_ = nullptr;
    ports::ITimerScheduler* scheduler_ = nullptr;
    ports::TimerHandle inspectionTimer_ = ports::kInvalidTimerHandle;
    ports::TimerHandle captureTimer_ = ports::kInvalidTimerHandle;

    QString inspectedSlotId_;
    input::StickBench stickBench_;

    QString captureSlotId_;
    int capturePolls_ = 0;
    std::optional<diagnostics::CaptureProgress> captureProgress_;
    std::map<QString, StoredCapture> captures_;

    HostSnapshots hostSnapshots_;
    std::optional<diagnostics::PowerStatusBytes> powerStatus_;
    std::optional<int> usbHostControllers_;
    bool reportReady_ = false;
    int reportGeneration_ = 0;
};

} // namespace dish::composer
