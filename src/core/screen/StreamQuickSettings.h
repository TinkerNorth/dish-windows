// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Unified D-103 10-knob Stream Settings model (Global -> Per-PC -> Per-Game ->
// Live Session), target-monitor DisplayProbeInfo, live Fast Path classifier,
// and 3-mode Telemetry HUD selector (D-101). Every knob defaults to Auto so
// first-time users get full native display resolution, native refresh rate,
// HDR10, and surround sound with zero manual tuning. Pure Qt-free C++20.

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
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

// Target monitor & WASAPI default endpoint probe snapshot ("Auto (Max display)").
struct DisplayProbeInfo {
    int width = 1920;
    int height = 1080;
    int refreshRateX100 = 6000; // exact fractional Hz * 100 (e.g. 14386 for 143.86 Hz)
    int refreshHz = 60;         // rounded Hz (e.g. 60, 120, 144, 165, 240)
    bool hdrCapable = false;    // display hardware supports HDR10 (even if Windows HDR is off)
    bool hdrActive = false;     // Windows HDR is currently active on this display
    int maxLuminanceNits = 0;   // DXGI MaxLuminance when hdrActive
    int audioChannels = 2;      // WASAPI default render mix channels (2, 6, or 8)

    bool operator==(const DisplayProbeInfo&) const = default;
};

struct HostStreamCapabilities {
    bool supportsHdr = true;
    bool supportsAv1 = true;
    bool supportsHevc = true;
    bool supportsPyroWave = false;
    bool supportsChroma444 = false;
    bool supportsVirtualDisplay = true;
    int virtualDisplayMaxWidth = 0;     // 0 = unreported / unconstrained
    int virtualDisplayMaxHeight = 0;    // 0 = unreported / unconstrained
    int virtualDisplayMaxRefreshHz = 0; // 0 = unreported / unconstrained
    int physicalMaxRefreshHz = 0;       // 0 = unreported / unconstrained
    bool liveReconfigureSupported = true;
    int maxAudioChannels = 8;
    bool isMoonlight = false;

    bool operator==(const HostStreamCapabilities&) const = default;
};

enum class StreamSettingSource : std::uint8_t {
    Auto = 0U,
    Global = 1U,
    PerPc = 2U,
    PerGame = 3U,
    Live = 4U,
};

inline constexpr std::string_view streamSettingSourceName(StreamSettingSource source) noexcept {
    switch (source) {
    case StreamSettingSource::Global:
        return "global";
    case StreamSettingSource::PerPc:
        return "pc";
    case StreamSettingSource::PerGame:
        return "game";
    case StreamSettingSource::Live:
        return "live";
    case StreamSettingSource::Auto:
        break;
    }
    return "auto";
}

enum class LiveApplyPath : std::uint8_t {
    None = 0U,
    ClientOnly = 1U,
    FastPath1 = 2U, // silent ABR bitrate cap / pacing rate tuning (no banner)
    FastPath2 = 3U, // live virtual display / encoder / session mode reconfig ("Applying…")
    FastPath3 = 4U, // clean stream swap: codec, chroma, audio, display strategy ("Switching…")
};

inline constexpr std::string_view liveApplyPathName(LiveApplyPath path) noexcept {
    switch (path) {
    case LiveApplyPath::ClientOnly:
        return "client_only";
    case LiveApplyPath::FastPath1:
        return "fast_path_1";
    case LiveApplyPath::FastPath2:
        return "fast_path_2";
    case LiveApplyPath::FastPath3:
        return "fast_path_3";
    case LiveApplyPath::None:
        break;
    }
    return "none";
}

// Canonical 11-stop bitrate ladder (D-105): Auto (0) plus 10 explicit caps in kbps.
inline constexpr std::array<int, 11> kCanonicalBitrateLadderKbps{
    0, 5000, 10000, 20000, 35000, 50000, 80000, 100000, 150000, 200000, 250000,
};

inline constexpr bool isCanonicalBitrateKbps(int kbps) noexcept {
    for (const int stop : kCanonicalBitrateLadderKbps) {
        if (stop == kbps) { return true; }
    }
    return false;
}

inline bool isValidResolutionToken(std::string_view v) noexcept {
    return v == "auto" || v == "720p" || v == "1080p" || v == "1440p" || v == "4k" || v == "native";
}

inline constexpr bool isValidRefreshPreset(int hz) noexcept {
    return hz == 0 || hz == 30 || hz == 40 || hz == 45 || hz == 48 || hz == 60 || hz == 90 ||
           hz == 120 || hz == 144 || hz == 165 || hz == 240;
}

