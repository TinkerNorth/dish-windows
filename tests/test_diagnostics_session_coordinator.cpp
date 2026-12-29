// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "InstalledCatalog.h"
#include "composer/DiagnosticsSessionCoordinator.h"
#include "fakes/FakeClock.h"

#include <catch2/catch_test_macros.hpp>

#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

using dish::composer::DiagnosticsSessionCoordinator;
using dish::composer::DiagnosticsSessionPort;
using dish::composer::HostSnapshotGateway;
using dish::composer::SnapshotFetchReply;
using dish::diagnostics::CapturedReport;
using dish::diagnostics::CaptureProgress;
using dish::diagnostics::PowerStatusBytes;
using dish::diagnostics::UsbHardwareFacts;
using dish::input::GamepadInputProcessor;
using dish::input::StickTestKind;
using dish::reducer::BenchTest;
using dish::test::FakeClock;
using dish::test::FakeTimerScheduler;

namespace {

class FakeSnapshotGateway final : public HostSnapshotGateway {
  public:
    struct Pending {
        std::string key;
        Reply reply;
    };
    std::vector<Pending> pending;

    void fetch(const std::string& connectionKey, Reply reply) override {
        pending.push_back(Pending{connectionKey, std::move(reply)});
    }

    void resolve(std::size_t idx, SnapshotFetchReply res) {
        auto cb = std::move(pending[idx].reply);
        if (cb) { cb(std::move(res)); }
    }
};

} // namespace

TEST_CASE("DiagnosticsSessionCoordinator drives input inspector, StickBench, 20-report capture, "
          "and generation-guarded support reports",
          "[composer][diagnostics]") {
    dish::test::ensureApp();
    FakeClock clock(50'000, 10'000'000ULL);
    FakeTimerScheduler scheduler(&clock);
    FakeSnapshotGateway gateway;

    bool inspectionActive = false;
    GamepadInputProcessor::Inspection nextInspection;
    nextInspection.raw = GamepadInputProcessor::DeviceState{};
    nextInspection.raw->lx = 1200;
    nextInspection.raw->ly = -800;

    std::vector<std::pair<QString, BenchTest>> startedBench;
    std::vector<std::pair<QString, BenchTest>> endedBench;
    std::vector<std::pair<QString, BenchTest>> cancelledBench;

    bool armResult = true;
    std::vector<CapturedReport> capturedReports;
    std::optional<UsbHardwareFacts> hwFacts = UsbHardwareFacts{};
    hwFacts->bcdDevice = 0x0107U;
    hwFacts->strings.product = "DualSense";

    DiagnosticsSessionPort port;
    port.setInputInspectionActive = [&](bool active) { inspectionActive = active; };
    port.inspectInput = [&](const std::string&) { return nextInspection; };
    port.startBench = [&](const QString& sid, BenchTest t) { startedBench.emplace_back(sid, t); };
    port.endBenchTest = [&](const QString& sid, BenchTest t) { endedBench.emplace_back(sid, t); };
    port.cancelBench = [&](const QString& sid, BenchTest t) {
        cancelledBench.emplace_back(sid, t);
    };
    port.armDirectCapture = [&](const QString&) { return armResult; };
    port.directCapturedReports = [&](const QString&) { return capturedReports; };
    port.directHardwareFacts = [&](const QString&) { return hwFacts; };
    port.askableLiveSatellites = [] { return std::vector<std::string>{"sat-1"}; };
    port.readPowerStatus = [] { return PowerStatusBytes{1U, 1U, 85U, 0U}; };
    port.countUsbHostControllers = [] { return 3; };

    DiagnosticsSessionCoordinator coord(std::move(port), &gateway, &clock, &scheduler);

    int sampleCount = 0;
    QObject::connect(&coord, &DiagnosticsSessionCoordinator::inputSampled, &coord,
                     [&](const GamepadInputProcessor::Inspection&) { ++sampleCount; });

    // 1. Input inspector + StickBench drift test.
    coord.startInputInspection(QStringLiteral("pad-1"));
    CHECK(coord.isInspecting());
    CHECK(inspectionActive);
    CHECK(sampleCount == 1);

    coord.startStickTest(StickTestKind::Drift);
    REQUIRE(startedBench.size() == 1U);
    CHECK(startedBench[0].second == BenchTest::StickDrift);

    // Advance well past the drift test window so StickBench finishes and calls endBenchTest.
    for (int i = 0; i < 120; ++i) {
        clock.advanceMs(DiagnosticsSessionCoordinator::kInspectionPollMs);
        scheduler.fireAllDue();
    }
    CHECK(endedBench.size() == 1U);
    CHECK(endedBench[0].second == BenchTest::StickDrift);

    // Starting a new test and stopping inspection cancels the running stick test.
    coord.startStickTest(StickTestKind::Range);
    coord.stopInputInspection();
    CHECK_FALSE(coord.isInspecting());
    CHECK_FALSE(inspectionActive);
    REQUIRE(cancelledBench.size() == 1U);
    CHECK(cancelledBench[0].second == BenchTest::StickRange);

    // 2. Direct 20-report capture success and matching reportSlotId gate.
    REQUIRE(coord.captureController(QStringLiteral("pad-1")));
    CHECK(coord.captureProgress() == CaptureProgress::Capturing);
    // Reject concurrent capture while running.
    CHECK_FALSE(coord.captureController(QStringLiteral("pad-1")));

    capturedReports.resize(20U);
    clock.advanceMs(DiagnosticsSessionCoordinator::kCapturePollMs);
    scheduler.fireAllDue();
    CHECK(coord.captureProgress() == CaptureProgress::Captured);
    CHECK(coord.captureJsonFor(QStringLiteral("pad-1"), QStringLiteral("pad-1")).has_value());
    CHECK_FALSE(coord.captureJsonFor(QStringLiteral("pad-1"), QStringLiteral("other")).has_value());

    // Unplug mid-capture marks capture Failed.
    capturedReports.clear();
    REQUIRE(coord.captureController(QStringLiteral("pad-1")));
    hwFacts.reset();
    clock.advanceMs(DiagnosticsSessionCoordinator::kCapturePollMs);
    scheduler.fireAllDue();
    CHECK(coord.captureProgress() == CaptureProgress::Failed);

    // 3. Support report preparation: stale generation reply is ignored; current generation wins.
    int readySignals = 0;
    QObject::connect(&coord, &DiagnosticsSessionCoordinator::reportReadyChanged, &coord,
                     [&] { ++readySignals; });
    coord.prepareReport();
    CHECK_FALSE(coord.reportReady());
    REQUIRE(coord.powerStatus().has_value());
    CHECK(coord.powerStatus()->batteryLifePercent == 85U);
    CHECK(coord.usbHostControllers() == 3);
    REQUIRE(gateway.pending.size() == 1U);

    // Second prepareReport supersedes the first.
    coord.prepareReport();
    REQUIRE(gateway.pending.size() == 2U);

    auto okSnap = dish::diagnostics::Json::object();
    okSnap.set("version", "2.9.0");

    // Resolving stale generation 0 must NOT flip reportReady.
    gateway.resolve(0U, SnapshotFetchReply{200, false, okSnap});
    CHECK_FALSE(coord.reportReady());

    // Resolving current generation 1 marks reportReady and stores snapshot.
    gateway.resolve(1U, SnapshotFetchReply{200, false, okSnap});
    CHECK(coord.reportReady());
    CHECK(coord.hostSnapshots().count("sat-1") == 1U);
    CHECK(readySignals == 1);
}
