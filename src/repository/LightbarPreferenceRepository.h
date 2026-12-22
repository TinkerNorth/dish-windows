// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// LightbarPreferenceRepository: durable per-slot light bar switches, stored as
// ONE JSON array under the "lightbar_preferences" key in the row shape
// RumblePreferenceRepository writes. Wrap in LightbarEnabledStore for reactive
// reads.
//
// Two invariants:
//   * get() on a slot NEVER written returns std::nullopt, not a default
//     boolean. The store layer above turns absence into the default, so the
//     repo has to stay honest about "never switched" vs "explicitly on".
//   * A garbled blob reads as an EMPTY list: losing the switches beats
//     bricking startup.

#pragma once

#include "architecture/Repository.h"

#include <QSettings>
#include <QString>

#include <memory>
#include <mutex>
#include <optional>
#include <vector>

namespace dish::repository {

struct LightbarPreference {
    QString slotId;
    bool enabled = true;

    bool operator==(const LightbarPreference&) const = default;
};

class LightbarPreferenceRepository : public arch::KeyedRepository<QString, LightbarPreference> {
  public:
    // The app's own HKCU store.
    LightbarPreferenceRepository();
    // Tests hand in a throwaway store.
    explicit LightbarPreferenceRepository(std::shared_ptr<QSettings> settings);

    QString keyOf(const LightbarPreference& value) const override { return value.slotId; }

    std::optional<LightbarPreference> get(const QString& slotId) const override;
    std::vector<LightbarPreference> all() const override;
    void put(const QString& slotId, const LightbarPreference& value) override;
    void remove(const QString& slotId) override;
    void clear() override;

    // Un-hide the KeyedRepository value overload the declaration above shadows.
    using arch::KeyedRepository<QString, LightbarPreference>::put;

  private:
    std::shared_ptr<QSettings> settings_;
    mutable std::mutex mutex_;
};

} // namespace dish::repository