inline constexpr bool isValidHdrToken(std::string_view v) noexcept {
    return v == "auto" || v == "hdr10" || v == "sdr" || v == "on" || v == "off";
}

inline constexpr std::string_view canonicalHdrWireToken(std::string_view v) noexcept {
    if (v == "hdr10" || v == "on") { return "hdr10"; }
    if (v == "sdr" || v == "off") { return "sdr"; }
    return "auto";
}

inline bool isValidPacingToken(std::string_view v) noexcept {
    return v == "auto" || v == "lowest_latency" || v == "balanced" || v == "smooth";
}

inline bool isValidCodecToken(std::string_view v) noexcept {
    return v == "auto" || v == "av1" || v == "hevc" || v == "h264" || v == "pyrowave";
}

inline bool isValidChromaToken(std::string_view v) noexcept {
    return v == "auto" || v == "420" || v == "444";
}

inline bool isValidAudioChannels(int ch) noexcept {
    return ch == 0 || ch == 2 || ch == 6 || ch == 8;
}

inline bool isValidSoundStrategyToken(std::string_view v) noexcept {
    return v == "auto" || v == "virtual_sink" || v == "loopback_shared";
}

inline bool isValidDisplayStrategyToken(std::string_view v) noexcept {
    return v == "auto" || v == "virtual" || v == "physical";
}

inline bool isValidSessionModeToken(std::string_view v) noexcept {
    return v == "auto" || v == "game" || v == "desktop";
}

inline constexpr int clampAudioChannelCount(int rawChannels) noexcept {
    if (rawChannels >= 8) { return 8; }
    if (rawChannels >= 6) { return 6; }
    return 2;
}

inline std::string resolutionTokenFromDimensions(int maxWidth, int maxHeight) {
    if (maxWidth <= 0 && maxHeight <= 0) { return "auto"; }
    if (maxHeight <= 720 && maxWidth <= 1280) { return "720p"; }
    if (maxHeight <= 1080 && maxWidth <= 1920) { return "1080p"; }
    if (maxHeight <= 1440 && maxWidth <= 2560) { return "1440p"; }
    if (maxHeight <= 2160 && maxWidth <= 3840) { return "4k"; }
    return "native";
}

struct ResolutionDimensions {
    int width = 1920;
    int height = 1080;

    bool operator==(const ResolutionDimensions&) const = default;
};

// Resolves a D-103 resolution token against the probed display while preserving
// ultrawide / 5K / non-16:9 aspect ratios on "auto" and "native".
inline ResolutionDimensions resolveResolutionDimensions(std::string_view token,
                                                        const DisplayProbeInfo& display) noexcept {
    const int dispW = std::max(display.width, 640);
    const int dispH = std::max(display.height, 360);
    if (token == "720p") { return ResolutionDimensions{1280, 720}; }
    if (token == "1080p") { return ResolutionDimensions{1920, 1080}; }
    if (token == "1440p") { return ResolutionDimensions{2560, 1440}; }
    if (token == "4k") { return ResolutionDimensions{3840, 2160}; }
    // "auto" and "native" both match the target monitor's exact physical pixels.
    return ResolutionDimensions{dispW, dispH};
}

// Computes an optimal default Moonlight RTSP bitrate when maxBitrateKbps == 0
// (Auto), scaled by pixel rate, HDR10, and 4:4:4 chroma without starving high-Hz
// 4K/ultrawide displays.
inline int autoMoonlightBitrateKbps(int width, int height, int fps, bool hdr10,
                                    bool chroma444) noexcept {
    const double pixelsPerSec = static_cast<double>(std::max(width, 640)) *
                                static_cast<double>(std::max(height, 360)) *
                                static_cast<double>(std::clamp(fps, 30, 360));
    // Anchor at ~20 Mbps for 1080p60 (~124.4M px/s), scaling sub-linearly for
    // high pixel rates (1440p120 ~45 Mbps, 4K60 ~60 Mbps, 4K120 ~95 Mbps, 4K240 ~150 Mbps).
    const double ratio = pixelsPerSec / (1920.0 * 1080.0 * 60.0);
    double kbps = 20000.0 * std::pow(std::max(ratio, 0.25), 0.78);
    if (hdr10) { kbps *= 1.2; }
    if (chroma444) { kbps *= 1.35; }
    const int rounded = static_cast<int>(std::lround(kbps / 1000.0)) * 1000;
    return std::clamp(rounded, 10000, 150000);
}

