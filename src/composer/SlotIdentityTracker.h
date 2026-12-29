// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Tracks stable controller slot identity across Standard (SDL) <-> USB Direct
// twin transitions, maintaining redirect chains and reporting migrations so
// persisted per-slot switches and emulate overrides follow the physical pad.

#pragma once

#include "core/reducer/SlotIdentity.h"

#include <QString>

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace dish::composer {

struct SlotTwinMigration {
    std::string fromId;
    std::string toId;
    bool wasUnbound = false;
};

class SlotIdentityTracker {
  public:
    std::vector<SlotTwinMigration> sync(const std::vector<reducer::SlotIdentityEntry>& live);

    std::optional<reducer::SlotIdentityEntry> findKnown(const std::string& slotId) const;

    QString resolveLiveSlotId(const QString& slotId,
                              const std::vector<reducer::SlotIdentityEntry>& live,
                              const std::optional<reducer::SlotIdentityEntry>& fallbackKnown,
                              bool requireBindable, bool preferDirectTwin) const;

  private:
    std::map<std::string, reducer::SlotIdentityEntry> lastKnown_;
    std::vector<std::string> prevLiveIds_;
    std::map<std::string, std::string> retiredTwinRedirect_;
};

} // namespace dish::composer
