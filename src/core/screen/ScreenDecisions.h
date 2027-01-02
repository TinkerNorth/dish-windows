// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt-free Protocol 6 play-card status, actions, sound-ending messages,
// sparse delta POST /api/screen builder, unknown-enum degradation, and 10-minute
// still-picture keep-awake policy — matching every row of
// dish-design/docs/states/play-states.md and satellite/docs/contract.md.

#pragma once

#include "core/screen/ScreenWire.h"
#include "core/screen/StreamClock.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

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
    NotPaired,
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

// ── Derived play card view (A1..A34) ────────────────────────────────────────

enum class CardStatus : std::uint8_t {
    StoppedResponding,
    NotConnected,
    Connecting,
    PcBusy,
    PcConnectionLost,
    Offline,
    NotPaired,
    NeedsPairing,
    IdentityChanged,
    UpdateSatellite,
    UpdateDish,
    ScreenOffOnPc,
    ScreenNotSupported,
    ScreenNotAvailable,
    NeedsSatelliteForScreen,
    Starting,
    ShowingHere,
    OnCastTarget,
    OnAnotherDevice,
    CouldNotStart,
    CouldNotShowScreen,
    CastTargetGone,
    StreamConnectionLost,
    AdminStopped,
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
    Pair,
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
    SoundWithScreen,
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

// ── D-96 Desktop Play overlay, status banner, telemetry HUD & Escape rules ──

inline constexpr std::int64_t kPlayPillAutoHideMs = 4'000;
inline constexpr std::int64_t kPlayPillTransientMs = 3'000;
inline constexpr std::int64_t kCloseAppStillRunningTimeoutMs = 8'000;

enum class PlayPillStatus : std::uint8_t {
    Idle,
    Starting,
    StoppedResponding,
    ScreenNotAvailable,
    Closing,
    StillRunning,
    CouldNotPlaySound,
    SoundOff,
};

struct PlayPillInput {
    bool appStarting = false;
    bool hasFirstFrame = false;
    bool viewerStalled = false;
    bool cannotCapture = false;
    bool closingApp = false;
    bool stillRunningTransient = false;
    bool soundFailedTransient = false;
    bool soundOffTransient = false;
    bool overlayOpen = false;
    bool menuOpen = false;
    bool confirmOpen = false;
    bool hovered = false;
    bool focused = false;
    bool screenReaderActive = false;
    std::int64_t lastActivityMs = 0;
    std::int64_t nowMs = 0;
    std::int64_t autoHideMs = kPlayPillAutoHideMs;
};

struct PlayPillDecision {
    PlayPillStatus status = PlayPillStatus::Idle;
    CardMark mark = CardMark::Dot;
    CardTone tone = CardTone::Muted;
    bool visible = false;
    bool hideCursorInFullscreen = false;
};

PlayPillDecision derivePlayPill(const PlayPillInput& input) noexcept;

enum class PillSoundAction : std::uint8_t {
    None,
    Mute,
    Unmute,
    SoundWithScreen,
    SoundHere,
    SoundNotSupported,
};

struct PlayPillMenuDecision {
    PillSoundAction soundAction = PillSoundAction::None;
    bool showPictureFigures = true;
    bool isFullScreen = false;
    bool showCloseApp = false;
    bool showStop = true;
};

PlayPillMenuDecision derivePlayPillMenu(AudioRoute audioRoute, PlaceKind audioOn,
                                        bool hostSoundSupported, bool isFullScreen,
                                        std::string_view currentAppId,
                                        std::string_view currentAppKind,
                                        bool mutedLocally = false) noexcept;

enum class PlayEscapeAction : std::uint8_t {
    CloseDialog,
    DismissOverlay,
    ExitFullScreen,
    SummonOverlay,
};

PlayEscapeAction resolvePlayEscape(bool confirmOpen, bool overlayOpen, bool isFullScreen) noexcept;

enum class TelemetryAudioState : std::uint8_t {
    On,
    Off,
    Elsewhere,
    NoSound,
};

struct TelemetryHudInput {
    int width = 0;
    int height = 0;
    int fps = 0;
    std::string codec;
    std::string captureStrategy;
    std::uint64_t latencyUs = kUnknownUs;
    std::uint64_t roundTripUs = kUnknownUs;
    std::uint64_t decodeUs = kUnknownUs;
    std::uint64_t bitsPerSecond = 0U;
    bool hasLossSample = false;
    double lossPercent = 0.0;
    TelemetryAudioState audio = TelemetryAudioState::NoSound;
};

struct TelemetryHudLines {
    std::string resolutionFps;
    std::string codecStrategy;
    std::string latency;
    std::string bitrateLossAudio;
};

TelemetryHudLines formatTelemetryHud(const TelemetryHudInput& input);

// ── PC Detail Screen and sound section derivation (D-91) ────────────────────

enum class ScreenSectionState : std::uint8_t {
    Allowed,
    ScreenOffOnPc,
    ScreenNotSupported,
    ScreenNotAvailable,
    NeedsSatelliteForScreen,
    NotAvailable,
};

struct ScreenSectionDecision {
    ScreenSectionState state = ScreenSectionState::NotAvailable;
    bool showFullControls = false;
    bool showRememberedApps = false;
    bool showPendingStart = false;
    bool showStatusUnderAllowed = false;
};

ScreenSectionDecision deriveScreenSection(PcLinkStatus link, const ScreenGrantInput& grant,
                                          bool hasRememberedApps, bool pendingTilePress,
                                          CardStatus cardStatus) noexcept;

// ── D-91 Auto-bind connected unbound physical controllers on play ───────────

struct AutoBindCandidate {
    std::string slotId;
    bool connected = false;
    bool bindable = false;
    bool bound = false;
    bool waitingForController = false;
};

std::vector<std::string> selectAutoBindSlots(const std::vector<AutoBindCandidate>& candidates);

constexpr bool shouldShowAutoBindToast(bool pictureOpensHere,
                                       std::size_t newlyBoundCount) noexcept {
    return !pictureOpensHere && newlyBoundCount > 0U;
}

// ── Tabular Picture figures formatting ("1920 × 1080 · 60 fps · 14 ms") ────

std::string formatPictureFigures(int width, int height, int fps, std::uint64_t latencyUs);

// ── D-95 Host pipeline read-only summary (Connection Detail › Screen and sound) ─

enum class PipelineDisplayKind : std::uint8_t { Unknown, VirtualDisplay, PhysicalMonitor };
enum class PipelineDynamicRange : std::uint8_t { Unknown, Sdr, Hdr10 };
enum class PipelineSoundKind : std::uint8_t { Unknown, VirtualSound, SharedSpeakers };

struct HostPipelineInput {
    // Live stream overrides from GET /api/screen (take precedence when set).
    std::string streamDisplayMode;
    std::string streamStrategyActive;
    std::string streamHdr;
    std::string streamSoundStrategy;
    std::optional<bool> streamSoftwareEncoder;

