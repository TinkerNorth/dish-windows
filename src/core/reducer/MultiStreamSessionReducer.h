// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt-free MultiStreamSessionReducer (D-112, arch/04 §3.1, ERR-WIRE-06..13):
// Single source of truth for Protocol v6/v8 multi-stream session lifecycle,
// HTTP 201 viewer immunity against stale legacy GET /api/screen, Sound-Alone
// integrity, privacy-safe other-viewer detection, exact UPPER_SNAKE error
// handling, least-privilege CallerRole::Guest default, and unified D-112 CTAs.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dish::reducer {

inline constexpr std::int64_t kV8GetGraceMs = 5'000;

enum class MultiStreamPhase : std::uint8_t {
    Idle = 0U,
    PendingStart = 1U,
    LiveElsewhere = 2U,
    LiveHere = 3U,
    SoundAlone = 4U,
    Casting = 5U,
    AwaitingRestart = 6U,
    Stopping = 7U,
};

// Least-privilege default: NEVER default missing role to Admin (MS-WIN-04).
enum class CallerRole : std::uint8_t {
    Guest = 0U,
    Admin = 1U,
};

inline constexpr CallerRole parseCallerRole(std::string_view wire) noexcept {
    return wire == "admin" ? CallerRole::Admin : CallerRole::Guest;
}

inline constexpr std::string_view callerRoleName(CallerRole role) noexcept {
    return role == CallerRole::Admin ? "admin" : "guest";
}

enum class StreamCtaKind : std::uint8_t {
    None = 0U,
    Play = 1U,
    JoinStream = 2U,
    StartNewScreen = 3U,
    ReturnToStream = 4U,
    LeaveStream = 5U,
    OpenRemote = 6U,
    PullHere = 7U,
    StopCasting = 8U,
};

enum class LegacyVideoOn : std::uint8_t {
    None = 0U,
    Self = 1U,
    Other = 2U,
    Cast = 3U,
};

enum class ViewerReconcileAction : std::uint8_t {
    Keep = 0U,
    Open = 1U,
    Stop = 2U,
};

enum class LeaveStreamKind : std::uint8_t {
    None = 0U,
    DeleteV8KeepApp = 1U, // DELETE /api/screen/streams/:id?stopApp=false
    PatchV8SoundAlone =
        2U, // PATCH { displaySource: { mode: "none" }, audio: { route: "device_only" } }
    LegacyStopPicture = 3U,
};

struct ActiveV8Stream {
    std::string streamId;
    std::uint32_t mediaStreamId = 0U;
    std::string displayId;
    bool hasVideo = false;
    bool hasAudio = false;
    std::string audioRoute;
    std::string inputPolicy;
    std::int64_t createdAtMs = 0;

    bool operator==(const ActiveV8Stream&) const = default;
};

struct VirtualDisplayDriverState {
    bool installed = false;
    std::string id;
    std::string version;
    std::string bundledVersion;
    // 6-state superset (ERR-WIRE-10):
    // "current"|"outdated"|"newer"|"notInstalled"|"unhealthy"|"unknown"
    std::string versionState;
    bool inDriverEncode = false;
    int maxRefreshHz = 0;
    int maxDisplays = 0;

    bool operator==(const VirtualDisplayDriverState&) const = default;
};

// Both "current" and "newer" count as ready (ERR-WIRE-10).
inline bool isVirtualDisplayDriverReady(const VirtualDisplayDriverState& vdd) noexcept {
    return vdd.installed && (vdd.versionState == "current" || vdd.versionState == "newer");
}

struct DisplaySessionSummary {
    std::string displayId;
    std::string displayLabel;
    std::string displayKind; // "physical" | "virtual"
    std::string activeAppId;
    std::string activeAppName;
    std::string activeAppState;
    std::uint32_t viewerCount = 0U;
    bool joinable = false;
    bool isOwn = false;
    bool hasAudio = false;
    bool includesCast = false;
    std::string castTargetName;

    bool operator==(const DisplaySessionSummary&) const = default;
};

struct DisplayInventoryEntry {
    std::string displayId;
    std::string label;
    std::string kind; // "physical" | "virtual"
    int width = 0;
    int height = 0;
    int refreshHz = 0;
    bool hdr = false;
    int attachCount = 0;
    bool isPrimary = false;

    bool operator==(const DisplayInventoryEntry&) const = default;
};

