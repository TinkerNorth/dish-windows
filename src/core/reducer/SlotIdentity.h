// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Twin-identity preservation and unbound single-PC smart pre-selection (D-82).
// Pure C++20 logic in dish_core so Standard <-> Direct controller swaps and
// 1-click pre-selection unit-test exhaustively without constructing AppModel.

#pragma once

#include "core/reducer/DirectPadKey.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace dish::reducer {

struct SlotIdentityEntry {
    std::string id;
    int vendorId = 0;
    int productId = 0;
    bool usbDirect = false;
    bool bluetooth = false;
    bool bindable = true;
    int unitKey = 0;
    std::string boundConnectionId;
    bool existedPriorTick = false;
};

// Resolves a requested slot id to its currently live slot id across
// Standard <-> Direct twin transitions (D-82 Twin-Identity Preservation Law).
//
// Guarantees:
// 1. Live non-twin slots (Bluetooth pads, receiver child slots, identity-less
//    slots, or unbindable slots when !requireBindable) stay pinned to themselves.
// 2. Receiver slots ("vidpid#u.s") never migrate across sibling receiver slots.
// 3. Bluetooth slots never match wired Direct twins (and vice versa).
// 4. Multi-unit identical pads prefer same binding, then exact unitKey, and
//    never steal a twin already bound to another destination.
inline std::string resolveLiveSlotId(const std::string& requestedId,
                                     const std::vector<SlotIdentityEntry>& liveSlots,
                                     const std::optional<SlotIdentityEntry>& knownTarget =
                                         std::nullopt,
                                     bool requireBindable = false,
                                     bool preferDirectTwin = false) {
    if (requestedId.empty()) { return {}; }

    const SlotIdentityEntry* exact = nullptr;
    for (const auto& s : liveSlots) {
        if (s.id == requestedId) {
            exact = &s;
            break;
        }
    }

    if (exact != nullptr) {
        if (requireBindable && !exact->bindable) { return {}; }
        if (!preferDirectTwin || exact->bluetooth || exact->usbDirect ||
            isReceiverSlotId(exact->id) || (exact->vendorId == 0 && exact->productId == 0)) {
            return exact->id;
        }
        // Wired framework twin still visible while its claimed synthetic twin
        // already joined the snapshot: prefer the unclaimed/same-bound Direct twin.
        for (const auto& s : liveSlots) {
            if (!s.usbDirect || s.bluetooth || isReceiverSlotId(s.id)) { continue; }
            if (requireBindable && !s.bindable) { continue; }
            if (s.vendorId != exact->vendorId || s.productId != exact->productId) { continue; }
            if (!s.boundConnectionId.empty() && s.boundConnectionId != exact->boundConnectionId) {
                continue;
            }
            if (s.unitKey == exact->unitKey) { return s.id; }
        }
        return exact->id;
    }

    // A receiver slot stands strictly for one physical controller under the dongle.
    if (isReceiverSlotId(requestedId)) { return {}; }

    std::optional<SlotIdentityEntry> target = knownTarget;
    bool bindingKnown = knownTarget.has_value();
    if (const auto parsed = parseDirectSlotId(requestedId)) {
        SlotIdentityEntry parsedEntry;
        parsedEntry.id = requestedId;
        parsedEntry.vendorId = parsed->vendorId;
        parsedEntry.productId = parsed->productId;
        parsedEntry.usbDirect = true;
        parsedEntry.bluetooth = false;
        parsedEntry.unitKey = parsed->unit;
        if (target.has_value()) {
            if (parsedEntry.vendorId == 0) { parsedEntry.vendorId = target->vendorId; }
            if (parsedEntry.productId == 0) { parsedEntry.productId = target->productId; }
            parsedEntry.boundConnectionId = target->boundConnectionId;
            if (!target->bindable) { parsedEntry.bindable = false; }
        }
        target = std::move(parsedEntry);
    }

    if (!target.has_value() || (target->vendorId == 0 && target->productId == 0) ||
        target->bluetooth) {
        return {};
    }

    const SlotIdentityEntry* best = nullptr;
    int bestRank = -1;
    for (const auto& candidate : liveSlots) {
        if (candidate.bluetooth || isReceiverSlotId(candidate.id)) { continue; }
        if (requireBindable && !candidate.bindable) { continue; }
        if (candidate.vendorId != target->vendorId || candidate.productId != target->productId) {
            continue;
        }
        // Only migrate across a genuine Standard <-> Direct transition and never
        // hijack a slot that already existed prior to departure.
        if (candidate.usbDirect == target->usbDirect || candidate.existedPriorTick) { continue; }
        if (bindingKnown) {
            // Known identity: never hijack a slot bound to a different host.
            if (!candidate.boundConnectionId.empty() &&
                candidate.boundConnectionId != target->boundConnectionId) {
                continue;
            }
        } else {
            // Unknown binding status (raw Direct id): never cross-match a bound slot of a different unit.
            if (!candidate.boundConnectionId.empty() && candidate.unitKey != target->unitKey) {
                continue;
            }
        }

        int rank = 0;
        if (!target->boundConnectionId.empty() &&
            candidate.boundConnectionId == target->boundConnectionId) {
            rank = 300;
        } else if (candidate.unitKey == target->unitKey &&
                   (candidate.boundConnectionId.empty() || !bindingKnown)) {
            rank = 200;
        } else {
            // Different unitKey (and no matching binding): never cross-hijack another pad.
            continue;
        }
        if (candidate.unitKey == target->unitKey) { rank += 20; }
        if (rank > bestRank) {
            bestRank = rank;
            best = &candidate;
        }
    }

    return best != nullptr ? best->id : std::string{};
}

enum class DestinationKind : std::uint8_t { Satellite, Moonlight };

struct DestinationCandidate {
    std::string id;
    DestinationKind kind = DestinationKind::Satellite;
    bool paired = false;
    bool ready = false;
};

struct PreselectionResult {
    bool autoSelected = false;
    std::string hostId;
    DestinationKind hostKind = DestinationKind::Satellite;
};

// D-82 smart pre-selection: when a controller is unbound and exactly ONE
// paired and ready PC exists across Satellite and Moonlight hosts, pre-select it
// so binding completes in 1-2 clicks.
inline PreselectionResult
preselectUnboundDestination(bool currentlyBound,
                            const std::vector<DestinationCandidate>& candidates) {
    if (currentlyBound) { return {}; }
    const DestinationCandidate* soleReady = nullptr;
    for (const auto& candidate : candidates) {
        if (!candidate.paired || !candidate.ready) { continue; }
        if (soleReady != nullptr) { return {}; }
        soleReady = &candidate;
    }
    if (soleReady == nullptr) { return {}; }
    return PreselectionResult{true, soleReady->id, soleReady->kind};
}

} // namespace dish::reducer
