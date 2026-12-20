// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Coordinates Windows 11 taskbar state (overlay badge, progress bar, and
// debounced Jump Lists) over a TaskbarGateway. Distinct-until-changed on each
// channel so steady-state polling never touches COM or rewrites the Jump List.

#pragma once

#include "core/reducer/TaskbarPresentation.h"

#include <QObject>

#include <vector>

class QTimer;

namespace dish::source {
class TaskbarGateway;
}

namespace dish::composer {

class TaskbarController final : public QObject {
    Q_OBJECT
  public:
    static constexpr int kDefaultJumpListDebounceMs = 1500;

    explicit TaskbarController(source::TaskbarGateway* gateway,
                               int jumpListDebounceMs = kDefaultJumpListDebounceMs,
                               QObject* parent = nullptr);
    ~TaskbarController() override;

    void start();
    void stop();
    void attachWindow(void* nativeWindow);
    void update(const reducer::TaskbarPresentation& presentation);
    void flushJumpList();

  private:
    void commitJumpListNow();

    source::TaskbarGateway* gateway_ = nullptr;
    QTimer* jumpListTimer_ = nullptr;
    int jumpListDebounceMs_ = kDefaultJumpListDebounceMs;
    bool started_ = false;
    bool overlayApplied_ = false;
    bool progressApplied_ = false;
    bool jumpListPublished_ = false;
    bool jumpListDirty_ = false;
    reducer::TaskbarOverlayState lastOverlay_;
    reducer::TaskbarProgressState lastProgress_;
    std::vector<reducer::JumpListPcEntry> lastJumpListPcs_;
    std::vector<reducer::JumpListPcEntry> pendingJumpListPcs_;
};

} // namespace dish::composer
