// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Progressive-disclosure 6-control per-PC Stream Quick Settings and 3-mode
// Telemetry HUD selector (D-101). Every control defaults to Auto so first-time
// users never configure a single knob to get the fastest optimal stream.

#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace dish::screen {

enum class TelemetryHudMode : std::uint8_t {
    Off = 0U,
    Compact = 1U,
    Full = 2U,
};

inline constexpr std::string_view telemetryHudModeName(TelemetryHudMode mode) noexcept {
    switch (mode) {
    case TelemetryHudMode::Compact:
        return "compact";
    case TelemetryHudMode::Full:
        return "full";
    case TelemetryHudMode::Off:
        break;
    }
    return "off";
}

inline constexpr TelemetryHudMode parseTelemetryHudMode(std::string_view wire) noexcept {
    if (wire == "compact") { return TelemetryHudMode::Compact; }
    if (wire == "full") { return TelemetryHudMode::Full; }
    return TelemetryHudMode::Off;
}

// Canonical 6 per-PC Quick Settings controls (D-101):
//   1. Resolution / FPS  (maxWidth = 0, maxHeight = 0, maxFps = 0 -> Auto)
//   2. Bitrate           (maxBitrateKbps = 0 -> Auto; else 5000..250000 kbps)
//   3. HDR               ("auto" | "on" | "off")
//   4. Frame pacing      ("auto" | "lowest_latency" | "balanced" | "smooth")
//   5. Codec             ("auto" | "av1" | "hevc" | "h264")
//   6. Sound format      (audioChannels = 0 -> Auto; else 2, 6, or 8)
struct StreamQuickSettings {
    int maxWidth = 0;       // 0 = Auto (client native)
    int maxHeight = 0;      // 0 = Auto
    int maxFps = 0;         // 0 = Auto (client refresh)
    int maxBitrateKbps = 0; // 0 = Auto (ABR)
    std::string hdr = "auto";
    std::string pacingMode = "auto";
    std::string codec = "auto";
    int audioChannels = 0; // 0 = Auto, 2 = Stereo, 6 = 5.1, 8 = 7.1

    bool isAllAuto() const noexcept {
        return maxWidth == 0 && maxHeight == 0 && maxFps == 0 && maxBitrateKbps == 0 &&
               hdr == "auto" && pacingMode == "auto" && codec == "auto" && audioChannels == 0;
    }

    void clampInPlace() noexcept {
        if (maxWidth < 0) { maxWidth = 0; }
        if (maxHeight < 0) { maxHeight = 0; }
        if (maxFps != 0) { maxFps = std::clamp(maxFps, 30, 240); }
        if (maxBitrateKbps != 0) { maxBitrateKbps = std::clamp(maxBitrateKbps, 5000, 250000); }
        if (hdr != "auto" && hdr != "on" && hdr != "off") { hdr = "auto"; }
        if (pacingMode != "auto" && pacingMode != "lowest_latency" && pacingMode != "balanced" &&
            pacingMode != "smooth") {
            pacingMode = "auto";
        }
        if (codec != "auto" && codec != "av1" && codec != "hevc" && codec != "h264") {
            codec = "auto";
        }
        if (audioChannels != 0 && audioChannels != 2 && audioChannels != 6 && audioChannels != 8) {
            audioChannels = 0;
        }
    }

    // Resolves effective display resolution, FPS, HDR, and audio channel count
    // against client hardware capabilities while honoring any manual override.
    int effectiveWidth(int clientWidth) const noexcept {
        return maxWidth > 0 ? maxWidth : std::max(clientWidth, 1280);
    }
    int effectiveHeight(int clientHeight) const noexcept {
        return maxHeight > 0 ? maxHeight : std::max(clientHeight, 720);
    }
    int effectiveFps(int clientRefreshHz) const noexcept {
        return maxFps > 0 ? maxFps : std::clamp(clientRefreshHz, 30, 240);
    }
    bool effectiveHdr(bool clientDisplayHdr, bool hostSupportsHdr) const noexcept {
        if (hdr == "off") { return false; }
        if (hdr == "on") { return hostSupportsHdr; }
        return clientDisplayHdr && hostSupportsHdr;
    }
    int effectiveAudioChannels(int clientMixChannels, int hostMaxChannels) const noexcept {
        const int target = audioChannels > 0 ? audioChannels : clientMixChannels;
        const int cap = std::min(target, std::max(hostMaxChannels, 2));
        if (cap >= 8) { return 8; }
        if (cap >= 6) { return 6; }
        return 2;
    }

    bool operator==(const StreamQuickSettings&) const = default;
};

} // namespace dish::screen
