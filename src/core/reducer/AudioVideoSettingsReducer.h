// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt-free AudioVideoSettingsReducer (D-110, arch/04 §3.3, ERR-WIRE-01/05/12):
// Enforces compile-time separation between Video (9 knobs) and Audio (4 knobs)
// across the 4-tier cascade (Global -> Per-PC -> Per-Game -> Live), true sparse
// reset back to inherited parent tiers, domain-isolated promotion, canonical
// "hdr10"|"sdr"|"auto" wire serialization, 40/45/48 Hz handheld presets, and
// honest ViewerAudioOffer probing (maxChannels = 8, preferredChannels = probed,
// liveAudioSwitch = true).

#pragma once

#include "core/screen/StreamQuickSettings.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace dish::reducer {

enum class ResolutionPreset : std::uint8_t {
    Auto = 0U,
    P720 = 1U,
    P1080 = 2U,
    P1440 = 3U,
    Uhd4K = 4U,
    Native = 5U,
};

enum class HdrPreference : std::uint8_t {
    Auto = 0U,
    Hdr10 = 1U,
    Sdr = 2U,
};

enum class FramePacingMode : std::uint8_t {
    LowestLatency = 0U,
    Balanced = 1U,
    Smooth = 2U,
};

enum class CodecPreference : std::uint8_t {
    Auto = 0U,
    Av1 = 1U,
    Hevc = 2U,
    H264 = 3U,
    PyroWave = 4U,
};

enum class ChromaSubsampling : std::uint8_t {
    Yuv420 = 0U,
    Yuv444 = 1U,
};

enum class DisplayStrategyPref : std::uint8_t {
    Auto = 0U,
    Virtual = 1U,
    Physical = 2U,
};

enum class SessionModePref : std::uint8_t {
    Auto = 0U,
    Game = 1U,
    Desktop = 2U,
};

enum class SoundStrategyPref : std::uint8_t {
    Auto = 0U,
    VirtualSink = 1U,
    LoopbackShared = 2U,
};

enum class AudioRoutePref : std::uint8_t {
    WithStream = 0U,
    DeviceOnly = 1U,
    PcOnly = 2U,
    Both = 3U,
    Off = 4U,
};

enum class AudioSourcePref : std::uint8_t {
    SystemDefault = 0U,
    AppProcess = 1U,
    ExcludeVoice = 2U,
};

inline constexpr std::array<int, 11> kCanonicalRefreshPresetsHz{
    0, 30, 40, 45, 48, 60, 90, 120, 144, 165, 240,
};

inline constexpr bool isCanonicalRefreshPresetHz(int hz) noexcept {
    for (const int p : kCanonicalRefreshPresetsHz) {
        if (p == hz) { return true; }
    }
    return false;
}

inline constexpr std::string_view resolutionPresetWire(ResolutionPreset p) noexcept {
    switch (p) {
    case ResolutionPreset::P720:
        return "720p";
    case ResolutionPreset::P1080:
        return "1080p";
    case ResolutionPreset::P1440:
        return "1440p";
    case ResolutionPreset::Uhd4K:
        return "4k";
    case ResolutionPreset::Native:
        return "native";
    case ResolutionPreset::Auto:
        break;
    }
    return "auto";
}

inline constexpr ResolutionPreset parseResolutionPreset(std::string_view wire) noexcept {
    if (wire == "720p") { return ResolutionPreset::P720; }
    if (wire == "1080p") { return ResolutionPreset::P1080; }
    if (wire == "1440p") { return ResolutionPreset::P1440; }
    if (wire == "4k") { return ResolutionPreset::Uhd4K; }
    if (wire == "native") { return ResolutionPreset::Native; }
    return ResolutionPreset::Auto;
}

// Canonical wire HDR spelling (RES-5, ERR-WIRE-05): "auto" | "hdr10" | "sdr".
inline constexpr std::string_view hdrPreferenceWire(HdrPreference hdr) noexcept {
    switch (hdr) {
    case HdrPreference::Hdr10:
        return "hdr10";
    case HdrPreference::Sdr:
        return "sdr";
    case HdrPreference::Auto:
        break;
    }
    return "auto";
}

// Tolerates legacy persisted "on"/"off" alongside canonical "hdr10"/"sdr".
inline constexpr HdrPreference parseHdrPreference(std::string_view wire) noexcept {
    if (wire == "hdr10" || wire == "on") { return HdrPreference::Hdr10; }
    if (wire == "sdr" || wire == "off") { return HdrPreference::Sdr; }
    return HdrPreference::Auto;
}