struct SatelliteAutoBitrateRange {
    int floorMbps = 2;
    int startMbps = 15;
    int ceilingMbps = 150;

    bool operator==(const SatelliteAutoBitrateRange&) const = default;
};

// Mirrors Satellite's adaptive rate-control starting point and ceiling so the
// UI can explain concretely what Auto means for the resolved video mode.
inline SatelliteAutoBitrateRange estimateSatelliteAutoBitrateRange(int width, int height, int fps,
                                                                   std::string_view codec,
                                                                   bool av1Supported,
                                                                   bool hevcSupported) noexcept {
    const double safeW = static_cast<double>(std::max(width, 320));
    const double safeH = static_cast<double>(std::max(height, 240));
    const double safeFps = static_cast<double>(std::clamp(fps, 24, 480));
    const bool isAuto = codec.empty() || codec == "auto";
    double bpp = 0.16;
    if (codec == "av1" || (isAuto && av1Supported)) {
        bpp = 0.09;
    } else if (codec == "hevc" || (isAuto && hevcSupported)) {
        bpp = 0.11;
    } else if (codec == "pyrowave") {
        bpp = 0.24;
    }
    const double rawStart = (safeW * safeH * safeFps * bpp) / 1'000'000.0;
    const int startMbps = std::clamp(static_cast<int>(std::lround(rawStart)), 2, 150);
    const int ceilingMbps = std::clamp(startMbps * 3, startMbps, 150);
    return SatelliteAutoBitrateRange{2, startMbps, ceilingMbps};
}

// Formats a concise D-103 Auto summary string for the probed target monitor
// (e.g. "3840×2160 · 144 Hz · HDR10"). Never uses em dashes or exclamation marks.
inline std::string formatAutoDisplaySummary(const DisplayProbeInfo& display) {
    const int w = std::max(display.width, 640);
    const int h = std::max(display.height, 360);
    const int hz = display.refreshHz > 0 ? display.refreshHz
                                         : std::max(30, (display.refreshRateX100 + 50) / 100);
    std::string out = std::to_string(w) + "\xC3\x97" + std::to_string(h) + " \xC2\xB7 " +
                      std::to_string(hz) + " Hz \xC2\xB7 ";
    if (display.hdrActive) {
        out += "HDR10";
    } else if (display.hdrCapable) {
        out += "HDR ready";
    } else {
        out += "SDR";
    }
    return out;
}

// Full 10-knob D-103 flat Stream Settings struct (backward-compatible superset
// of D-101's 6-control StreamQuickSettings).
struct StreamQuickSettings {
    std::string resolution = "auto";      // "auto"|"720p"|"1080p"|"1440p"|"4k"|"native"
    int maxWidth = 0;                     // 0 = Auto (client native)
    int maxHeight = 0;                    // 0 = Auto
    int maxFps = 0;                       // 0 = Auto (client refresh); else 30..240
    int maxBitrateKbps = 0;               // 0 = Auto (ABR); else 5000..250000 kbps
    std::string hdr = "auto";             // "auto"|"on"|"off"
    std::string pacingMode = "auto";      // "auto"|"lowest_latency"|"balanced"|"smooth"
    std::string codec = "auto";           // "auto"|"av1"|"hevc"|"h264"|"pyrowave"
    std::string chroma = "auto";          // "auto"|"420"|"444"
    int audioChannels = 0;                // 0 = Auto, 2 = Stereo, 6 = 5.1, 8 = 7.1
    std::string soundStrategy = "auto";   // "auto"|"virtual_sink"|"loopback_shared"
    std::string displayStrategy = "auto"; // "auto"|"virtual"|"physical"
    std::string sessionMode = "auto";     // "auto"|"game"|"desktop"

    bool isAllAuto() const noexcept {
        return resolution == "auto" && maxWidth == 0 && maxHeight == 0 && maxFps == 0 &&
               maxBitrateKbps == 0 && hdr == "auto" && pacingMode == "auto" && codec == "auto" &&
               chroma == "auto" && audioChannels == 0 && soundStrategy == "auto" &&
               displayStrategy == "auto" && sessionMode == "auto";
    }