struct MultiStreamPcState {
    bool speaksV8 = false;
    bool screenGranted = false;
    MultiStreamPhase phase = MultiStreamPhase::Idle;
    CallerRole callerRole = CallerRole::Guest;
    LegacyVideoOn legacyVideoOn = LegacyVideoOn::None;
    std::optional<ActiveV8Stream> ownStream;
    std::uint32_t maxStreams = 1U;
    std::uint32_t maxVirtualDisplays = 0U;
    std::uint32_t activeVirtualDisplays = 0U;
    std::uint32_t activeStreamCount = 0U;
    std::uint32_t activeViewerCount = 0U;
    std::uint32_t activeVideoStreams = 0U;
    std::uint32_t otherActiveVideoStreams = 0U;
    bool canJoinActiveStream = false;
    bool canCreateVirtualDisplay = false;
    bool hasUnusedPhysicalDisplay = false;
    bool canStartSeparateScreen = false;
    // Strictly snake_case (ERR-WIRE-06): "" | "driver_not_installed" | "driver_outdated" |
    // "driver_unhealthy" | "limit_reached" | "os_unsupported" | "single_display_only"
    std::string separateScreenReason;
    std::string virtualDisplayUnavailableReason;
    bool panicMutedGuests = false;
    VirtualDisplayDriverState vdd{};
    std::vector<DisplaySessionSummary> sessions;
    std::vector<DisplayInventoryEntry> displays;

    bool operator==(const MultiStreamPcState&) const = default;
};

// Law MS-3 (Privacy-safe other-viewer discovery, MS-WIN-02):
// Works identically even when streams[] is privacy-empty (D-66).
inline bool hasOtherActiveViewer(const MultiStreamPcState& state) noexcept {
    if (state.otherActiveVideoStreams > 0U) { return true; }
    if (state.legacyVideoOn == LegacyVideoOn::Other) { return true; }
    const int ownVideoCount = (state.ownStream.has_value() && state.ownStream->hasVideo) ? 1 : 0;
    int totalAttached = 0;
    for (const auto& d : state.displays) { totalAttached += d.attachCount; }
    if (totalAttached > ownVideoCount) { return true; }
    for (const auto& s : state.sessions) {
        if (!s.isOwn && s.viewerCount > 0U) { return true; }
    }
    return false;
}

// Law MS-4 (Exact v8 REST error semantics, ERR-WIRE-08):
// ONLY HTTP 403 + "SCREEN_NOT_GRANTED" revokes screenGranted. Bare 403 or
// "TAKEOVER_REQUIRES_ADMIN" / "FORBIDDEN" MUST NOT revoke screenGranted!
inline constexpr bool shouldRevokeScreenGrantForRestError(int httpStatus,
                                                          std::string_view errorCode) noexcept {
    return httpStatus == 403 && errorCode == "SCREEN_NOT_GRANTED";
}

// Law MS-1 (HTTP 201 Immunity, MS-WIN-01):
// A follow-up legacy GET /api/screen with video.on == "none" MUST NOT tear down
// an active v8 stream created via POST /api/screen/streams 201 while it is still
// present in multiStream OR within the post-201 grace window.
inline ViewerReconcileAction reconcileViewerOnLegacyState(const MultiStreamPcState& state,
                                                          LegacyVideoOn legacyVideoOn,
                                                          bool legacyHasStream,
                                                          bool ownStreamListedInMultiStream,
                                                          std::int64_t nowMs) noexcept {
    if (state.ownStream.has_value()) {
        if (ownStreamListedInMultiStream) { return ViewerReconcileAction::Keep; }
        if (state.ownStream->createdAtMs > 0 && nowMs >= state.ownStream->createdAtMs &&
            (nowMs - state.ownStream->createdAtMs) < kV8GetGraceMs) {
            return ViewerReconcileAction::Keep;
        }
    }
    if (legacyVideoOn == LegacyVideoOn::Self && legacyHasStream) {
        return ViewerReconcileAction::Open;
    }
    if (state.phase == MultiStreamPhase::SoundAlone && state.ownStream.has_value() &&
        state.ownStream->hasAudio) {
        return ViewerReconcileAction::Keep;
    }
    return ViewerReconcileAction::Stop;
}

// Law MS-2 (Sound-Alone Integrity, AUD-11 / DESK-EDGE-13):
// Never emit `"video": "self"` when the active stream has no video lane.
inline constexpr bool shouldIncludeVideoOnLivePatch(const MultiStreamPcState& state) noexcept {
    if (state.phase == MultiStreamPhase::SoundAlone) { return false; }
    if (state.ownStream.has_value()) { return state.ownStream->hasVideo; }
    return state.phase == MultiStreamPhase::LiveHere;
}