inline constexpr std::string_view framePacingModeWire(FramePacingMode mode) noexcept {
    switch (mode) {
    case FramePacingMode::LowestLatency:
        return "lowest_latency";
    case FramePacingMode::Smooth:
        return "smooth";
    case FramePacingMode::Balanced:
        break;
    }
    return "balanced";
}

inline constexpr FramePacingMode parseFramePacingMode(std::string_view wire) noexcept {
    if (wire == "lowest_latency") { return FramePacingMode::LowestLatency; }
    if (wire == "smooth") { return FramePacingMode::Smooth; }
    return FramePacingMode::Balanced;
}

inline constexpr std::string_view codecPreferenceWire(CodecPreference codec) noexcept {
    switch (codec) {
    case CodecPreference::Av1:
        return "av1";
    case CodecPreference::Hevc:
        return "hevc";
    case CodecPreference::H264:
        return "h264";
    case CodecPreference::PyroWave:
        return "pyrowave";
    case CodecPreference::Auto:
        break;
    }
    return "auto";
}

inline constexpr CodecPreference parseCodecPreference(std::string_view wire) noexcept {
    if (wire == "av1") { return CodecPreference::Av1; }
    if (wire == "hevc") { return CodecPreference::Hevc; }
    if (wire == "h264") { return CodecPreference::H264; }
    if (wire == "pyrowave") { return CodecPreference::PyroWave; }
    return CodecPreference::Auto;
}

inline constexpr std::string_view chromaSubsamplingWire(ChromaSubsampling chroma) noexcept {
    return chroma == ChromaSubsampling::Yuv444 ? "444" : "420";
}

inline constexpr ChromaSubsampling parseChromaSubsampling(std::string_view wire) noexcept {
    return wire == "444" ? ChromaSubsampling::Yuv444 : ChromaSubsampling::Yuv420;
}

inline constexpr std::string_view displayStrategyWire(DisplayStrategyPref strat) noexcept {
    switch (strat) {
    case DisplayStrategyPref::Virtual:
        return "virtual";
    case DisplayStrategyPref::Physical:
        return "physical";
    case DisplayStrategyPref::Auto:
        break;
    }
    return "auto";
}

inline constexpr DisplayStrategyPref parseDisplayStrategy(std::string_view wire) noexcept {
    if (wire == "virtual") { return DisplayStrategyPref::Virtual; }
    if (wire == "physical") { return DisplayStrategyPref::Physical; }
    return DisplayStrategyPref::Auto;
}

inline constexpr std::string_view sessionModeWire(SessionModePref mode) noexcept {
    switch (mode) {
    case SessionModePref::Game:
        return "game";
    case SessionModePref::Desktop:
        return "desktop";
    case SessionModePref::Auto:
        break;
    }
    return "auto";
}

inline constexpr SessionModePref parseSessionMode(std::string_view wire) noexcept {
    if (wire == "game") { return SessionModePref::Game; }
    if (wire == "desktop") { return SessionModePref::Desktop; }
    return SessionModePref::Auto;
}

inline constexpr std::string_view soundStrategyWire(SoundStrategyPref strat) noexcept {
    switch (strat) {
    case SoundStrategyPref::VirtualSink:
        return "virtual_sink";
    case SoundStrategyPref::LoopbackShared:
        return "loopback_shared";
    case SoundStrategyPref::Auto:
        break;
    }
    return "auto";
}

inline constexpr SoundStrategyPref parseSoundStrategy(std::string_view wire) noexcept {
    if (wire == "virtual_sink") { return SoundStrategyPref::VirtualSink; }
    if (wire == "loopback_shared") { return SoundStrategyPref::LoopbackShared; }
    return SoundStrategyPref::Auto;
}

inline constexpr std::string_view audioRouteWire(AudioRoutePref route) noexcept {
    switch (route) {
    case AudioRoutePref::DeviceOnly:
        return "device_only";
    case AudioRoutePref::PcOnly:
        return "pc_only";
    case AudioRoutePref::Both:
        return "both";
    case AudioRoutePref::Off:
        return "off";
    case AudioRoutePref::WithStream:
        break;
    }
    return "with_stream";
}

