// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/DiagnosticsSessionCoordinator.h"

#include "core/input/InputReadout.h"
#include "source/diagnostics/DiagnosticsBundleJson.h"

#include <QDateTime>
#include <QPointer>

#include <utility>

namespace dish::composer {

DiagnosticsSessionCoordinator::DiagnosticsSessionCoordinator(DiagnosticsSessionPort port,
                                                             HostSnapshotGateway* snapshotGateway,
                                                             ports::IClock* clock,
                                                             ports::ITimerScheduler* scheduler,
                                                             QObject* parent)
    : QObject(parent), port_(std::move(port)), snapshotCollector_(*snapshotGateway), clock_(clock),
      scheduler_(scheduler) {}

DiagnosticsSessionCoordinator::~DiagnosticsSessionCoordinator() { stop(); }

void DiagnosticsSessionCoordinator::stop() {
    if (scheduler_ != nullptr) {
        if (inspectionTimer_ != ports::kInvalidTimerHandle) {
            scheduler_->cancel(inspectionTimer_);
            inspectionTimer_ = ports::kInvalidTimerHandle;
        }
        if (captureTimer_ != ports::kInvalidTimerHandle) {
            scheduler_->cancel(captureTimer_);
            captureTimer_ = ports::kInvalidTimerHandle;
        }
    }
    if (!inspectedSlotId_.isEmpty()) {
        if (port_.setInputInspectionActive) { port_.setInputInspectionActive(false); }
        inspectedSlotId_.clear();
    }
}

std::int64_t DiagnosticsSessionCoordinator::steadyNowMs() const noexcept {
    return clock_ != nullptr ? static_cast<std::int64_t>(clock_->steadyNowUs() / 1'000ULL) : 0;
}

reducer::BenchTest DiagnosticsSessionCoordinator::benchTestOfStickKind(input::StickTestKind kind) {
    return kind == input::StickTestKind::Drift ? reducer::BenchTest::StickDrift
                                               : reducer::BenchTest::StickRange;
}

void DiagnosticsSessionCoordinator::startInputInspection(const QString& slotId) {
    if (slotId != inspectedSlotId_) { dropStickTest(); }
    inspectedSlotId_ = slotId;
    if (port_.setInputInspectionActive) { port_.setInputInspectionActive(true); }
    if (scheduler_ != nullptr && inspectionTimer_ == ports::kInvalidTimerHandle) {
        QPointer<DiagnosticsSessionCoordinator> self(this);
        inspectionTimer_ = scheduler_->scheduleRepeating(kInspectionPollMs, [self] {
            if (self != nullptr) { self->onInspectionTick(); }
        });
    }
    onInspectionTick();
}

void DiagnosticsSessionCoordinator::dropStickTest() {
    const bool measuring = stickBench_.phase() == input::StickTestPhase::Running;
    if (measuring && !inspectedSlotId_.isEmpty() && port_.cancelBench) {
        port_.cancelBench(inspectedSlotId_, benchTestOfStickKind(stickBench_.kind()));
    }
    stickBench_.clear();
}

void DiagnosticsSessionCoordinator::stopInputInspection() {
    if (scheduler_ != nullptr && inspectionTimer_ != ports::kInvalidTimerHandle) {
        scheduler_->cancel(inspectionTimer_);
        inspectionTimer_ = ports::kInvalidTimerHandle;
    }
    if (port_.setInputInspectionActive) { port_.setInputInspectionActive(false); }
    dropStickTest();
    inspectedSlotId_.clear();
    emit inputSampled(input::GamepadInputProcessor::Inspection{});
    emit stickBenchChanged(steadyNowMs());
}

void DiagnosticsSessionCoordinator::startStickTest(input::StickTestKind kind) {
    if (inspectedSlotId_.isEmpty()) { return; }
    const std::int64_t now = steadyNowMs();
    stickBench_.start(kind, now);
    if (port_.startBench) { port_.startBench(inspectedSlotId_, benchTestOfStickKind(kind)); }
    emit stickBenchChanged(now);
}

void DiagnosticsSessionCoordinator::onInspectionTick() {
    if (inspectedSlotId_.isEmpty()) { return; }
    const auto seen = port_.inspectInput ? port_.inspectInput(inspectedSlotId_.toStdString())
                                         : input::GamepadInputProcessor::Inspection{};
    emit inputSampled(seen);
    if (seen.raw.has_value()) {
        stickBench_.sample(input::stickSampleOf(seen.raw->lx, seen.raw->ly),
                           input::stickSampleOf(seen.raw->rx, seen.raw->ry));
    }
    const std::int64_t now = steadyNowMs();
    const bool wasRunning = stickBench_.phase() == input::StickTestPhase::Running;
    stickBench_.advance(now);
    const bool justEnded = wasRunning && stickBench_.phase() != input::StickTestPhase::Running;
    if (justEnded && port_.endBenchTest) {
        port_.endBenchTest(inspectedSlotId_, benchTestOfStickKind(stickBench_.kind()));
    }
    emit stickBenchChanged(now);
}

bool DiagnosticsSessionCoordinator::captureController(const QString& slotId) {
    const bool running = captureProgress_ == diagnostics::CaptureProgress::Capturing;
    if (running || !port_.armDirectCapture || !port_.armDirectCapture(slotId)) { return false; }
    captureSlotId_ = slotId;
    capturePolls_ = 0;
    captureProgress_ = diagnostics::CaptureProgress::Capturing;
    if (scheduler_ != nullptr) {
        if (captureTimer_ != ports::kInvalidTimerHandle) { scheduler_->cancel(captureTimer_); }
        QPointer<DiagnosticsSessionCoordinator> self(this);
        captureTimer_ = scheduler_->scheduleRepeating(kCapturePollMs, [self] {
            if (self != nullptr) { self->onCaptureTick(); }
        });
    }
    emit controllerCaptureChanged();
    return true;
}

void DiagnosticsSessionCoordinator::onCaptureTick() {
    ++capturePolls_;
    const std::size_t kept =
        port_.directCapturedReports ? port_.directCapturedReports(captureSlotId_).size() : 0U;
    const bool live =
        port_.directHardwareFacts && port_.directHardwareFacts(captureSlotId_).has_value();
    const diagnostics::CaptureProgress progress =
        diagnostics::captureProgress(kept, capturePolls_, kCapturePolls, live);
    if (progress == diagnostics::CaptureProgress::Capturing) { return; }
    finishCapture(progress);
}

void DiagnosticsSessionCoordinator::finishCapture(diagnostics::CaptureProgress progress) {
    if (scheduler_ != nullptr && captureTimer_ != ports::kInvalidTimerHandle) {
        scheduler_->cancel(captureTimer_);
        captureTimer_ = ports::kInvalidTimerHandle;
    }
    captureProgress_ = progress;
    const auto hardware =
        port_.directHardwareFacts ? port_.directHardwareFacts(captureSlotId_) : std::nullopt;
    if (progress == diagnostics::CaptureProgress::Captured && hardware.has_value()) {
        const auto reports = port_.directCapturedReports
                                 ? port_.directCapturedReports(captureSlotId_)
                                 : std::vector<diagnostics::CapturedReport>{};
        const std::int64_t wallMs =
            clock_ != nullptr ? clock_->nowMs() : QDateTime::currentMSecsSinceEpoch();
        captures_[captureSlotId_] = StoredCapture{
            *hardware, diagnostics::restReportsOf(reports, diagnostics::captureClockMs(), wallMs)};
    } else {
        captures_.erase(captureSlotId_);
        captureProgress_ = diagnostics::CaptureProgress::Failed;
    }
    emit controllerCaptureChanged();
}

std::optional<std::string>
DiagnosticsSessionCoordinator::captureJsonFor(const QString& slotId,
                                              const QString& reportSlotId) const {
    if (reportSlotId.isEmpty() || slotId != reportSlotId) { return std::nullopt; }
    const auto kept = captures_.find(slotId);
    if (kept == captures_.end()) { return std::nullopt; }
    return source::captureJsonString(kept->second.hardware, kept->second.reports);
}

void DiagnosticsSessionCoordinator::readDeviceFacts() {
    if (port_.readPowerStatus) { powerStatus_ = port_.readPowerStatus(); }
    if (port_.countUsbHostControllers) { usbHostControllers_ = port_.countUsbHostControllers(); }
}

void DiagnosticsSessionCoordinator::prepareReport() {
    const int generation = ++reportGeneration_;
    readDeviceFacts();
    if (reportReady_) {
        reportReady_ = false;
        emit reportReadyChanged();
    }
    const std::vector<std::string> live =
        port_.askableLiveSatellites ? port_.askableLiveSatellites() : std::vector<std::string>{};
    QPointer<DiagnosticsSessionCoordinator> self(this);
    snapshotCollector_.collect(live, [self, generation](HostSnapshots snapshots) {
        if (self != nullptr) { self->onHostSnapshots(generation, std::move(snapshots)); }
    });
}

void DiagnosticsSessionCoordinator::onHostSnapshots(int generation, HostSnapshots snapshots) {
    if (generation != reportGeneration_) { return; }
    hostSnapshots_ = std::move(snapshots);
    reportReady_ = true;
    emit reportReadyChanged();
}

} // namespace dish::composer
