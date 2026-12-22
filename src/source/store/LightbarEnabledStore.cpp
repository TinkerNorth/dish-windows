// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/store/LightbarEnabledStore.h"

namespace dish::source {

namespace {

bool switchFor(const LightbarEnabledMap& switches, const QString& slotId) {
    const auto it = switches.find(slotId);
    if (it == switches.end()) { return LightbarEnabledStore::kDefaultEnabled; }
    return it->second;
}

} // namespace

LightbarEnabledMap LightbarEnabledStore::hydrate(repository::LightbarPreferenceRepository* repo) {
    LightbarEnabledMap out;
    for (const auto& pref : repo->all()) { out[pref.slotId] = pref.enabled; }
    return out;
}

LightbarEnabledStore::LightbarEnabledStore(repository::LightbarPreferenceRepository* repo)
    : arch::StateSource<LightbarEnabledMap>(hydrate(repo)), repo_(repo) {}

bool LightbarEnabledStore::isEnabled(const QString& slotId) const {
    return state().read(
        [&slotId](const LightbarEnabledMap& switches) { return switchFor(switches, slotId); });
}

void LightbarEnabledStore::setEnabled(const QString& slotId, bool enabled) {
    repo_->put(repository::LightbarPreference{slotId, enabled});
    setState([&](const LightbarEnabledMap& current) {
        LightbarEnabledMap next = current;
        next[slotId] = enabled;
        return next;
    });
}

void LightbarEnabledStore::forget(const QString& slotId) {
    repo_->remove(slotId);
    setState([&](const LightbarEnabledMap& current) {
        LightbarEnabledMap next = current;
        next.erase(slotId);
        return next;
    });
}

} // namespace dish::source
