// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt-free Protocol 6 play-card status, actions, sound-ending messages,
// sparse delta POST /api/screen builder, unknown-enum degradation, and 10-minute
// still-picture keep-awake policy — matching every row of
// dish-design/docs/states/play-states.md and satellite/docs/contract.md.

#pragma once

#include "core/screen/ScreenWire.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace dish::screen {

// ── Wire enum parsers with contract-specified unknown degradation ────────────

enum class PlaceKind : std::uint8_t { None, Self, Other, Cast };
enum class AudioRoute : std::uint8_t { Unknown, Picture, Device, None };
enum class EndedWhat : std::uint8_t { Unknown, Picture, Sound };
enum class SentBy : std::uint8_t { Other, Self };
enum class AppRunState : std::uint8_t { None, Starting, Running };

PlaceKind parsePlaceKind(std::string_view wire) noexcept;
AudioRoute parseAudioRoute(std::string_view wire) noexcept;
EndedWhat parseEndedWhat(std::string_view wire) noexcept;
SentBy parseSentBy(std::string_view wire) noexcept;
AppRunState parseAppRunState(std::string_view wire) noexcept;

// ── PC connection + screen grant inputs ─────────────────────────────────────

enum class PcLinkStatus : std::uint8_t {
    Connected,
    Faltering,
    NotConnected, // paired and idle / session ended
    Connecting,
    PcBusy,
    ConnectionLost,
    Offline,
    NeedsPairing,
    IdentityChanged,
    UpdateSatellite,
    UpdateDish,
};

struct ScreenGrantInput {
    bool protocolSpeaksScreen = true; // false if pre-v6 or host.screen absent
    bool hostScreenSupported = true;
    bool hostSoundSupported = true;
    bool grantAsked = false;
    bool granted = false;
    std::string denyReason; // disabledByHost | notSupported | backendUnavailable | ...
};

struct ScreenStateInput {
    AppRunState currentAppState = AppRunState::None;
    std::string currentAppId;
    PlaceKind videoOn = PlaceKind::None;
    std::string castTargetName;
    SentBy castSentBy = SentBy::Other;
    PlaceKind audioOn = PlaceKind::None;
    AudioRoute audioRoute = AudioRoute::Picture;
    // True when this process holds the live media viewer for the stream offered
    // in state (viewerTag matches ours); false for an orphaned "self" left by a
    // previous process/restart.
    bool holdsViewer = false;
    // Server-reported `ended` block, if any.
    bool hasEnded = false;
    EndedWhat endedWhat = EndedWhat::Unknown;
    EndReason endedReason = EndReason::None;
    // Client-local picture failure (e.g. 404 unknownApp, 422 nothingPlayable,
    // or local decoder error), cleared on next play or after 10 minutes.
    std::optional<EndReason> localPictureEnding;
};

// ── Derived play card view (A1..A33) ────────────────────────────────────────

enum class CardStatus : std::uint8_t {
    StoppedResponding,
    NotConnected,
    Connecting,
    PcBusy,
    PcConnectionLost,
    Offline,
    NeedsPairing,
    IdentityChanged,
    UpdateSatellite,
    UpdateDish,
    ScreenOffOnPc,
    ScreenNotSupported,
    ScreenNotAvailable,
    NeedsSatelliteForScreen,
    Starting,
    OnCastTarget,
    OnAnotherDevice,
    CouldNotStart,
    CouldNotShowScreen,
    StreamConnectionLost,
    Stopped,
    AppClosed,
    Ready,
};

enum class CardMark : std::uint8_t { Triangle, Ring, Spinner, Dot, Cross };

enum class CardTone : std::uint8_t { Muted, Primary, Success, Warning, Error };

enum class CardFix : std::uint8_t {
    None,
    TryAgain,
    ReconnectNow,
    PairAgain,
    PairAgainTonal,
    HowToUpdate,
    UpdateDish,
};

struct PlayCardDecision {
    CardStatus status = CardStatus::Ready;
    CardMark mark = CardMark::Ring;
    CardTone tone = CardTone::Primary;
    CardFix fix = CardFix::None;
    std::string castTargetName; // non-empty for OnCastTarget
    bool tilesEnabled = true;
    bool showSoundHere = false;
    bool soundHereOn = false;
    bool soundHereEnabled = false;
    bool soundNotSupported = false;
    bool soundOff = false; // struck speaker / "Sound off" while picture is elsewhere
    bool showStop = false;
    bool stopEnabled = false;
    bool pictureSelectedApp = false;
    bool orphanSelfNeedsCleanup = false;
};

PlayCardDecision derivePlayCard(PcLinkStatus link, const ScreenGrantInput& grant,
                                const ScreenStateInput& state, bool pendingTilePress,
                                bool isTv = false);

// ── Sound-ending messages (play-states.md §When a sound ends) ───────────────

enum class SoundEndingNotice : std::uint8_t {
    None,
    AnotherDeviceTookSound,
    CouldNotPlaySound,
    SoundConnectionLost,
    SoundStopped,
};

SoundEndingNotice soundEndingNoticeFor(EndedWhat what, EndReason reason,
                                       bool isTv = false) noexcept;

// ── Sparse delta POST /api/screen writes (play-states.md §From an act to the wire) ──

enum class UserAct : std::uint8_t {
    PlayAppTile,
    ShowHere,
    ShowOnCast,
    StopPicture,
    LeavePlaySurface,
    SoundHereOn,
    SoundHereOff,
    SoundOff,
    SystemStoppedSound,
    AnotherPcTookMedia,
    ReconcileOrphanedSelf,
};

struct ScreenWriteContext {
    bool hasCurrentApp = false;
    PlaceKind videoOn = PlaceKind::None;
    PlaceKind audioOn = PlaceKind::None;
    AudioRoute audioRoute = AudioRoute::Picture;
    bool holdsViewer = false;
    bool isTv = false;
    std::optional<std::uint32_t> activeStreamId;
};

struct ScreenDeltaWrite {
    std::optional<std::string> app;
    std::optional<std::string> video;
    std::optional<std::string> audio;
    bool needsViewer = false;
    std::optional<std::uint32_t> keep;

    bool empty() const noexcept {
        return !app.has_value() && !video.has_value() && !audio.has_value();
    }
};

// `targetId` is the app id for PlayAppTile, or the cast target id (e.g. "cast:8f3a")
// for ShowOnCast; ignored for other acts.
ScreenDeltaWrite writeForUserAct(UserAct act, const ScreenWriteContext& ctx,
                                 std::string_view targetId = {});

// ── Still-picture wake policy (10 min timeout; never for sound alone) ───────

inline constexpr std::uint64_t kStillPictureWakeTimeoutUs = 10ULL * 60ULL * 1'000'000ULL;

constexpr bool shouldHoldDisplayAwakeForScreen(bool showingPicture, std::uint64_t lastFrameShownUs,
                                               std::uint64_t nowUs) noexcept {
    if (!showingPicture) { return false; }
    if (nowUs <= lastFrameShownUs) { return true; }
    return (nowUs - lastFrameShownUs) < kStillPictureWakeTimeoutUs;
}

} // namespace dish::screen