inline constexpr AudioRoutePref parseAudioRoute(std::string_view wire) noexcept {
    if (wire == "device_only") { return AudioRoutePref::DeviceOnly; }
    if (wire == "pc_only") { return AudioRoutePref::PcOnly; }
    if (wire == "both") { return AudioRoutePref::Both; }
    if (wire == "off" || wire == "muted") { return AudioRoutePref::Off; }
    return AudioRoutePref::WithStream;
}

inline constexpr std::string_view audioSourceWire(AudioSourcePref source) noexcept {
    switch (source) {
    case AudioSourcePref::AppProcess:
        return "app_process";
    case AudioSourcePref::ExcludeVoice:
        return "exclude_voice";
    case AudioSourcePref::SystemDefault:
        break;
    }
    return "system_default";
}

inline constexpr AudioSourcePref parseAudioSource(std::string_view wire) noexcept {
    if (wire == "app_process") { return AudioSourcePref::AppProcess; }
    if (wire == "exclude_voice") { return AudioSourcePref::ExcludeVoice; }
    return AudioSourcePref::SystemDefault;
}

struct VideoSettings {
    ResolutionPreset resolution = ResolutionPreset::Auto;
    int refreshHz = 0; // 0 = Auto
    HdrPreference hdr = HdrPreference::Auto;
    int maxBitrateKbps = 0; // 0 = Auto (ABR)
    FramePacingMode pacing = FramePacingMode::Balanced;
    CodecPreference codec = CodecPreference::Auto;
    ChromaSubsampling chroma = ChromaSubsampling::Yuv420;
    DisplayStrategyPref displayStrategy = DisplayStrategyPref::Auto;
    SessionModePref sessionMode = SessionModePref::Auto;

    constexpr bool operator==(const VideoSettings&) const = default;
};

struct AudioSettings {
    int audioChannels = 0; // 0 = Auto, 2, 6, 8
    SoundStrategyPref soundStrategy = SoundStrategyPref::Auto;
    AudioRoutePref audioRoute = AudioRoutePref::WithStream;
    AudioSourcePref audioSource = AudioSourcePref::SystemDefault;

    constexpr bool operator==(const AudioSettings&) const = default;
};

// Sparse Video-only override (9 knobs). Cannot hold or mutate Audio fields.
struct VideoSettingsOverride {
    std::optional<ResolutionPreset> resolution;
    std::optional<int> refreshHz;
    std::optional<HdrPreference> hdr;
    std::optional<int> maxBitrateKbps;
    std::optional<FramePacingMode> pacing;
    std::optional<CodecPreference> codec;
    std::optional<ChromaSubsampling> chroma;
    std::optional<DisplayStrategyPref> displayStrategy;
    std::optional<SessionModePref> sessionMode;

    constexpr bool isEmpty() const noexcept {
        return !resolution.has_value() && !refreshHz.has_value() && !hdr.has_value() &&
               !maxBitrateKbps.has_value() && !pacing.has_value() && !codec.has_value() &&
               !chroma.has_value() && !displayStrategy.has_value() && !sessionMode.has_value();
    }

    constexpr void mergeFrom(const VideoSettingsOverride& delta) noexcept {
        if (delta.resolution.has_value()) { resolution = delta.resolution; }
        if (delta.refreshHz.has_value()) {
            refreshHz = *delta.refreshHz <= 0 ? 0 : std::clamp(*delta.refreshHz, 30, 240);
        }
        if (delta.hdr.has_value()) { hdr = delta.hdr; }
        if (delta.maxBitrateKbps.has_value()) {
            maxBitrateKbps =
                *delta.maxBitrateKbps <= 0 ? 0 : std::clamp(*delta.maxBitrateKbps, 5000, 250000);
        }
        if (delta.pacing.has_value()) { pacing = delta.pacing; }
        if (delta.codec.has_value()) { codec = delta.codec; }
        if (delta.chroma.has_value()) { chroma = delta.chroma; }
        if (delta.displayStrategy.has_value()) { displayStrategy = delta.displayStrategy; }
        if (delta.sessionMode.has_value()) { sessionMode = delta.sessionMode; }
    }

    constexpr bool operator==(const VideoSettingsOverride&) const = default;
};

// Sparse Audio-only override (4 knobs). Cannot hold or mutate Video fields.
struct AudioSettingsOverride {
    std::optional<int> audioChannels;
    std::optional<SoundStrategyPref> soundStrategy;
    std::optional<AudioRoutePref> audioRoute;
    std::optional<AudioSourcePref> audioSource;

