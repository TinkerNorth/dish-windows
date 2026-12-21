// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// LightbarEnabledStore: a StateSource over the per-slot light bar switch,
// slotId -> bool, hydrated from LightbarPreferenceRepository and written
// through on every change. Mirrors RumbleEnabledStore: SlotRouter snapshots
// effective = globalLightbarFollowGame && slotLightbarEnabled into each
// FeedbackRoute so hot receive threads gate MSG_LIGHTBAR / Moonlight RGB LED
// lock-free without allocating or re-registering the controller descriptor.

#pragma once

#include "architecture/StateSource.h"
#include "repository/LightbarPreferenceRepository.h"

#include <QString>

#include <map>

namespace dish::source {

using LightbarEnabledMap = std::map<QString, bool>;

class LightbarEnabledStore final : public arch::StateSource<LightbarEnabledMap> {
  public:
    // A slot the user has never switched follows the game (subject to the global setting).
    static constexpr bool kDefaultEnabled = true;

    explicit LightbarEnabledStore(repository::LightbarPreferenceRepository* repo);

    bool isEnabled(const QString& slotId) const;
    void setEnabled(const QString& slotId, bool enabled);
    void forget(const QString& slotId);

  private:
    static LightbarEnabledMap hydrate(repository::LightbarPreferenceRepository* repo);

    repository::LightbarPreferenceRepository* repo_;
};

} // namespace dish::source
