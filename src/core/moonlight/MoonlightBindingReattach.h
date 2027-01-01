// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Which standing Moonlight bindings to put back when a pad appears, and under
// which slot. Pure C++20 (zero Qt), so it host-tests inside dish_pure_core.

#pragma once

#include <string>
#include <unordered_set>
#include <vector>

namespace dish::moonlight {

struct MoonlightBindingFact {
    std::string slotId;
    std::string hostId;
    int controllerType = 0xFF;
    std::string padIdentity;

    bool operator==(const MoonlightBindingFact&) const = default;
};

struct PresentPad {
    std::string slotId;
    std::string identity;
    // A slot that carries no binding (a receiver's card) is never a destination.
    bool bindable = true;
};

struct Reattach {
    MoonlightBindingFact binding;
    // Where the pad is now, and what it is: the record is rewritten with both when they differ.
    std::string slotId;
    std::string identity;
};

inline std::vector<Reattach>
bindingsToReattach(const std::vector<MoonlightBindingFact>& standing,
                   const std::vector<PresentPad>& present,
                   const std::unordered_set<std::string>& moonlightBoundSlotIds) {
    std::vector<Reattach> out;
    std::unordered_set<std::string> claimed;
    std::vector<bool> matched(standing.size(), false);

    auto claim = [&](std::size_t index, const PresentPad& pad) {
        matched[index] = true;
        claimed.insert(pad.slotId);
        if (moonlightBoundSlotIds.count(pad.slotId) == 0) {
            out.push_back({standing[index], pad.slotId, pad.identity});
        }
    };

    // Pads already met and bound in this run keep the record under their current slot id first,
    // so an unmatched record of the same identity cannot claim an already-bound pad.
    for (std::size_t i = 0; i < standing.size(); ++i) {
        const auto& binding = standing[i];
        for (const auto& candidate : present) {
            if (!candidate.bindable || claimed.count(candidate.slotId) > 0 ||
                moonlightBoundSlotIds.count(candidate.slotId) == 0) {
                continue;
            }
            if (candidate.slotId != binding.slotId) { continue; }
            if (!binding.padIdentity.empty() && candidate.identity != binding.padIdentity) {
                continue;
            }
            claim(i, candidate);
            break;
        }
    }

    // Records that name a pad take their pad before legacy slot-only records can.
    for (std::size_t i = 0; i < standing.size(); ++i) {
        if (matched[i] || standing[i].padIdentity.empty()) { continue; }
        const auto& binding = standing[i];
        for (const auto& candidate : present) {
            if (!candidate.bindable || claimed.count(candidate.slotId) > 0) { continue; }
            if (candidate.identity == binding.padIdentity) {
                claim(i, candidate);
                break;
            }
        }
    }

    // Legacy slot-only records take an unclaimed pad on their old slot id.
    for (std::size_t i = 0; i < standing.size(); ++i) {
        if (matched[i] || !standing[i].padIdentity.empty()) { continue; }
        const auto& binding = standing[i];
        for (const auto& candidate : present) {
            if (!candidate.bindable || claimed.count(candidate.slotId) > 0) { continue; }
            if (candidate.slotId == binding.slotId) {
                claim(i, candidate);
                break;
            }
        }
    }

    return out;
}

} // namespace dish::moonlight