// Law MS-5 (Unified D-112 CTA derivation across Home, PC Detail, Library & Inspector).
struct MultiStreamCtaProjection {
    StreamCtaKind primary = StreamCtaKind::Play;
    StreamCtaKind secondary = StreamCtaKind::None;
    bool showBareStopButton = false;
    bool closeAppConfirmsViewerCount = false;
    std::uint32_t confirmViewerCount = 0U;

    constexpr bool operator==(const MultiStreamCtaProjection&) const = default;
};

inline MultiStreamCtaProjection derivePlayCta(const MultiStreamPcState& state,
                                              bool isMoonlight = false) noexcept {
    MultiStreamCtaProjection out{};
    out.confirmViewerCount = state.activeViewerCount;
    out.closeAppConfirmsViewerCount = state.activeViewerCount > 1U;

    if (isMoonlight) {
        out.primary = state.phase == MultiStreamPhase::LiveHere ? StreamCtaKind::ReturnToStream
                                                                : StreamCtaKind::Play;
        out.secondary = state.phase == MultiStreamPhase::LiveHere ? StreamCtaKind::LeaveStream
                                                                  : StreamCtaKind::None;
        return out;
    }

    if (state.phase == MultiStreamPhase::Casting) {
        out.primary = StreamCtaKind::OpenRemote;
        out.secondary = state.speaksV8 && state.canJoinActiveStream ? StreamCtaKind::JoinStream
                                                                    : StreamCtaKind::PullHere;
        out.showBareStopButton = false;
        return out;
    }

    if (state.phase == MultiStreamPhase::LiveHere ||
        (state.ownStream.has_value() && state.ownStream->hasVideo)) {
        out.primary = StreamCtaKind::ReturnToStream;
        out.secondary = StreamCtaKind::LeaveStream;
        out.showBareStopButton = false;
        return out;
    }

    if (hasOtherActiveViewer(state) || state.phase == MultiStreamPhase::LiveElsewhere) {
        out.primary = StreamCtaKind::JoinStream;
        out.secondary =
            state.canStartSeparateScreen ? StreamCtaKind::StartNewScreen : StreamCtaKind::None;
        out.showBareStopButton = false;
        return out;
    }

    out.primary = StreamCtaKind::Play;
    out.secondary = StreamCtaKind::None;
    return out;
}

// Non-destructive Leave / Quit action (MS-WIN-05):
// Always preserves remote app (`stopApp=false`) and transitions to Sound-Alone
// via PATCH when keepSoundAlone is requested on v8.
inline constexpr LeaveStreamKind leaveStreamAction(const MultiStreamPcState& state,
                                                   bool keepSoundAlone) noexcept {
    if (!state.ownStream.has_value()) {
        return state.phase == MultiStreamPhase::LiveHere ? LeaveStreamKind::LegacyStopPicture
                                                         : LeaveStreamKind::None;
    }
    if (keepSoundAlone && state.ownStream->hasAudio) { return LeaveStreamKind::PatchV8SoundAlone; }
    return LeaveStreamKind::DeleteV8KeepApp;
}

// Finds an active display ID suitable for Join (`attachCount > 0` or first session displayId).
inline std::string findJoinableDisplayId(const MultiStreamPcState& state) {
    for (const auto& s : state.sessions) {
        if (s.joinable && !s.displayId.empty()) { return s.displayId; }
    }
    for (const auto& d : state.displays) {
        if (d.attachCount > 0 && !d.displayId.empty()) { return d.displayId; }
    }
    return {};
}

// Finds an unused secondary physical display (`kind == "physical" && attachCount == 0`).
inline std::string findUnusedPhysicalDisplayId(const MultiStreamPcState& state) {
    for (const auto& d : state.displays) {
        if (d.kind == "physical" && d.attachCount == 0 && !d.displayId.empty()) {
            return d.displayId;
        }
    }
    return {};
}

inline MultiStreamPcState applyHttp201StreamCreated(MultiStreamPcState state,
                                                    ActiveV8Stream created) {
    const bool hasVideo = created.hasVideo;
    const bool hasAudio = created.hasAudio;
    state.ownStream = std::move(created);
    if (hasVideo) {
        state.phase = MultiStreamPhase::LiveHere;
    } else if (hasAudio) {
        state.phase = MultiStreamPhase::SoundAlone;
    }
    return state;
}

} // namespace dish::reducer
