// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure typed C++20 view DTOs for dish_composer screen, multi-stream, media
// pipeline, and stream-settings controllers. Contains ZERO QVariant/QVariantMap
// and ZERO user-facing localized copy (projections live strictly in src/qml/*Maps).

#pragma once

#include "Models/Models.h"
#include "Models/ScreenModels.h"
#include "core/reducer/MultiStreamSessionReducer.h"
#include "core/screen/ScreenDecisions.h"
#include "core/screen/ScreenTelemetry.h"
#include "core/screen/StreamQuickSettings.h"

#include <QList>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <optional>
#include <vector>

namespace dish::composer {

struct PcScreenView {
    QString pcId;
    bool visibleInSession = false;
    bool hasLiveState = false;
    models::ScreenStateDto liveState;
    QList<models::ScreenAppDto> rememberedApps;
    std::optional<QString> pendingAppId;
    std::optional<dish::screen::EndReason> localPictureEnding;
    bool closingApp = false;
    QString closingAppId;
    bool appStillRunning = false;
    QString stillRunningAppId;
    QString stillRunningAppName;
    bool holdsViewer = false;
    QList<models::CastTargetDto> castTargets;
    bool castTargetsSearching = false;
    QString tvOverlayMode = QStringLiteral("intro");
};

struct PlayWindowView {
    bool open = false;
    QString pcId;
    QString appId;
    QString appKind;
    QString appName;
    bool appStarting = false;
    bool hasFirstFrame = false;
    bool viewerStalled = false;
    bool cannotCapture = false;
    bool closingApp = false;
    bool stillRunningTransient = false;
    bool appStillRunning = false;
    QString stillRunningAppId;
    QString stillRunningAppName;
    bool soundFailedTransient = false;
    bool soundOffTransient = false;
    bool applyingSettings = false;
    bool switchingSettings = false;
    QString reconfigureNotice;
    bool mutedLocally = false;
    bool userLocalSoundMuted = false;
    bool audioReceiving = false;
    bool soundPlaying = false;
    int soundChannels = 0;
    int soundCapturedChannels = 0;
    int soundBitrateKbps = 0;
    QString soundStrategyActive;
    bool soundStrategyLockedByHost = false;
    bool soundRecovering = false;
    QString soundOutputDeviceName;
    int soundOutputDeviceChannels = 0;
    QString v8AudioRoute;
    QString v8AudioSource;
    double hostSoundPeriodMs = 0.0;
    int soundWaitingFrames = 0;
    int soundWantedFrames = 0;
    int soundEnginePeriodFrames = 0;
    bool soundUsedAudioClient3 = false;
    int soundUnderruns = 0;
    QString audioPlace;
    QString audioCastName;
    dish::screen::PlaceKind audioOn = dish::screen::PlaceKind::None;
    dish::screen::AudioRoute audioRoute = dish::screen::AudioRoute::None;
    bool hostSoundSupported = true;
    int videoWidth = 0;
    int videoHeight = 0;
    int videoFps = 0;
    QString codec;
    QString captureStrategy;
    std::uint64_t latencyUs = dish::screen::kUnknownUs;
    std::uint64_t roundTripUs = dish::screen::kUnknownUs;
    std::uint64_t decodeUs = dish::screen::kUnknownUs;
    std::uint64_t bitsPerSecond = 0U;
    bool hasLossSample = false;
    double lossPercent = 0.0;
    bool hdrActive = false;
    bool multiStream = false;
    QString myRole;
    QString myStreamId;
    QString myInputPolicy;
    int activeViewerCount = 1;
};

struct AutoBindResult {
    QStringList slotIds;
    QStringList slotNames;
    QList<models::BuiltInPadKind> slotBuiltInKinds;
};

struct CastTargetView {
    QString id;
    QString kind;
    QString name;
    QString model;
    bool nativeDish = false;
    bool online = true;
    QString capabilityTier;
};

struct VirtualDisplayDriverView {
    bool installed = false;
    QString version;
    QString bundledVersion;
    QString versionState = QStringLiteral("notInstalled");
    bool ready = false;
};

struct MultiStreamDisplayView {
    QString id;
    QString label;
    int width = 0;
    int height = 0;
    int refreshHz = 0;
    bool hdr10 = false;
    bool primary = false;
    bool isVirtual = false;
    int attachCount = 0;
    QString ownerDeviceId;
    QString ownerStreamId;
};

struct MultiStreamSessionView {
    QString displayId;
    QString displayLabel;
    QString displayKind;
    QString activeAppId;
    QString activeAppName;
    QString activeAppState;
    int viewerCount = 0;
    bool joinable = false;
    bool isOwn = false;
    bool hasAudio = false;
    bool includesCast = false;
    QString castTargetName;
};

struct MultiStreamStreamView {
    QString streamId;
    QString deviceId;
    QString deviceName;
    QString role;
    QString displayId;
    QString displayLabel;
    bool isVirtualDisplay = false;
    QString inputPolicy;
    QString audioRoute;
    bool isSelf = false;
    QString appId;
    QString appName;
};

struct MultiStreamRosterView {
    QString deviceId;
    QString deviceName;
    QString role;
    QString streamId;
    QString inputPolicy;
    bool inputPaused = false;
    bool isSelf = false;
    int controllersBound = 0;
};

struct MultiStreamInfoView {
    bool supported = false;
    int activeStreams = 0;
    int activeViewerCount = 0;
    dish::reducer::StreamCtaKind primaryCta = dish::reducer::StreamCtaKind::Play;
    dish::reducer::StreamCtaKind secondaryCta = dish::reducer::StreamCtaKind::None;
    bool showBareStopButton = true;
    int maxStreams = 1;
    int maxVirtualDisplays = 0;
    int activeVirtualDisplays = 0;
    bool supportsVirtualDisplays = false;
    bool canCreateVirtualDisplay = false;
    bool hasUnusedPhysicalDisplay = false;
    bool canStartSeparateScreen = false;
    QString virtualDisplayUnavailableReason;
    QString separateScreenReason;
    VirtualDisplayDriverView virtualDisplayDriver;
    // Least-privilege default: never fabricate "admin" when unknown.
    QString myRole = QStringLiteral("guest");
    QString myStreamId;
    QString myInputPolicy = QStringLiteral("interactive");
    std::vector<MultiStreamDisplayView> displays;
    std::vector<MultiStreamSessionView> sessions;
    std::vector<MultiStreamStreamView> streams;
    std::vector<MultiStreamRosterView> roster;
    bool hasOtherActiveViewer = false;
    QString otherActiveViewerName;
    QString otherActiveStreamId;
    QString otherActiveDisplayId;
};

struct StreamSettingsTierSnapshot {
    dish::screen::ResolvedStreamSettings resolved{};
    dish::screen::HostStreamCapabilities hostCaps{};
    dish::screen::StreamSettingsOverrides overrides{};
    std::optional<dish::screen::ResolvedStreamSettings> inherited;
    bool hasOverrides = false;
    bool hasVideoOverrides = false;
    bool hasAudioOverrides = false;
    bool isAllAuto = false;
    bool isMoonlight = false;
    QString autoDisplaySummary;
};

struct MoonlightMediaCountersView {
    bool valid = false;
    std::uint64_t decodeUs = 0ULL;
    std::uint64_t bitsPerSecond = 0ULL;
    int shownPerSecond = 0;
};

enum class ScreenWritePurpose : std::uint8_t {
    Generic,
    PlayApp,
    ShowHere,
    ShowOnCast,
    StopPicture,
    SoundToggle,
    ApplyQuickSettings,
    ReconcileOrphan,
    SwitchAway,
};

struct ScreenPcEntry {
    bool visibleInSession = false;
    std::uint64_t lastSessionRevision = 0U;
    std::optional<models::ScreenStateDto> liveState;
    QList<models::ScreenAppDto> rememberedApps;
    std::optional<QString> pendingAppId;
    std::optional<dish::screen::EndReason> localPictureEnding;
    std::int64_t localEndingSetMs = 0;
    std::uint32_t lastSeenSoundEndedEpoch = 0U;
    bool closingApp = false;
    QString closingAppId;
    std::int64_t closingStartedMs = 0;
    QString stillRunningAppId;
    QString stillRunningAppName;
    bool fetchInFlight = false;
    bool fetchQueued = false;
    int writesInFlight = 0;
    bool orphanCleanupSent = false;
};

} // namespace dish::composer
