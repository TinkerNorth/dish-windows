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
    for (const auto& binding : standing) {
        const PresentPad* pad = nullptr;
        for (const auto& candidate : present) {
            if (!candidate.bindable || claimed.count(candidate.slotId) > 0) { continue; }
            const bool byIdentity =
                !binding.padIdentity.empty() && candidate.identity == binding.padIdentity;
            const bool bySlot = binding.padIdentity.empty() && candidate.slotId == binding.slotId;
            if (byIdentity || bySlot) {
                pad = &candidate;
                break;
            }
        }
        if (pad == nullptr) { continue; }
        claimed.insert(pad->slotId);
        if (moonlightBoundSlotIds.count(pad->slotId) == 0) {
            out.push_back({binding, pad->slotId, pad->identity});
        }
    }
    return out;
}

} // namespace dish::moonlight