    void clampInPlace() {
        if (!isValidResolutionToken(resolution)) { resolution = "auto"; }
        if (maxWidth < 0) { maxWidth = 0; }
        if (maxHeight < 0) { maxHeight = 0; }
        if (resolution == "auto" && (maxWidth > 0 || maxHeight > 0)) {
            resolution = resolutionTokenFromDimensions(maxWidth, maxHeight);
        }
        if (maxFps != 0) { maxFps = std::clamp(maxFps, 30, 240); }
        if (maxBitrateKbps != 0) { maxBitrateKbps = std::clamp(maxBitrateKbps, 5000, 250000); }
        if (!isValidHdrToken(hdr)) { hdr = "auto"; }
        if (!isValidPacingToken(pacingMode)) { pacingMode = "auto"; }
        if (!isValidCodecToken(codec)) { codec = "auto"; }
        if (!isValidChromaToken(chroma)) { chroma = "auto"; }
        if (!isValidAudioChannels(audioChannels)) { audioChannels = 0; }
        if (!isValidSoundStrategyToken(soundStrategy)) { soundStrategy = "auto"; }
        if (!isValidDisplayStrategyToken(displayStrategy)) { displayStrategy = "auto"; }
        if (!isValidSessionModeToken(sessionMode)) { sessionMode = "auto"; }
    }

    int effectiveWidth(int clientWidth) const noexcept {
        if (maxWidth > 0) { return maxWidth; }
        if (resolution == "720p") { return 1280; }
        if (resolution == "1080p") { return 1920; }
        if (resolution == "1440p") { return 2560; }
        if (resolution == "4k") { return 3840; }
        return std::max(clientWidth, 640);
    }
    int effectiveHeight(int clientHeight) const noexcept {
        if (maxHeight > 0) { return maxHeight; }
        if (resolution == "720p") { return 720; }
        if (resolution == "1080p") { return 1080; }
        if (resolution == "1440p") { return 1440; }
        if (resolution == "4k") { return 2160; }
        return std::max(clientHeight, 360);
    }
    int effectiveFps(int clientRefreshHz) const noexcept {
        return maxFps > 0 ? maxFps : std::clamp(clientRefreshHz, 30, 360);
    }
    bool effectiveHdr(bool clientDisplayHdr, bool hostSupportsHdr) const noexcept {
        if (hdr == "off" || hdr == "sdr") { return false; }
        if (hdr == "on" || hdr == "hdr10") { return hostSupportsHdr; }
        return clientDisplayHdr && hostSupportsHdr;
    }
    int effectiveAudioChannels(int clientMixChannels, int hostMaxChannels) const noexcept {
        const int target = audioChannels > 0 ? audioChannels : clientMixChannels;
        const int cap = std::min(target, std::max(hostMaxChannels, 2));
        return clampAudioChannelCount(cap);
    }

    bool operator==(const StreamQuickSettings&) const = default;
};

// Sparse D-103 override set stored per tier (Global, Per-PC, Per-Game, Live).
// std::nullopt means "inherit from parent tier" (or Auto at Global).
struct StreamSettingsOverrides {
    std::optional<std::string> resolution;
    std::optional<int> refreshRateHz;
    std::optional<std::string> hdr;
    std::optional<int> maxBitrateKbps;
    std::optional<std::string> pacingMode;
    std::optional<std::string> codec;
    std::optional<std::string> chroma;
    std::optional<int> audioChannels;
    std::optional<std::string> soundStrategy;
    std::optional<std::string> displayStrategy;
    std::optional<std::string> sessionMode;

    bool isEmpty() const noexcept {
        return !resolution.has_value() && !refreshRateHz.has_value() && !hdr.has_value() &&
               !maxBitrateKbps.has_value() && !pacingMode.has_value() && !codec.has_value() &&
               !chroma.has_value() && !audioChannels.has_value() && !soundStrategy.has_value() &&
               !displayStrategy.has_value() && !sessionMode.has_value();
    }

    int overrideCount() const noexcept {
        int count = 0;
        if (resolution.has_value()) { ++count; }
        if (refreshRateHz.has_value()) { ++count; }
        if (hdr.has_value()) { ++count; }
        if (maxBitrateKbps.has_value()) { ++count; }
        if (pacingMode.has_value()) { ++count; }
        if (codec.has_value()) { ++count; }
        if (chroma.has_value()) { ++count; }
        if (audioChannels.has_value()) { ++count; }
        if (soundStrategy.has_value()) { ++count; }
        if (displayStrategy.has_value()) { ++count; }
        if (sessionMode.has_value()) { ++count; }
        return count;
    }

