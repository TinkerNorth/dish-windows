// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Windows 11 taskbar state derivation (ITaskbarList3 overlay badge,
// progress state/value, and Jump List paired-PC ordering). Zero Qt and zero
// Win32 so the reducer and its distinct-until-changed equality are unit-tested
// without COM or Explorer.

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

namespace dish::reducer {

inline constexpr std::size_t kMaxJumpListPcs = 5;

enum class TaskbarProgressMode : std::uint8_t {
    None,
    Indeterminate,
    Normal,
    Error,
};

struct TaskbarOverlayState {
    bool active = false;
    int streamingSlots = 0;

    bool operator==(const TaskbarOverlayState&) const = default;
};

struct TaskbarProgressState {
    TaskbarProgressMode mode = TaskbarProgressMode::None;
    std::uint64_t completed = 0;
    std::uint64_t total = 0;

    bool operator==(const TaskbarProgressState&) const = default;
};

struct JumpListPcEntry {
    std::string id;
    std::string label;
    bool live = false;

    bool operator==(const JumpListPcEntry&) const = default;
};

struct TaskbarPresentation {
    TaskbarOverlayState overlay;
    TaskbarProgressState progress;
    std::vector<JumpListPcEntry> pairedPcs;

    bool operator==(const TaskbarPresentation&) const = default;
};

struct TaskbarInputs {
    int streamingSlots = 0;
    bool applyInFlight = false;
    bool updateDownloading = false;
    bool updateVerifying = false;
    bool progressError = false;
    std::uint64_t updateReceivedBytes = 0;
    std::uint64_t updateTotalBytes = 0;
    std::vector<JumpListPcEntry> pairedPcs;
};

inline TaskbarPresentation deriveTaskbarPresentation(const TaskbarInputs& in) {
    TaskbarPresentation out;

    const int activeSlots = in.streamingSlots > 0 ? in.streamingSlots : 0;
    out.overlay.active = activeSlots > 0;
    out.overlay.streamingSlots = activeSlots;

    if (in.applyInFlight) {
        out.progress.mode = TaskbarProgressMode::Indeterminate;
    } else if (in.updateDownloading) {
        if (in.updateTotalBytes > 0U) {
            out.progress.mode = TaskbarProgressMode::Normal;
            out.progress.completed = std::min(in.updateReceivedBytes, in.updateTotalBytes);
            out.progress.total = in.updateTotalBytes;
        } else {
            out.progress.mode = TaskbarProgressMode::Indeterminate;
        }
    } else if (in.updateVerifying) {
        out.progress.mode = TaskbarProgressMode::Indeterminate;
    } else if (in.progressError) {
        out.progress.mode = TaskbarProgressMode::Error;
        out.progress.completed = 1U;
        out.progress.total = 1U;
    }

    std::unordered_set<std::string> seenIds;
    std::vector<JumpListPcEntry> filtered;
    filtered.reserve(in.pairedPcs.size());
    for (const auto& pc : in.pairedPcs) {
        if (pc.id.empty() || pc.label.empty()) { continue; }
        if (!seenIds.insert(pc.id).second) { continue; }
        filtered.push_back(pc);
    }

    std::stable_sort(filtered.begin(), filtered.end(),
                     [](const JumpListPcEntry& a, const JumpListPcEntry& b) {
                         return a.live && !b.live;
                     });
    if (filtered.size() > kMaxJumpListPcs) { filtered.resize(kMaxJumpListPcs); }
    out.pairedPcs = std::move(filtered);
    return out;
}

} // namespace dish::reducer
