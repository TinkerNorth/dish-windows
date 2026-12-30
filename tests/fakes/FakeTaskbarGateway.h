// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// A taskbar that remembers what it was told and shows nothing.

#pragma once

#include "core/reducer/TaskbarPresentation.h"
#include "source/system/TaskbarGateway.h"

#include <vector>

namespace dish::test {

class FakeTaskbarGateway final : public source::TaskbarGateway {
  public:
    void attachWindow(void* nativeWindow) override {
        ++attachCalls;
        lastWindow = nativeWindow;
    }

    void setOverlay(const reducer::TaskbarOverlayState& overlay) override {
        ++overlayCalls;
        lastOverlay = overlay;
    }

    void setProgress(const reducer::TaskbarProgressState& progress) override {
        ++progressCalls;
        lastProgress = progress;
    }

    void setJumpList(const std::vector<reducer::JumpListPcEntry>& pairedPcs) override {
        ++jumpListCalls;
        lastJumpList = pairedPcs;
    }

    int attachCalls = 0;
    int overlayCalls = 0;
    int progressCalls = 0;
    int jumpListCalls = 0;
    void* lastWindow = nullptr;
    reducer::TaskbarOverlayState lastOverlay;
    reducer::TaskbarProgressState lastProgress;
    std::vector<reducer::JumpListPcEntry> lastJumpList;
};

} // namespace dish::test
