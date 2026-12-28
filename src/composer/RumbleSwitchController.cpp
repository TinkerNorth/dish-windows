// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/RumbleSwitchController.h"

namespace dish::composer {

RumbleSwitchController::RumbleSwitchController(
    const arch::Observable<source::RumbleEnabledMap>& switches, StopMotors stopMotors)
    : arch::Controller<source::RumbleEnabledMap>(switches), stopMotors_(std::move(stopMotors)),
      seen_(switches.value()) {}

void RumbleSwitchController::apply(const source::RumbleEnabledMap& switches) {
    for (const auto& [slotId, on] : switches) {
        const auto it = seen_.find(slotId);
        const bool prevOn =
            it == seen_.end() ? source::RumbleEnabledStore::kDefaultEnabled : it->second;
        if (!on && prevOn) { stopMotors_(slotId); }
    }
    seen_ = switches;
}

} // namespace dish::composer
