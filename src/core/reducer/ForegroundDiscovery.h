// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Decision D-83 continuous foreground discovery policy and zero-churn host
// snapshot diffing, plus pure loader/CTA state helpers shared between views and
// unit tests.

#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace dish::reducer {

// Periodic foreground sweep cadence while the window is visible, awake, and
// eligible to probe the local network without touching active streaming paths.
inline constexpr int kForegroundDiscoveryIntervalMs = 12'000;

struct ForegroundDiscoveryInputs {
    bool started = false;
    bool windowVisible = false;
    bool sleeping = false;
    bool activeStreaming = false;
    bool onPrioritySurface = false;

    bool operator==(const ForegroundDiscoveryInputs&) const = default;
};

enum class ForegroundDiscoveryAction : std::uint8_t {
    None,
    StartOrResume,
    PauseAndCancel,
};

struct ForegroundDiscoveryTransition {
    bool nextActive = false;
    ForegroundDiscoveryAction action = ForegroundDiscoveryAction::None;

    bool operator==(const ForegroundDiscoveryTransition&) const = default;
};

// Continuous foreground LAN discovery is active iff the app has started, the
// window is visible in the foreground (not hidden to tray or minimized), the
// system is awake, and either no stream is running OR the user explicitly opened
// Connections / Setup Wizard Stage 2.
constexpr bool shouldDiscoverInForeground(const ForegroundDiscoveryInputs& in) noexcept {
    return in.started && in.windowVisible && !in.sleeping &&
           (!in.activeStreaming || in.onPrioritySurface);
}

constexpr ForegroundDiscoveryTransition
reduceForegroundDiscovery(bool wasActive, const ForegroundDiscoveryInputs& in) noexcept {
    const bool next = shouldDiscoverInForeground(in);
    if (!wasActive && next) { return {true, ForegroundDiscoveryAction::StartOrResume}; }
    if (wasActive && !next) { return {false, ForegroundDiscoveryAction::PauseAndCancel}; }
    return {next, ForegroundDiscoveryAction::None};
}

// Normalized host tuple compared across discovery sweeps so idle cycles with
// unchanged hosts emit zero UI churn or model resets (D-82 + D-83.1).
struct DiscoveredHostKey {
    std::string id;
    std::string name;
    std::string address;
    int port = 0;
    bool reachable = false;
    bool paired = false;
    int auxPort = 0;
    int sourceTag = 0;

    bool operator==(const DiscoveredHostKey&) const = default;
};

inline bool hostSnapshotsEqual(const std::vector<DiscoveredHostKey>& lhs,
                               const std::vector<DiscoveredHostKey>& rhs) noexcept {
    return lhs == rhs;
}

// D-83.3: Empty Home shows the calm indeterminate scanning loader ONLY when 0
// PCs exist AND foreground discovery is active; settled Home never jumps.
constexpr bool showHomeDiscoveryLoader(int totalPcCount, bool discoveryActive) noexcept {
    return totalPcCount <= 0 && discoveryActive;
}

// D-83.3: Connections shows the indeterminate loader whenever either 0 PCs or
// 1+ PCs exist while discovery/scanning is active.
constexpr bool showConnectionsDiscoveryLoader(bool discoveryActive, bool satelliteScanning,
                                              bool moonlightScanning) noexcept {
    return discoveryActive || satelliteScanning || moonlightScanning;
}

// Setup Wizard Stage 2 stays steadily active across 12 s foreground sweeps.
constexpr bool showSetupDestinationLoader(bool discoveryActive, bool satelliteScanning,
                                          bool moonlightScanning) noexcept {
    return discoveryActive || satelliteScanning || moonlightScanning;
}

// Tolerate 1 transient empty/missed sweep with zero UI churn and prune offline
// unpaired hosts once they miss `kDiscoveryMissGraceLimit` consecutive sweeps.
inline constexpr int kDiscoveryMissGraceLimit = 2;

inline std::vector<std::string>
retainedIdsAfterMissGrace(const std::vector<std::string>& previousIds,
                          const std::vector<std::string>& foundIds,
                          std::unordered_map<std::string, int>& missCounts) {
    std::unordered_set<std::string> foundSet;
    foundSet.reserve(foundIds.size());
    for (const auto& id : foundIds) {
        foundSet.insert(id);
        missCounts[id] = 0;
    }
    std::vector<std::string> retained;
    for (const auto& id : previousIds) {
        if (foundSet.contains(id)) { continue; }
        const int misses = ++missCounts[id];
        if (misses < kDiscoveryMissGraceLimit) {
            retained.push_back(id);
        } else {
            missCounts.erase(id);
        }
    }
    return retained;
}

} // namespace dish::reducer
