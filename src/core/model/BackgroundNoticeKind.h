// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Typed background notification kinds emitted by composer/BackgroundCoordinator
// and localized strictly at the UI edge (UI/DesktopShellCopy).

#pragma once

#include <cstdint>

namespace dish::composer {

enum class BackgroundNoticeKind : std::uint8_t {
    StillRunning,
};

} // namespace dish::composer
