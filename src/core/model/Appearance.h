// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Resolved appearance enum shared between pure composer/ThemeController and
// UI/Theme without pulling QtGui/QColor into dish_composer.

#pragma once

#include <cstdint>

namespace dish::ui {

// The resolved half of ThemeMode: System is resolved to one of these before a
// palette is selected (unless a Windows Contrast Theme owns the colours).
enum class Appearance : std::uint8_t { Dark, Light };

} // namespace dish::ui