    constexpr bool isEmpty() const noexcept {
        return !audioChannels.has_value() && !soundStrategy.has_value() &&
               !audioRoute.has_value() && !audioSource.has_value();
    }

    constexpr void mergeFrom(const AudioSettingsOverride& delta) noexcept {
        if (delta.audioChannels.has_value()) {
            const int ch = *delta.audioChannels;
            audioChannels = (ch == 0 || ch == 2 || ch == 6 || ch == 8) ? ch : 0;
        }
        if (delta.soundStrategy.has_value()) { soundStrategy = delta.soundStrategy; }
        if (delta.audioRoute.has_value()) { audioRoute = delta.audioRoute; }
        if (delta.audioSource.has_value()) { audioSource = delta.audioSource; }
    }

    constexpr bool operator==(const AudioSettingsOverride&) const = default;
};

struct SettingsCascade {
    VideoSettingsOverride globalVideo{};
    VideoSettingsOverride pcVideo{};
    VideoSettingsOverride gameVideo{};
    VideoSettingsOverride liveVideo{};

    AudioSettingsOverride globalAudio{};
    AudioSettingsOverride pcAudio{};
    AudioSettingsOverride gameAudio{};
    AudioSettingsOverride liveAudio{};

    constexpr bool operator==(const SettingsCascade&) const = default;
};

inline constexpr SettingsCascade applyLiveVideoPatch(SettingsCascade cascade,
                                                     const VideoSettingsOverride& patch) noexcept {
    cascade.liveVideo.mergeFrom(patch);
    return cascade;
}

inline constexpr SettingsCascade applyLiveAudioPatch(SettingsCascade cascade,
                                                     const AudioSettingsOverride& patch) noexcept {
    cascade.liveAudio.mergeFrom(patch);
    return cascade;
}

// True sparse reset: clears ONLY liveVideo (all std::nullopt) so Tier 3/2/1
// inherited video settings apply again and liveAudio stays completely untouched.
inline constexpr SettingsCascade resetLiveVideo(SettingsCascade cascade) noexcept {
    cascade.liveVideo = VideoSettingsOverride{};
    return cascade;
}

// True sparse reset: clears ONLY liveAudio (all std::nullopt) so Tier 3/2/1
// inherited audio settings apply again and liveVideo stays completely untouched.
inline constexpr SettingsCascade resetLiveAudio(SettingsCascade cascade) noexcept {
    cascade.liveAudio = AudioSettingsOverride{};
    return cascade;
}

inline constexpr SettingsCascade promoteLiveVideoToGame(SettingsCascade cascade) noexcept {
    cascade.gameVideo.mergeFrom(cascade.liveVideo);
    cascade.liveVideo = VideoSettingsOverride{};
    return cascade;
}

inline constexpr SettingsCascade promoteLiveVideoToPc(SettingsCascade cascade) noexcept {
    cascade.pcVideo.mergeFrom(cascade.liveVideo);
    cascade.liveVideo = VideoSettingsOverride{};
    return cascade;
}

inline constexpr SettingsCascade promoteLiveAudioToGame(SettingsCascade cascade) noexcept {
    cascade.gameAudio.mergeFrom(cascade.liveAudio);
    cascade.liveAudio = AudioSettingsOverride{};
    return cascade;
}

inline constexpr SettingsCascade promoteLiveAudioToPc(SettingsCascade cascade) noexcept {
    cascade.pcAudio.mergeFrom(cascade.liveAudio);
    cascade.liveAudio = AudioSettingsOverride{};
    return cascade;
}

// Honest Viewer Audio Offer (ERR-WIRE-01, AUD-6):
// Always advertises maxChannels = 8 and liveAudioSwitch = true while setting
// preferredChannels to the probed local render endpoint (2, 6, or 8).
struct ViewerAudioOffer {
    int maxChannels = 8;
    int preferredChannels = 2;
    bool liveAudioSwitch = true;

    constexpr bool operator==(const ViewerAudioOffer&) const = default;
};

inline constexpr ViewerAudioOffer buildViewerAudioOffer(int probedEndpointChannels) noexcept {
    return ViewerAudioOffer{8, dish::screen::clampAudioChannelCount(probedEndpointChannels), true};
}

