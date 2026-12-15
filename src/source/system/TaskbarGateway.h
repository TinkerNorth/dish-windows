// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Abstract seam for Windows 11 taskbar integration (ITaskbarList3 overlay icon,
// progress state/value, and ICustomDestinationList Jump Lists). Keeps
// TaskbarController free of Win32/COM headers so unit tests drive it cleanly.

#pragma once

#include "core/reducer/TaskbarPresentation.h"

#include <vector>

namespace dish::source {

class TaskbarGateway {
  public:
    virtual ~TaskbarGateway() = default;

    // Binds the top-level window handle (HWND cast to void*) once created.
    // Pass nullptr to detach on teardown.
    virtual void attachWindow(void* nativeWindow) = 0;

    virtual void setOverlay(const reducer::TaskbarOverlayState& overlay) = 0;
    virtual void setProgress(const reducer::TaskbarProgressState& progress) = 0;
    virtual void setJumpList(const std::vector<reducer::JumpListPcEntry>& pairedPcs) = 0;
};

} // namespace dish::source
