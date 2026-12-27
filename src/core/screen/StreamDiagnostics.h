// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Actionable single-fix stream diagnostic classifier (D-101). Turns raw
// network, pairing, capture, and power failure states into one clear cause
// and one primary recovery action with zero jargon and zero em-dashes.

#pragma once

#include <cstdint>
#include <string_view>

namespace dish::screen {

enum class StreamDiagnosticKind : std::uint8_t {
    None = 0U,
    NeedsPairing = 1U,
    PcOfflineOrSleeping = 2U,
    CaptureBlocked = 3U,
    NetworkStalled = 4U,
};

enum class StreamFixAction : std::uint8_t {
    None = 0U,
    PairAgain = 1U,
    WakePc = 2U,
    Reconnect = 3U,
    OpenQuickSettings = 4U,
};

struct StreamDiagnosticInput {
    bool paired = true;
    bool certMismatch = false;
    bool reachable = true;
    bool hasWolMac = false;
    bool cannotCapture = false;
    bool viewerStalled = false;
    bool pathLate = false;
    bool softwareEncoder = false;
    double lossPercent = 0.0;
};

struct StreamDiagnostic {
    StreamDiagnosticKind kind = StreamDiagnosticKind::None;
    StreamFixAction primaryAction = StreamFixAction::None;
    std::string_view code;
};

inline constexpr StreamDiagnostic
classifyStreamDiagnostic(const StreamDiagnosticInput& in) noexcept {
    if (!in.paired || in.certMismatch) {
        return {StreamDiagnosticKind::NeedsPairing, StreamFixAction::PairAgain, "needs_pairing"};
    }
    if (!in.reachable) {
        return {StreamDiagnosticKind::PcOfflineOrSleeping,
                in.hasWolMac ? StreamFixAction::WakePc : StreamFixAction::Reconnect,
                in.hasWolMac ? "pc_sleeping" : "pc_offline"};
    }
    if (in.cannotCapture) {
        return {StreamDiagnosticKind::CaptureBlocked, StreamFixAction::Reconnect,
                "capture_blocked"};
    }
    if (in.viewerStalled || in.lossPercent >= 5.0 || in.pathLate) {
        return {StreamDiagnosticKind::NetworkStalled, StreamFixAction::OpenQuickSettings,
                "network_stalled"};
    }
    return {};
}

} // namespace dish::screen