namespace detail {

template <typename T>
inline constexpr T resolveLayer(const std::optional<T>& global, const std::optional<T>& pc,
                                const std::optional<T>& game, const std::optional<T>& live,
                                T fallback) noexcept {
    if (live.has_value()) { return *live; }
    if (game.has_value()) { return *game; }
    if (pc.has_value()) { return *pc; }
    if (global.has_value()) { return *global; }
    return fallback;
}

} // namespace detail

struct ResolvedAudioVideoSettings {
    VideoSettings video{};
    AudioSettings audio{};
    int effectiveWidth = 1920;
    int effectiveHeight = 1080;
    int effectiveFps = 60;
    bool effectiveHdr10 = false;
    int effectiveAudioChannels = 2;
    bool hasLiveVideoOverrides = false;
    bool hasLiveAudioOverrides = false;

    constexpr bool operator==(const ResolvedAudioVideoSettings&) const = default;
};

inline ResolvedAudioVideoSettings
resolveAudioVideoSettings(const SettingsCascade& c, const dish::screen::DisplayProbeInfo& display,
                          const dish::screen::HostStreamCapabilities& hostCaps = {}) noexcept {
    ResolvedAudioVideoSettings out{};
    out.video.resolution =
        detail::resolveLayer(c.globalVideo.resolution, c.pcVideo.resolution, c.gameVideo.resolution,
                             c.liveVideo.resolution, ResolutionPreset::Auto);
    out.video.refreshHz = detail::resolveLayer(c.globalVideo.refreshHz, c.pcVideo.refreshHz,
                                               c.gameVideo.refreshHz, c.liveVideo.refreshHz, 0);
    out.video.hdr = detail::resolveLayer(c.globalVideo.hdr, c.pcVideo.hdr, c.gameVideo.hdr,
                                         c.liveVideo.hdr, HdrPreference::Auto);
    out.video.maxBitrateKbps =
        detail::resolveLayer(c.globalVideo.maxBitrateKbps, c.pcVideo.maxBitrateKbps,
                             c.gameVideo.maxBitrateKbps, c.liveVideo.maxBitrateKbps, 0);
    out.video.pacing =
        detail::resolveLayer(c.globalVideo.pacing, c.pcVideo.pacing, c.gameVideo.pacing,
                             c.liveVideo.pacing, FramePacingMode::Balanced);
    out.video.codec = detail::resolveLayer(c.globalVideo.codec, c.pcVideo.codec, c.gameVideo.codec,
                                           c.liveVideo.codec, CodecPreference::Auto);
    out.video.chroma =
        detail::resolveLayer(c.globalVideo.chroma, c.pcVideo.chroma, c.gameVideo.chroma,
                             c.liveVideo.chroma, ChromaSubsampling::Yuv420);
    out.video.displayStrategy = detail::resolveLayer(
        c.globalVideo.displayStrategy, c.pcVideo.displayStrategy, c.gameVideo.displayStrategy,
        c.liveVideo.displayStrategy, DisplayStrategyPref::Auto);
    out.video.sessionMode = detail::resolveLayer(c.globalVideo.sessionMode, c.pcVideo.sessionMode,
                                                 c.gameVideo.sessionMode, c.liveVideo.sessionMode,
                                                 SessionModePref::Auto);

    out.audio.audioChannels =
        detail::resolveLayer(c.globalAudio.audioChannels, c.pcAudio.audioChannels,
                             c.gameAudio.audioChannels, c.liveAudio.audioChannels, 0);
    out.audio.soundStrategy = detail::resolveLayer(
        c.globalAudio.soundStrategy, c.pcAudio.soundStrategy, c.gameAudio.soundStrategy,
        c.liveAudio.soundStrategy, SoundStrategyPref::Auto);
    out.audio.audioRoute =
        detail::resolveLayer(c.globalAudio.audioRoute, c.pcAudio.audioRoute, c.gameAudio.audioRoute,
                             c.liveAudio.audioRoute, AudioRoutePref::WithStream);
    out.audio.audioSource = detail::resolveLayer(c.globalAudio.audioSource, c.pcAudio.audioSource,
                                                 c.gameAudio.audioSource, c.liveAudio.audioSource,
                                                 AudioSourcePref::SystemDefault);

    const auto dims = dish::screen::resolveResolutionDimensions(
        resolutionPresetWire(out.video.resolution), display);
    out.effectiveWidth = dims.width;
    out.effectiveHeight = dims.height;
    const int displayHz = display.refreshHz > 0
                              ? std::clamp(display.refreshHz, 30, 360)
                              : std::clamp((display.refreshRateX100 + 50) / 100, 30, 360);
    out.effectiveFps =
        out.video.refreshHz > 0 ? std::clamp(out.video.refreshHz, 30, 240) : displayHz;
    if (out.video.hdr == HdrPreference::Sdr) {
        out.effectiveHdr10 = false;
    } else if (out.video.hdr == HdrPreference::Hdr10) {
        out.effectiveHdr10 = hostCaps.supportsHdr;
    } else {
        out.effectiveHdr10 = display.hdrActive && hostCaps.supportsHdr;
    }
    const int targetCh = out.audio.audioChannels > 0
                             ? out.audio.audioChannels
                             : dish::screen::clampAudioChannelCount(display.audioChannels);
    out.effectiveAudioChannels = dish::screen::clampAudioChannelCount(
        std::min(targetCh, std::max(hostCaps.maxAudioChannels, 2)));
    out.hasLiveVideoOverrides = !c.liveVideo.isEmpty();
    out.hasLiveAudioOverrides = !c.liveAudio.isEmpty();
    return out;
}

