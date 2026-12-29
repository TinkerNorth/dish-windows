// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Resolves the stored theme mode (System included) to a concrete Appearance and
// applies the palette via injected hooks so dish_composer never touches QtGui
// or UI/Theme.

#pragma once

#include "architecture/Controller.h"
#include "core/model/Appearance.h"
#include "source/store/ThemePreferenceStore.h"

#include <functional>

namespace dish::composer {

class ThemeController : public arch::Controller<source::ThemeMode> {
  public:
    // Resolves ThemeMode::System to a concrete Appearance (Dark/Light).
    using SystemReader = std::function<ui::Appearance()>;
    // Applies a resolved Appearance (set the active palette + re-theme).
    using ApplySink = std::function<void(ui::Appearance)>;

    // Default headless ctor: resolves System to Dark and applies nothing until
    // UI/main installs production hooks via setHooks().
    explicit ThemeController(const arch::Observable<source::ThemeMode>& mode);

    // Injected ctor: supply both OS reader and palette sink (used by UI and tests).
    ThemeController(const arch::Observable<source::ThemeMode>& mode, SystemReader systemReader,
                    ApplySink applySink);

    void setHooks(SystemReader systemReader, ApplySink applySink);

    ui::Appearance resolve(source::ThemeMode mode) const;

  protected:
    void apply(const source::ThemeMode& mode) override;

  private:
    SystemReader systemReader_;
    ApplySink applySink_;
};

} // namespace dish::composer
