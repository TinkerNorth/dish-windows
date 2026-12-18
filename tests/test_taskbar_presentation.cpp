// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure taskbar presentation reducer and TaskbarController tests over a fake
// TaskbarGateway (zero COM / Explorer side effects).

#include "InstalledCatalog.h"
#include "composer/TaskbarController.h"
#include "core/reducer/TaskbarPresentation.h"
#include "source/system/TaskbarGateway.h"

#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>

#include <vector>

using dish::composer::TaskbarController;
using dish::reducer::deriveTaskbarPresentation;
using dish::reducer::JumpListPcEntry;
using dish::reducer::kMaxJumpListPcs;
using dish::reducer::TaskbarInputs;
using dish::reducer::TaskbarOverlayState;
using dish::reducer::TaskbarPresentation;
using dish::reducer::TaskbarProgressMode;
using dish::reducer::TaskbarProgressState;

namespace {

class FakeTaskbarGateway final : public dish::source::TaskbarGateway {
  public:
    void attachWindow(void* nativeWindow) override {
        ++attachCalls;
        lastWindow = nativeWindow;
    }

    void setOverlay(const TaskbarOverlayState& overlay) override {
        ++overlayCalls;
        lastOverlay = overlay;
    }

    void setProgress(const TaskbarProgressState& progress) override {
        ++progressCalls;
        lastProgress = progress;
    }

    void setJumpList(const std::vector<JumpListPcEntry>& pairedPcs) override {
        ++jumpListCalls;
        lastJumpList = pairedPcs;
    }

    int attachCalls = 0;
    int overlayCalls = 0;
    int progressCalls = 0;
    int jumpListCalls = 0;
    void* lastWindow = nullptr;
    TaskbarOverlayState lastOverlay;
    TaskbarProgressState lastProgress;
    std::vector<JumpListPcEntry> lastJumpList;
};

} // namespace

TEST_CASE("deriveTaskbarPresentation: idle state clears overlay and progress", "[taskbar]") {
    const TaskbarPresentation p = deriveTaskbarPresentation(TaskbarInputs{});
    CHECK_FALSE(p.overlay.active);
    CHECK(p.overlay.streamingSlots == 0);
    CHECK(p.progress.mode == TaskbarProgressMode::None);
    CHECK(p.pairedPcs.empty());
}

TEST_CASE("deriveTaskbarPresentation: overlay clamps negative slots and activates on positive",
          "[taskbar]") {
    TaskbarInputs neg;
    neg.streamingSlots = -3;
    const auto pNeg = deriveTaskbarPresentation(neg);
    CHECK_FALSE(pNeg.overlay.active);
    CHECK(pNeg.overlay.streamingSlots == 0);

    TaskbarInputs live;
    live.streamingSlots = 2;
    const auto pLive = deriveTaskbarPresentation(live);
    CHECK(pLive.overlay.active);
    CHECK(pLive.overlay.streamingSlots == 2);
}

TEST_CASE("deriveTaskbarPresentation: progress prioritizes apply > download > verify > error",
          "[taskbar]") {
    TaskbarInputs dl;
    dl.updateDownloading = true;
    dl.updateReceivedBytes = 40;
    dl.updateTotalBytes = 100;
    const auto pDl = deriveTaskbarPresentation(dl);
    CHECK(pDl.progress.mode == TaskbarProgressMode::Normal);
    CHECK(pDl.progress.completed == 40U);
    CHECK(pDl.progress.total == 100U);

    // Received clamped to total.
    dl.updateReceivedBytes = 150;
    CHECK(deriveTaskbarPresentation(dl).progress.completed == 100U);

    // Unknown total falls back to indeterminate.
    dl.updateTotalBytes = 0;
    CHECK(deriveTaskbarPresentation(dl).progress.mode == TaskbarProgressMode::Indeterminate);

    // Apply in flight takes precedence over normal download progress.
    dl.updateTotalBytes = 100;
    dl.updateReceivedBytes = 50;
    dl.applyInFlight = true;
    CHECK(deriveTaskbarPresentation(dl).progress.mode == TaskbarProgressMode::Indeterminate);

    TaskbarInputs verify;
    verify.updateVerifying = true;
    CHECK(deriveTaskbarPresentation(verify).progress.mode == TaskbarProgressMode::Indeterminate);

    TaskbarInputs err;
    err.progressError = true;
    const auto pErr = deriveTaskbarPresentation(err);
    CHECK(pErr.progress.mode == TaskbarProgressMode::Error);
    CHECK(pErr.progress.completed == 1U);
    CHECK(pErr.progress.total == 1U);
}