// Bridge helpers to/from StreamSettingsOverrides for StreamQuickSettingsStore
// persistence compatibility without breaking stored user INI keys.
inline VideoSettingsOverride
videoOverrideFromLegacy(const dish::screen::StreamSettingsOverrides& o) noexcept {
    VideoSettingsOverride v{};
    if (o.resolution.has_value()) { v.resolution = parseResolutionPreset(*o.resolution); }
    if (o.refreshRateHz.has_value()) { v.refreshHz = *o.refreshRateHz; }
    if (o.hdr.has_value()) { v.hdr = parseHdrPreference(*o.hdr); }
    if (o.maxBitrateKbps.has_value()) { v.maxBitrateKbps = *o.maxBitrateKbps; }
    if (o.pacingMode.has_value() && *o.pacingMode != "auto") {
        v.pacing = parseFramePacingMode(*o.pacingMode);
    }
    if (o.codec.has_value()) { v.codec = parseCodecPreference(*o.codec); }
    if (o.chroma.has_value() && *o.chroma != "auto") {
        v.chroma = parseChromaSubsampling(*o.chroma);
    }
    if (o.displayStrategy.has_value()) {
        v.displayStrategy = parseDisplayStrategy(*o.displayStrategy);
    }
    if (o.sessionMode.has_value()) { v.sessionMode = parseSessionMode(*o.sessionMode); }
    return v;
}

inline AudioSettingsOverride
audioOverrideFromLegacy(const dish::screen::StreamSettingsOverrides& o) noexcept {
    AudioSettingsOverride a{};
    if (o.audioChannels.has_value()) { a.audioChannels = *o.audioChannels; }
    if (o.soundStrategy.has_value()) { a.soundStrategy = parseSoundStrategy(*o.soundStrategy); }
    return a;
}

inline dish::screen::StreamSettingsOverrides mergeDomainsToLegacy(const VideoSettingsOverride& v,
                                                                  const AudioSettingsOverride& a) {
    dish::screen::StreamSettingsOverrides out{};
    if (v.resolution.has_value()) {
        out.resolution = std::string(resolutionPresetWire(*v.resolution));
    }
    if (v.refreshHz.has_value()) { out.refreshRateHz = *v.refreshHz; }
    if (v.hdr.has_value()) { out.hdr = std::string(hdrPreferenceWire(*v.hdr)); }
    if (v.maxBitrateKbps.has_value()) { out.maxBitrateKbps = *v.maxBitrateKbps; }
    if (v.pacing.has_value()) { out.pacingMode = std::string(framePacingModeWire(*v.pacing)); }
    if (v.codec.has_value()) { out.codec = std::string(codecPreferenceWire(*v.codec)); }
    if (v.chroma.has_value()) { out.chroma = std::string(chromaSubsamplingWire(*v.chroma)); }
    if (v.displayStrategy.has_value()) {
        out.displayStrategy = std::string(displayStrategyWire(*v.displayStrategy));
    }
    if (v.sessionMode.has_value()) {
        out.sessionMode = std::string(sessionModeWire(*v.sessionMode));
    }
    if (a.audioChannels.has_value()) { out.audioChannels = *a.audioChannels; }
    if (a.soundStrategy.has_value()) {
        out.soundStrategy = std::string(soundStrategyWire(*a.soundStrategy));
    }
    return out;
}

} // namespace dish::reducer