    // Host capabilities from GET /api/server/capabilities (host.screen / host.sound).
    std::string capsDisplayStrategyActive;
    std::string capsDisplayStrategyConfigured;
    std::string capsHdrMode;
    bool capsHdr10Supported = false;
    std::optional<bool> capsHdrActive;
    std::string capsSoundStrategyActive;
    std::string capsSoundStrategyConfigured;
    bool capsHostSoundSupported = true;
    bool capsSoftwareEncoder = false;
    bool hasHostMetadata = false;
};

struct HostPipelineDecision {
    bool visible = false;
    PipelineDisplayKind displayKind = PipelineDisplayKind::Unknown;
    PipelineDynamicRange dynamicRange = PipelineDynamicRange::Unknown;
    PipelineSoundKind soundKind = PipelineSoundKind::Unknown;
    bool softwareEncoder = false;

    bool operator==(const HostPipelineDecision&) const = default;
};

struct HostPipelineLabels {
    std::string_view virtualDisplay = "Virtual display";
    std::string_view physicalMonitor = "Physical monitor";
    std::string_view hdr10 = "HDR10";
    std::string_view sdr = "SDR";
    std::string_view virtualSound = "Virtual sound";
    std::string_view sharedSpeakers = "Shared speakers";
};

HostPipelineDecision deriveHostPipeline(const HostPipelineInput& input) noexcept;

std::string formatHostPipelineSummary(const HostPipelineDecision& decision,
                                      const HostPipelineLabels& labels = {});

} // namespace dish::screen