    void sanitizeInPlace() {
        if (resolution.has_value() && !isValidResolutionToken(*resolution)) { resolution.reset(); }
        if (refreshRateHz.has_value()) {
            if (*refreshRateHz < 0) {
                refreshRateHz.reset();
            } else if (*refreshRateHz != 0) {
                *refreshRateHz = std::clamp(*refreshRateHz, 30, 240);
            }
        }
        if (hdr.has_value() && !isValidHdrToken(*hdr)) { hdr.reset(); }
        if (maxBitrateKbps.has_value()) {
            if (*maxBitrateKbps < 0) {
                maxBitrateKbps.reset();
            } else if (*maxBitrateKbps != 0) {
                *maxBitrateKbps = std::clamp(*maxBitrateKbps, 5000, 250000);
            }
        }
        if (pacingMode.has_value() && !isValidPacingToken(*pacingMode)) { pacingMode.reset(); }
        if (codec.has_value() && !isValidCodecToken(*codec)) { codec.reset(); }
        if (chroma.has_value() && !isValidChromaToken(*chroma)) { chroma.reset(); }
        if (audioChannels.has_value() && !isValidAudioChannels(*audioChannels)) {
            audioChannels.reset();
        }
        if (soundStrategy.has_value() && !isValidSoundStrategyToken(*soundStrategy)) {
            soundStrategy.reset();
        }
        if (displayStrategy.has_value() && !isValidDisplayStrategyToken(*displayStrategy)) {
            displayStrategy.reset();
        }
        if (sessionMode.has_value() && !isValidSessionModeToken(*sessionMode)) {
            sessionMode.reset();
        }
    }

    // Strips fields that are redundant "auto" / 0 when saved at the Global tier
    // (where absent already means Auto).
    void stripRedundantAutoInPlace() {
        sanitizeInPlace();
        if (resolution.has_value() && *resolution == "auto") { resolution.reset(); }
        if (refreshRateHz.has_value() && *refreshRateHz == 0) { refreshRateHz.reset(); }
        if (hdr.has_value() && *hdr == "auto") { hdr.reset(); }
        if (maxBitrateKbps.has_value() && *maxBitrateKbps == 0) { maxBitrateKbps.reset(); }
        if (pacingMode.has_value() && *pacingMode == "auto") { pacingMode.reset(); }
        if (codec.has_value() && *codec == "auto") { codec.reset(); }
        if (chroma.has_value() && *chroma == "auto") { chroma.reset(); }
        if (audioChannels.has_value() && *audioChannels == 0) { audioChannels.reset(); }
        if (soundStrategy.has_value() && *soundStrategy == "auto") { soundStrategy.reset(); }
        if (displayStrategy.has_value() && *displayStrategy == "auto") { displayStrategy.reset(); }
        if (sessionMode.has_value() && *sessionMode == "auto") { sessionMode.reset(); }
    }

    // Merges only explicitly present fields from `delta`, preserving sparse
    // inheritance on untouched knobs.
    void mergeFrom(const StreamSettingsOverrides& delta) {
        if (delta.resolution.has_value()) { resolution = delta.resolution; }
        if (delta.refreshRateHz.has_value()) { refreshRateHz = delta.refreshRateHz; }
        if (delta.hdr.has_value()) { hdr = delta.hdr; }
        if (delta.maxBitrateKbps.has_value()) { maxBitrateKbps = delta.maxBitrateKbps; }
        if (delta.pacingMode.has_value()) { pacingMode = delta.pacingMode; }
        if (delta.codec.has_value()) { codec = delta.codec; }
        if (delta.chroma.has_value()) { chroma = delta.chroma; }
        if (delta.audioChannels.has_value()) { audioChannels = delta.audioChannels; }
        if (delta.soundStrategy.has_value()) { soundStrategy = delta.soundStrategy; }
        if (delta.displayStrategy.has_value()) { displayStrategy = delta.displayStrategy; }
        if (delta.sessionMode.has_value()) { sessionMode = delta.sessionMode; }
        sanitizeInPlace();
    }

    static StreamSettingsOverrides fromQuickSettings(const StreamQuickSettings& raw) {
        StreamQuickSettings qs = raw;
        qs.clampInPlace();
        StreamSettingsOverrides o;
        if (qs.resolution != "auto") { o.resolution = qs.resolution; }
        if (qs.maxFps > 0) { o.refreshRateHz = qs.maxFps; }
        if (qs.hdr != "auto") { o.hdr = qs.hdr; }
        if (qs.maxBitrateKbps > 0) { o.maxBitrateKbps = qs.maxBitrateKbps; }
        if (qs.pacingMode != "auto") { o.pacingMode = qs.pacingMode; }
        if (qs.codec != "auto") { o.codec = qs.codec; }
        if (qs.chroma != "auto") { o.chroma = qs.chroma; }
        if (qs.audioChannels > 0) { o.audioChannels = qs.audioChannels; }
        if (qs.soundStrategy != "auto") { o.soundStrategy = qs.soundStrategy; }
        if (qs.displayStrategy != "auto") { o.displayStrategy = qs.displayStrategy; }
        if (qs.sessionMode != "auto") { o.sessionMode = qs.sessionMode; }
        return o;
    }

