// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/SlotIdentityTracker.h"

#include <set>

namespace dish::composer {

std::optional<reducer::SlotIdentityEntry>
SlotIdentityTracker::findKnown(const std::string& slotId) const {
    const auto it = lastKnown_.find(slotId);
    if (it == lastKnown_.end()) { return std::nullopt; }
    return it->second;
}

QString SlotIdentityTracker::resolveLiveSlotId(
    const QString& slotId, const std::vector<reducer::SlotIdentityEntry>& live,
    const std::optional<reducer::SlotIdentityEntry>& fallbackKnown, bool requireBindable,
    bool preferDirectTwin) const {
    if (slotId.isEmpty()) { return {}; }
    const std::string requested = slotId.toStdString();
    if (const auto rIt = retiredTwinRedirect_.find(requested); rIt != retiredTwinRedirect_.end()) {
        for (const auto& s : live) {
            if (s.id == rIt->second) {
                if (requireBindable && !s.bindable) { return {}; }
                return QString::fromStdString(s.id);
            }
        }
    }
    const auto known = findKnown(requested);
    const auto& effectiveKnown = known.has_value() ? known : fallbackKnown;
    const std::string resolved = reducer::resolveLiveSlotId(requested, live, effectiveKnown,
                                                            requireBindable, preferDirectTwin);
    return QString::fromStdString(resolved);
}

std::vector<SlotTwinMigration>
SlotIdentityTracker::sync(const std::vector<reducer::SlotIdentityEntry>& live) {
    std::vector<SlotTwinMigration> migrations;
    std::set<std::string> liveIds;
    for (const auto& e : live) { liveIds.insert(e.id); }

    const std::set<std::string> prevSet(prevLiveIds_.begin(), prevLiveIds_.end());
    std::vector<reducer::SlotIdentityEntry> liveWithPrior = live;
    for (auto& e : liveWithPrior) { e.existedPriorTick = (prevSet.count(e.id) != 0U); }

    for (const auto& prevId : prevLiveIds_) {
        if (liveIds.count(prevId) != 0U) { continue; }
        const auto it = lastKnown_.find(prevId);
        if (it == lastKnown_.end()) { continue; }
        const std::string nextId = reducer::resolveLiveSlotId(prevId, liveWithPrior, it->second);
        if (nextId.empty()) {
            lastKnown_.erase(it);
            for (auto rIt = retiredTwinRedirect_.begin(); rIt != retiredTwinRedirect_.end();) {
                if (rIt->first == prevId || rIt->second == prevId) {
                    rIt = retiredTwinRedirect_.erase(rIt);
                } else {
                    ++rIt;
                }
            }
            continue;
        }
        retiredTwinRedirect_[prevId] = nextId;
        for (auto& kv : retiredTwinRedirect_) {
            if (kv.second == prevId) { kv.second = nextId; }
        }
        if (nextId != prevId) {
            migrations.push_back(
                SlotTwinMigration{prevId, nextId, it->second.boundConnectionId.empty()});
        }
    }

    prevLiveIds_.clear();
    prevLiveIds_.reserve(live.size());
    for (const auto& e : live) {
        prevLiveIds_.push_back(e.id);
        lastKnown_[e.id] = e;
        retiredTwinRedirect_.erase(e.id);
    }
    return migrations;
}

} // namespace dish::composer