TEST_CASE("deriveTaskbarPresentation: Jump List puts live PCs first, deduplicates, and caps at 5",
          "[taskbar]") {
    TaskbarInputs in;
    in.pairedPcs = {
        JumpListPcEntry{"", "Empty ID", true},
        JumpListPcEntry{"off1", "Offline 1", false},
        JumpListPcEntry{"live1", "Live 1", true},
        JumpListPcEntry{"off2", "Offline 2", false},
        JumpListPcEntry{"live1", "Duplicate Live", true},
        JumpListPcEntry{"live2", "Live 2", true},
        JumpListPcEntry{"off3", "Offline 3", false},
        JumpListPcEntry{"off4", "Offline 4", false},
        JumpListPcEntry{"off5", "Offline 5", false},
    };

    const auto p = deriveTaskbarPresentation(in);
    REQUIRE(p.pairedPcs.size() == kMaxJumpListPcs);
    CHECK(p.pairedPcs[0].id == "live1");
    CHECK(p.pairedPcs[1].id == "live2");
    CHECK(p.pairedPcs[2].id == "off1");
    CHECK(p.pairedPcs[3].id == "off2");
    CHECK(p.pairedPcs[4].id == "off3");
}

TEST_CASE("TaskbarController: distinct-until-changed and debounced Jump List commits",
          "[taskbar]") {
    dish::test::ensureApp();
    FakeTaskbarGateway gateway;
    TaskbarController controller(&gateway, /*jumpListDebounceMs=*/500);

    // Updates before start() are cached, not sent.
    TaskbarInputs in;
    in.streamingSlots = 1;
    in.pairedPcs = {JumpListPcEntry{"pc1", "Living Room", true}};
    controller.update(deriveTaskbarPresentation(in));
    CHECK(gateway.overlayCalls == 0);
    CHECK(gateway.progressCalls == 0);
    CHECK(gateway.jumpListCalls == 0);

    controller.start();
    CHECK(gateway.overlayCalls == 1);
    CHECK(gateway.lastOverlay.active);
    CHECK(gateway.progressCalls == 1);
    // Debounced Jump List has not fired synchronously yet.
    CHECK(gateway.jumpListCalls == 0);

    // Repeating identical presentation does not push duplicate overlay/progress calls.
    controller.update(deriveTaskbarPresentation(in));
    CHECK(gateway.overlayCalls == 1);
    CHECK(gateway.progressCalls == 1);

    controller.flushJumpList();
    CHECK(gateway.jumpListCalls == 1);
    REQUIRE(gateway.lastJumpList.size() == 1U);
    CHECK(gateway.lastJumpList[0].id == "pc1");

    // Re-flushing with unchanged PCs is a no-op.
    controller.update(deriveTaskbarPresentation(in));
    controller.flushJumpList();
    CHECK(gateway.jumpListCalls == 1);

    // Stopping clears overlay, progress, and detaches window.
    controller.stop();
    CHECK_FALSE(gateway.lastOverlay.active);
    CHECK(gateway.lastProgress.mode == TaskbarProgressMode::None);
    CHECK(gateway.lastWindow == nullptr);
}

TEST_CASE("TaskbarController: repeated identical updates before first commit do not starve timer",
          "[taskbar]") {
    dish::test::ensureApp();
    FakeTaskbarGateway gateway;
    TaskbarController controller(&gateway, /*jumpListDebounceMs=*/50);

    TaskbarInputs in;
    in.pairedPcs = {JumpListPcEntry{"pc1", "Living Room", true}};
    controller.update(deriveTaskbarPresentation(in));
    controller.start();
    CHECK(gateway.jumpListCalls == 0);

    // Hammer with identical updates faster than the 50 ms debounce window.
    // The pending initial commit must still fire instead of resetting forever.
    QElapsedTimer timer;
    timer.start();
    while (gateway.jumpListCalls == 0 && timer.elapsed() < 500) {
        controller.update(deriveTaskbarPresentation(in));
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }

    CHECK(gateway.jumpListCalls == 1);
    REQUIRE(gateway.lastJumpList.size() == 1U);
    CHECK(gateway.lastJumpList[0].id == "pc1");
}

TEST_CASE("TaskbarController: tolerates a null gateway", "[taskbar]") {
    dish::test::ensureApp();
    TaskbarController controller(nullptr, /*jumpListDebounceMs=*/0);
    controller.start();
    controller.attachWindow(nullptr);
    controller.update(deriveTaskbarPresentation(TaskbarInputs{}));
    controller.flushJumpList();
    controller.stop();
}