    bool operator==(const StreamSettingsOverrides&) const = default;
};

struct ResolvedStreamSettings {
    // Symbolic tokens (for UI & wire quickSettings).
    std::string resolution = "auto";
    int refreshRateHz = 0; // 0 = Auto
    std::string hdr = "auto";
    int maxBitrateKbps = 0; // 0 = Auto (ABR)
    std::string pacingMode = "auto";
    std::string codec = "auto";
    std::string chroma = "auto";
    int audioChannels = 0; // 0 = Auto
    std::string soundStrategy = "auto";
    std::string displayStrategy = "auto";
    std::string sessionMode = "auto";

    // Concrete effective values resolved against DisplayProbeInfo + HostStreamCapabilities.
    int effectiveWidth = 1920;
    int effectiveHeight = 1080;
    int effectiveFps = 60;
    int effectiveRefreshRateX100 = 6000;
    bool effectiveHdr10 = false;
    int effectiveMoonlightBitrateKbps = 20000;
    SatelliteAutoBitrateRange effectiveSatelliteAutoBitrate{};
    std::string effectivePacingMode = "lowest_latency";
    std::string effectiveChroma = "420";
    int effectiveAudioChannels = 2;

    // Provenance per knob so every UI tier can show "Default (...)" vs "Custom".
    StreamSettingSource resolutionSource = StreamSettingSource::Auto;
    StreamSettingSource refreshRateSource = StreamSettingSource::Auto;
    StreamSettingSource hdrSource = StreamSettingSource::Auto;
    StreamSettingSource maxBitrateSource = StreamSettingSource::Auto;
    StreamSettingSource pacingModeSource = StreamSettingSource::Auto;
    StreamSettingSource codecSource = StreamSettingSource::Auto;
    StreamSettingSource chromaSource = StreamSettingSource::Auto;
    StreamSettingSource audioChannelsSource = StreamSettingSource::Auto;
    StreamSettingSource soundStrategySource = StreamSettingSource::Auto;
    StreamSettingSource displayStrategySource = StreamSettingSource::Auto;
    StreamSettingSource sessionModeSource = StreamSettingSource::Auto;

    // Converts into a flat StreamQuickSettings carrying resolved tokens and
    // explicit dimensions only when resolution != "auto".
    StreamQuickSettings toQuickSettings() const {
        StreamQuickSettings qs;
        qs.resolution = resolution;
        if (resolution != "auto") {
            qs.maxWidth = effectiveWidth;
            qs.maxHeight = effectiveHeight;
        }
        qs.maxFps = refreshRateHz;
        qs.maxBitrateKbps = maxBitrateKbps;
        qs.hdr = hdr;
        qs.pacingMode = pacingMode;
        qs.codec = codec;
        qs.chroma = chroma;
        qs.audioChannels = audioChannels;
        qs.soundStrategy = soundStrategy;
        qs.displayStrategy = displayStrategy;
        qs.sessionMode = sessionMode;
        return qs;
    }

    bool operator==(const ResolvedStreamSettings&) const = default;
};

namespace detail {

template <typename T>
inline void pickCascade(const std::optional<T>& global, const std::optional<T>& perPc,
                        const std::optional<T>& perGame, const std::optional<T>& live,
                        const T& autoDefault, T& valueOut, StreamSettingSource& sourceOut) {
    if (live.has_value()) {
        valueOut = *live;
        sourceOut = StreamSettingSource::Live;
        return;
    }
    if (perGame.has_value()) {
        valueOut = *perGame;
        sourceOut = StreamSettingSource::PerGame;
        return;
    }
    if (perPc.has_value()) {
        valueOut = *perPc;
        sourceOut = StreamSettingSource::PerPc;
        return;
    }
    if (global.has_value()) {
        valueOut = *global;
        sourceOut = StreamSettingSource::Global;
        return;
    }
    valueOut = autoDefault;
    sourceOut = StreamSettingSource::Auto;
}

} // namespace detail

// Resolves the canonical D-103 4-layer cascade:
//   Live Session > Per-Game > Per-PC > Global > Auto (Target Display).
inline ResolvedStreamSettings
resolveStreamSettings(const StreamSettingsOverrides& globalRaw,
                      const StreamSettingsOverrides& perPcRaw,
                      const StreamSettingsOverrides& perGameRaw,
                      const StreamSettingsOverrides& liveRaw, const DisplayProbeInfo& display,
                      const HostStreamCapabilities& hostCaps = HostStreamCapabilities{}) {
    StreamSettingsOverrides global = globalRaw;
    StreamSettingsOverrides perPc = perPcRaw;
    StreamSettingsOverrides perGame = perGameRaw;
    StreamSettingsOverrides live = liveRaw;
    global.sanitizeInPlace();
    perPc.sanitizeInPlace();
    perGame.sanitizeInPlace();
    live.sanitizeInPlace();

    ResolvedStreamSettings out;
    detail::pickCascade(global.resolution, perPc.resolution, perGame.resolution, live.resolution,
                        std::string("auto"), out.resolution, out.resolutionSource);
    detail::pickCascade(global.refreshRateHz, perPc.refreshRateHz, perGame.refreshRateHz,
                        live.refreshRateHz, 0, out.refreshRateHz, out.refreshRateSource);
    detail::pickCascade(global.hdr, perPc.hdr, perGame.hdr, live.hdr, std::string("auto"), out.hdr,
                        out.hdrSource);
    detail::pickCascade(global.maxBitrateKbps, perPc.maxBitrateKbps, perGame.maxBitrateKbps,
                        live.maxBitrateKbps, 0, out.maxBitrateKbps, out.maxBitrateSource);
    detail::pickCascade(global.pacingMode, perPc.pacingMode, perGame.pacingMode, live.pacingMode,
                        std::string("auto"), out.pacingMode, out.pacingModeSource);
    detail::pickCascade(global.codec, perPc.codec, perGame.codec, live.codec, std::string("auto"),
                        out.codec, out.codecSource);
    detail::pickCascade(global.chroma, perPc.chroma, perGame.chroma, live.chroma,
                        std::string("auto"), out.chroma, out.chromaSource);
    detail::pickCascade(global.audioChannels, perPc.audioChannels, perGame.audioChannels,
                        live.audioChannels, 0, out.audioChannels, out.audioChannelsSource);
    detail::pickCascade(global.soundStrategy, perPc.soundStrategy, perGame.soundStrategy,
                        live.soundStrategy, std::string("auto"), out.soundStrategy,
                        out.soundStrategySource);
    detail::pickCascade(global.displayStrategy, perPc.displayStrategy, perGame.displayStrategy,
                        live.displayStrategy, std::string("auto"), out.displayStrategy,
                        out.displayStrategySource);
    detail::pickCascade(global.sessionMode, perPc.sessionMode, perGame.sessionMode,
                        live.sessionMode, std::string("auto"), out.sessionMode,
                        out.sessionModeSource);

    // Resolve concrete target dimensions (preserving ultrawide / 5K on auto/native,
    // clamped to the host's reported virtual display envelope when active).
    const ResolutionDimensions dims = resolveResolutionDimensions(out.resolution, display);
    out.effectiveWidth = dims.width;
    out.effectiveHeight = dims.height;
    const bool usingVirtualDisplay =
        out.displayStrategy == "virtual" ||
        (out.displayStrategy == "auto" && hostCaps.supportsVirtualDisplay);
    if (usingVirtualDisplay) {
        if (hostCaps.virtualDisplayMaxWidth > 0) {
            out.effectiveWidth = std::min(out.effectiveWidth, hostCaps.virtualDisplayMaxWidth);
        }
        if (hostCaps.virtualDisplayMaxHeight > 0) {
            out.effectiveHeight = std::min(out.effectiveHeight, hostCaps.virtualDisplayMaxHeight);
        }
    }

    // Resolve refresh rate (preserving fractional clientRefreshRateX100 on Auto!).
    const int displayHz = display.refreshHz > 0
                              ? std::clamp(display.refreshHz, 30, 360)
                              : std::clamp((display.refreshRateX100 + 50) / 100, 30, 360);
    if (out.refreshRateHz > 0) {
        out.effectiveFps = std::clamp(out.refreshRateHz, 30, 240);
        out.effectiveRefreshRateX100 = out.effectiveFps * 100;
    } else {
        out.effectiveFps = displayHz;
        out.effectiveRefreshRateX100 =
            display.refreshRateX100 >= 3000 ? display.refreshRateX100 : (displayHz * 100);
    }
    const int hostMaxHz =
        usingVirtualDisplay ? hostCaps.virtualDisplayMaxRefreshHz : hostCaps.physicalMaxRefreshHz;
    if (hostMaxHz > 0 && out.effectiveFps > hostMaxHz) {
        out.effectiveFps = std::max(hostMaxHz, 30);
        out.effectiveRefreshRateX100 =
            std::min(out.effectiveRefreshRateX100, out.effectiveFps * 100);
    }

    // Resolve HDR10: Auto requires active Windows HDR + host HDR support; hdr10/on forces
    // HDR10 when host supports it; sdr/off always requests SDR.
    if (out.hdr == "off" || out.hdr == "sdr") {
        out.effectiveHdr10 = false;
    } else if (out.hdr == "on" || out.hdr == "hdr10") {
        out.effectiveHdr10 = hostCaps.supportsHdr;
    } else {
        out.effectiveHdr10 = display.hdrActive && hostCaps.supportsHdr;
    }

    // Resolve chroma: "444" only when explicitly chosen AND mutually supported.
    out.effectiveChroma = (out.chroma == "444" && hostCaps.supportsChroma444) ? "444" : "420";

    // Resolve pacing mode: Auto -> lowest_latency.
    out.effectivePacingMode = (out.pacingMode == "auto") ? "lowest_latency" : out.pacingMode;

    // Resolve audio channels: Auto -> probed WASAPI mix channels capped to host max.
    const int wantedCh =
        out.audioChannels > 0 ? out.audioChannels : clampAudioChannelCount(display.audioChannels);
    out.effectiveAudioChannels =
        clampAudioChannelCount(std::min(wantedCh, std::max(hostCaps.maxAudioChannels, 2)));

    // Resolve Moonlight RTSP bitrate (explicit cap or smart Auto curve) and
    // Satellite's adaptive Auto bitrate estimate for UI explanations.
    out.effectiveMoonlightBitrateKbps =
        out.maxBitrateKbps > 0
            ? std::clamp(out.maxBitrateKbps, 5000, 250000)
            : autoMoonlightBitrateKbps(out.effectiveWidth, out.effectiveHeight, out.effectiveFps,
                                       out.effectiveHdr10, out.effectiveChroma == "444");
    out.effectiveSatelliteAutoBitrate =
        estimateSatelliteAutoBitrateRange(out.effectiveWidth, out.effectiveHeight, out.effectiveFps,
                                          out.codec, hostCaps.supportsAv1, hostCaps.supportsHevc);

    return out;
}

// Classifies a live mid-stream settings delta into Satellite Protocol 7's
// Fast Path 1 / Fast Path 2 / Fast Path 3 (D-103 §4.2):
//   - FastPath3 (stream swap): codec, chroma, audioChannels, displayStrategy
//   - FastPath2 (picture/session reconfig): resolution, refresh, HDR, sessionMode
//   - FastPath1 (rate tuning / sound capture): maxBitrateKbps, pacingMode, soundStrategy
inline LiveApplyPath classifyLiveSettingsChange(const ResolvedStreamSettings& prev,
                                                const ResolvedStreamSettings& next) noexcept {
    if (prev.codec != next.codec || prev.effectiveChroma != next.effectiveChroma ||
        prev.chroma != next.chroma || prev.effectiveAudioChannels != next.effectiveAudioChannels ||
        prev.audioChannels != next.audioChannels || prev.displayStrategy != next.displayStrategy) {
        return LiveApplyPath::FastPath3;
    }
    if (prev.effectiveWidth != next.effectiveWidth ||
        prev.effectiveHeight != next.effectiveHeight || prev.resolution != next.resolution ||
        prev.effectiveFps != next.effectiveFps || prev.refreshRateHz != next.refreshRateHz ||
        prev.effectiveHdr10 != next.effectiveHdr10 || prev.hdr != next.hdr ||
        prev.sessionMode != next.sessionMode) {
        return LiveApplyPath::FastPath2;
    }
    if (prev.maxBitrateKbps != next.maxBitrateKbps ||
        prev.effectivePacingMode != next.effectivePacingMode ||
        prev.pacingMode != next.pacingMode || prev.soundStrategy != next.soundStrategy) {
        return LiveApplyPath::FastPath1;
    }
    return LiveApplyPath::None;
}

} // namespace dish::screen
