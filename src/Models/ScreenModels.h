// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Protocol 6/7/8 screen, sound, Cast target, and Multi-Stream REST DTOs.

#pragma once

#include "core/model/Protocol.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <optional>
#include <string_view>

namespace dish::models {

// Sized, so no terminator is assumed behind the string_view.
inline QLatin1StringView latin1(std::string_view sv) {
    return {sv.data(), static_cast<qsizetype>(sv.size())};
}

// ── Protocol 6: Screen, sound, and apps REST DTOs ───────────────────────────

struct ScreenAppArtVariantDto {
    bool available = false;
    QString etag;
    QString aspect;

    bool operator==(const ScreenAppArtVariantDto&) const = default;
    QJsonObject toJson() const;
    static ScreenAppArtVariantDto fromJson(const QJsonObject& obj);
};

struct ScreenAppArtDto {
    ScreenAppArtVariantDto cover;
    ScreenAppArtVariantDto hero;
    ScreenAppArtVariantDto logo;
    ScreenAppArtVariantDto icon;

    bool hasAny() const {
        return cover.available || hero.available || logo.available || icon.available;
    }

    bool operator==(const ScreenAppArtDto&) const = default;
    QJsonObject toJson() const;
    static ScreenAppArtDto fromJson(const QJsonObject& obj);
};

struct ScreenAppDto {
    QString id;
    QString kind;
    QString name;
    bool running = false;
    bool closing = false;
    QString closeState; // "" | "closing" | "stillRunning"
    // Protocol 7 additive library & artwork metadata (D-99 / D-104).
    QString source;   // "system" | "steam" | "playnite" | "heroic" | "lutris" | "custom"
    QString category; // "desktop" | "launcher" | "game"
    int steamAppId = 0;
    bool hasArt = false;
    QString artEtag;
    bool stillRunning = false;
    bool closable = true;
    QString sessionModeHint; // "game" | "desktop"
    QString sortTitle;
    bool installed = true;
    qint64 lastPlayedEpochSec = 0;
    int playtimeMinutes = 0;
    qint64 sizeOnDiskBytes = 0;
    int releaseYear = 0;
    QStringList genres;
    bool favorite = false;
    bool hidden = false;
    bool hdrSupported = false;
    ScreenAppArtDto art;

    bool operator==(const ScreenAppDto&) const = default;
    QJsonObject toJson() const;
    static ScreenAppDto fromJson(const QJsonObject& obj);
};

// GET /api/screen/library (D-104 offline rich game library).
struct ScreenLibraryDto {
    int schemaVersion = 1;
    bool scanning = false;
    QString etag;
    QList<ScreenAppDto> apps;
    int httpStatus = 0;
    bool reachable = false;
    bool notModified = false;

    static ScreenLibraryDto fromJson(const QJsonObject& obj);
};

struct CurrentAppDto {
    QString id;
    QString state; // "starting" | "running"

    bool operator==(const CurrentAppDto&) const = default;
    static CurrentAppDto fromJson(const QJsonObject& obj);
};

struct ScreenPlaceDto {
    QString on; // "none" | "self" | "other" | "cast"
    QString target;
    QString name;
    QString sentBy; // "self" | "other" (only beside "cast")

    bool operator==(const ScreenPlaceDto&) const = default;
    static ScreenPlaceDto fromJson(const QJsonObject& obj);
};

struct ScreenSoundDto {
    QString on;    // "none" | "self" | "other" | "cast"
    QString route; // "picture" | "device" | "none"

    bool operator==(const ScreenSoundDto&) const = default;
    static ScreenSoundDto fromJson(const QJsonObject& obj);
};

struct StreamVideoDto {
    QString codec; // "hevc" | "h264"
    int width = 0;
    int height = 0;
    int fps = 0;
    // Additive D-95 stream descriptor fields (empty/defaults on older Satellites).
    QString hdr;         // "sdr" | "hdr10"
    int bitDepth = 8;    // 8 | 10
    QString colorSpace;  // "bt709" | "bt2020pq"
    QString displayMode; // "virtual_driver_encode"|"virtual_capture"|"physical_mirror"
    int virtualRefreshHz = 0;
    bool cursorChannel = false;

    bool isHdr10() const {
        return hdr.compare(QLatin1String("hdr10"), Qt::CaseInsensitive) == 0 || bitDepth == 10 ||
               colorSpace.compare(QLatin1String("bt2020pq"), Qt::CaseInsensitive) == 0;
    }

    bool operator==(const StreamVideoDto&) const = default;
    static StreamVideoDto fromJson(const QJsonObject& obj);
};

struct StreamAudioDto {
    QString codec; // "opus"
    int channels = 2;
    int capturedChannels =
        0; // additive D-110: host speaker capture channels (0 = unknown/matching)
    int sampleRate = 48000;
    int frameUs = 5000;
    int bitrateKbps = 0;   // additive: Opus bitrate in kbps (0 when omitted)
    QString soundStrategy; // additive D-95: "virtual_sink" | "loopback_shared"
    bool recovering = false;
    bool soundStrategyLocked = false;

    bool operator==(const StreamAudioDto&) const = default;
    static StreamAudioDto fromJson(const QJsonObject& obj);
};

// D-95 additive live per-stage telemetry snapshot under GET /api/screen stream.telemetry.
struct StreamTelemetryDto {
    std::uint32_t captureUs = 0U;
    std::uint32_t encodeUs = 0U;
    std::uint32_t hostQueueUs = 0U;
    std::uint32_t networkRttUs = 0U;
    std::uint32_t clientDecodeUs = 0U;
    std::uint32_t clientPipelineUs = 0U;
    int fps = 0;
    std::uint64_t bitrateBps = 0ULL;
    std::uint64_t targetBitrateBps = 0ULL;
    std::optional<std::uint32_t> lossPerMillion;
    QString codec;
    QString hdr;
    QString displayMode;
    QString strategyActive;
    QString soundStrategyActive;
    QString encoderName;
    bool softwareEncoder = false;
    bool hasSoftwareEncoder = false;

    bool operator==(const StreamTelemetryDto&) const = default;
    static StreamTelemetryDto fromJson(const QJsonObject& obj);
};

struct ScreenStreamDto {
    std::uint32_t id = 0;
    int port = proto::kDefaultScreenUdpPort;
    QString salt;            // 32 hex (16 bytes)
    QString viewerTag;       // 16 hex (8 bytes)
    QString aead;            // "aes256gcm" | "chacha20poly1305"
    QString captureStrategy; // optional: "virtual" | "mirror"
    std::optional<StreamVideoDto> video;
    std::optional<StreamAudioDto> audio;
    int reportEveryFrames = 1;
    std::uint32_t maxFrameBytes = 4'194'304U;
    std::optional<StreamTelemetryDto> telemetry;

    bool operator==(const ScreenStreamDto&) const = default;
    static ScreenStreamDto fromJson(const QJsonObject& obj);
};

struct EndedViewingDto {
    QString reason;
    QString what; // "picture" | "sound"
    QString app;
    std::uint32_t epoch = 0;

    bool operator==(const EndedViewingDto&) const = default;
    static EndedViewingDto fromJson(const QJsonObject& obj);
};

// ── Protocol 8: Multi-Stream, Displays, Roster & Unified Cast DTOs ──────────

struct ScreenVirtualDisplayDriverDto {
    QString id;
    bool installed = false;
    QString version;
    QString bundledVersion;
    // 6-state superset (ERR-WIRE-10):
    // "current"|"outdated"|"newer"|"notInstalled"|"unhealthy"|"unknown"
    QString versionState;
    bool inDriverEncode = false;
    int maxRefreshHz = 0;
    int maxDisplays = 0;

    bool isReady() const {
        return installed &&
               (versionState == QLatin1String("current") || versionState == QLatin1String("newer"));
    }

    bool operator==(const ScreenVirtualDisplayDriverDto&) const = default;
    static ScreenVirtualDisplayDriverDto fromJson(const QJsonObject& obj);
};

struct ScreenSessionSummaryDto {
    QString displayId;
    QString displayLabel;
    QString displayKind; // "physical" | "virtual"
    QString activeAppId;
    QString activeAppName;
    QString activeAppState;
    int viewerCount = 0;
    bool joinable = false;
    bool isOwn = false;
    bool hasAudio = false;
    bool includesCast = false;
    QString castTargetName;

    bool operator==(const ScreenSessionSummaryDto&) const = default;
    static ScreenSessionSummaryDto fromJson(const QJsonObject& obj);
};

struct ScreenMultiStreamCapacityDto {
    int maxStreams = 1;
    int activeStreams = 0;
    int activeViewerCount = 0;
    int activeVideoStreams = 0;
    int otherActiveVideoStreams = 0;
    int maxCastLanes = 0;
    int maxVirtualDisplays = 0;
    int activeVirtualDisplays = 0;
    bool supportsVirtualDisplays = false;
    bool supportsSimultaneousCast = false;
    bool canJoinActiveStream = false;
    bool canStartSeparateScreen = false;
    bool canCreateVirtualDisplay = false;
    bool hasUnusedPhysicalDisplay = false;
    QString separateScreenReason;            // snake_case (ERR-WIRE-06)
    QString virtualDisplayUnavailableReason; // snake_case (ERR-WIRE-06)
    bool panicMutedGuests = false;

    bool operator==(const ScreenMultiStreamCapacityDto&) const = default;
    static ScreenMultiStreamCapacityDto fromJson(const QJsonObject& obj);
};

struct ScreenDisplayInfoDto {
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

    bool operator==(const ScreenDisplayInfoDto&) const = default;
    static ScreenDisplayInfoDto fromJson(const QJsonObject& obj);
};

struct ScreenStreamSummaryDto {
    QString streamId;
    std::uint32_t numericId = 0U;
    QString deviceId;
    QString deviceName;
    QString role; // "admin" | "guest"
    QString displayId;
    QString displayLabel;
    bool isVirtualDisplay = false;
    QString inputPolicy; // "interactive" | "gamepad_only" | "view_only"
    QString audioRoute;  // "with_stream" | "device_only" | "pc_only" | "both" | "off"
    QString kind;        // "self" | "other" | "cast"
    bool isSelf = false;
    QString appId;
    QString appName;

    bool operator==(const ScreenStreamSummaryDto&) const = default;
    static ScreenStreamSummaryDto fromJson(const QJsonObject& obj);
};

struct ScreenRosterEntryDto {
    QString deviceId;
    QString deviceName;
    QString role; // "admin" | "guest"
    QString streamId;
    QString inputPolicy; // "interactive" | "gamepad_only" | "view_only"
    bool inputPaused = false;
    bool isSelf = false;
    int controllersBound = 0;

    bool operator==(const ScreenRosterEntryDto&) const = default;
    static ScreenRosterEntryDto fromJson(const QJsonObject& obj);
};

struct ScreenDisplaysDto {
    QList<ScreenDisplayInfoDto> displays;
    int maxVirtualDisplays = 0;
    int activeVirtualDisplays = 0;
    bool supportsVirtualDisplays = false;
    bool canCreateVirtualDisplay = false;
    bool hasUnusedPhysicalDisplay = false;
    bool canStartSeparateScreen = false;
    QString virtualDisplayUnavailableReason;
    QString separateScreenReason;
    std::optional<ScreenVirtualDisplayDriverDto> virtualDisplayDriver;
    std::optional<QString> error;
    std::optional<QString> code;
    int httpStatus = 0;
    bool reachable = false;
    bool pinMismatch = false;

    static ScreenDisplaysDto fromJson(const QJsonObject& obj);
};

// Protocol 8: GET /api/screen/streams response (ERR-WIRE-09 sole roster endpoint).
struct ScreenStreamsListDto {
    QString callerRole; // "admin" | "guest" (default "guest")
    bool panicMutedGuests = false;
    int activeViewerCount = 0;
    QList<ScreenStreamSummaryDto> streams;
    QList<ScreenDisplayInfoDto> displays;
    QList<ScreenSessionSummaryDto> sessions;
    QList<ScreenRosterEntryDto> roster;
    std::optional<QString> error;
    std::optional<QString> code;
    int httpStatus = 0;
    bool reachable = false;
    bool pinMismatch = false;

    static ScreenStreamsListDto fromJson(const QJsonObject& obj);
};

struct ScreenStateDto {
    std::uint32_t epoch = 0;
    QString sessionMode; // Protocol 7: "game" | "desktop"
    QString onGameExit;  // Protocol 7: "stop" | "desktop" | "launcher"
    bool cursorSeparate = false;
    QList<ScreenAppDto> apps;
    std::optional<CurrentAppDto> app;
    ScreenPlaceDto video;
    ScreenSoundDto audio;
    std::optional<ScreenStreamDto> stream;
    std::optional<EndedViewingDto> ended;
    // Protocol 8 additive multi-stream fields (default-empty on v6/v7 hosts).
    bool multiStream = false;
    std::optional<ScreenMultiStreamCapacityDto> capacity;
    std::optional<ScreenVirtualDisplayDriverDto> virtualDisplayDriver;
    QList<ScreenDisplayInfoDto> displays;
    QList<ScreenSessionSummaryDto> sessions;
    QList<ScreenStreamSummaryDto> streams;
    QList<ScreenRosterEntryDto> roster;
    int otherActiveVideoStreams = 0;
    int activeViewerCount = 0;
    int activeVideoStreams = 0;
    bool canJoinActiveStream = false;
    bool canStartSeparateScreen = false;
    bool canCreateVirtualDisplay = false;
    bool hasUnusedPhysicalDisplay = false;
    QString separateScreenReason;
    QString virtualDisplayUnavailableReason;
    QString myRole;
    QString myStreamId;
    QString myInputPolicy;
    QString overlayMode; // "off" | "intro" | "pinned"
    std::optional<QString> error;
    std::optional<QString> code;
    int httpStatus = 0;
    bool reachable = false;
    bool pinMismatch = false;

    bool unauthorized() const {
        return code.has_value() && (*code == latin1(proto::kAuthCodeNotPaired) ||
                                    *code == latin1(proto::kAuthCodeBadProof));
    }

    static ScreenStateDto fromJson(const QJsonObject& obj);
};

struct CastTargetDto {
    QString id;
    QString kind;
    QString name;
    QString model;
    // Protocol 8 native Dish TV / capability metadata for Cast target dedup.
    bool nativeDish = false;
    QString nativeDishName;
    bool nativeDishOnline = false;
    QString nativeDishPlatform;
    QString capabilityTier;
    QString deviceId;
    QString ip;
    int port = 0;

    bool operator==(const CastTargetDto&) const = default;
    static CastTargetDto fromJson(const QJsonObject& obj);
};

struct CastTargetsDto {
    bool searching = false;
    QList<CastTargetDto> targets;
    std::optional<QString> error;
    std::optional<QString> code;
    int httpStatus = 0;
    bool reachable = false;
    bool pinMismatch = false;

    static CastTargetsDto fromJson(const QJsonObject& obj);
};

struct ViewerVideoDto {
    QString codec;
    int maxWidth = 0;
    int maxHeight = 0;
    int maxFps = 0;
    bool hdr10 = false;
    bool chroma444 = false;

    QJsonObject toJson() const;
};

struct ViewerDisplayDto {
    int width = 0;
    int height = 0;
    int refreshHz = 60;
    bool hdr10 = false;
    int maxLuminanceNits = 0;
    int refreshRateX100 = 0;
    bool hdrCapable = false;

    QJsonObject toJson() const;
};

struct ViewerAudioDto {
    QStringList codecs;
    int maxChannels = 8;
    int preferredChannels = 2;

    QJsonObject toJson() const;
};

struct ViewerDto {
    int port = 0;
    QString salt; // 32 lowercase hex (16 bytes)
    QList<ViewerVideoDto> video;
    ViewerDisplayDto display;
    ViewerAudioDto audio;
    QStringList aead;
    QString link; // "wifi" | "ethernet" | "usb"
    bool cursor = false;
    bool liveCodecSwitch = false;
    bool liveAudioSwitch = true;

    QJsonObject toJson() const;
};

// Protocol 7 / D-103 quickSettings payload inside POST /api/screen and PATCH
// /api/screen/streams/:id. Notice maxBitrateKbps = 0 and audioChannels = 0 are serialized
// explicitly when present so clearing back to Auto removes an active cap on the host.
struct ScreenQuickSettingsPostDto {
    std::optional<int> maxWidth;
    std::optional<int> maxHeight;
    std::optional<int> maxFps;
    std::optional<int> maxBitrateKbps;
    std::optional<QString> hdr; // canonical wire: "auto" | "hdr10" | "sdr"
    std::optional<QString> codec;
    std::optional<QString> chroma;
    std::optional<int> audioChannels;
    std::optional<QString> pacingMode;
    std::optional<QString> displayStrategy;
    std::optional<QString> soundStrategy;
    std::optional<QString> sessionMode;

    bool isEmpty() const {
        return !maxWidth.has_value() && !maxHeight.has_value() && !maxFps.has_value() &&
               !maxBitrateKbps.has_value() && !hdr.has_value() && !codec.has_value() &&
               !chroma.has_value() && !audioChannels.has_value() && !pacingMode.has_value() &&
               !displayStrategy.has_value() && !soundStrategy.has_value() &&
               !sessionMode.has_value();
    }

    QJsonObject toJson() const;
};

// Sparse delta write for POST /api/screen (contract §Write): only fields the
// user changed are populated; absent fields are omitted from the JSON object.
struct ScreenPostDto {
    std::optional<QString> app;
    std::optional<QString> video;
    std::optional<QString> audio;
    std::optional<std::uint32_t> keep;
    std::optional<ViewerDto> viewer;
    std::optional<QString> sessionMode;
    std::optional<ScreenQuickSettingsPostDto> quickSettings;

    QJsonObject toJson() const;
};

// Protocol 8: POST /api/screen/streams request payload (live Satellite schema).
struct ScreenStreamCreateDto {
    QString mode; // "join" | "virtual" | "takeover" | "attach" | "create_virtual" | "none" | "auto"
    std::optional<QString> displayId;
    std::optional<int> virtualWidth;
    std::optional<int> virtualHeight;
    std::optional<int> virtualRefreshHz;
    std::optional<bool> virtualHdr10;
    std::optional<QString> targetStreamId;
    std::optional<QString> app;
    std::optional<QString> castTarget;
    std::optional<QString> audioRoute;  // v8: "with_stream"|"device_only"|"pc_only"|"both"|"off"
    std::optional<QString> audioSource; // v8: "system_default"|"app_process"|"exclude_voice"
    std::optional<QString> inputPolicy; // "interactive" | "gamepad_only" | "view_only"
    std::optional<ViewerDto> viewer;
    std::optional<QString> sessionMode;
    std::optional<ScreenQuickSettingsPostDto> quickSettings;

    QJsonObject toJson() const;
};

// Protocol 8: PATCH /api/screen/streams/{id} request payload (live Satellite schema).
struct ScreenStreamPatchDto {
    std::optional<QString> displayMode; // "attach" | "create_virtual" | "none" | "auto"
    std::optional<QString> displayId;
    std::optional<QString> audioRoute;
    std::optional<QString> audioSource;
    std::optional<QString> inputPolicy; // "interactive" | "gamepad_only" | "view_only"
    std::optional<ViewerDto> viewer;
    std::optional<QString> sessionMode;
    std::optional<ScreenQuickSettingsPostDto> quickSettings;

    QJsonObject toJson() const;
};

// Protocol 8: POST/PATCH /api/screen/streams response payload (all 13 canonical 201/200 fields).
struct ScreenStreamResponseDto {
    QString streamId;
    int fastPath = 0; // canonical int 1|2|3 (accepts legacy bool true->1, false->0)
    int audioChannels = 0;
    int capturedChannels = 0;
    QString displayId;
    QString inputPolicy;
    QString fallbackAttachDisplayId;
    QString installedVersion;
    QString bundledVersion;
    std::optional<ScreenStreamDto> stream;
    std::optional<ScreenStreamSummaryDto> streamEntry;
    std::optional<ScreenStateDto> screen;
    std::optional<QString> error;
    std::optional<QString> code;
    int httpStatus = 0;
    bool reachable = false;
    bool pinMismatch = false;

    static ScreenStreamResponseDto fromJson(const QJsonObject& obj);
};

// Protocol 8: POST /api/screen/overlay request payload ("off"|"intro"|"pinned").
struct ScreenOverlayPostDto {
    QString mode; // "off" | "intro" | "pinned"
    std::optional<QString> target;

    QJsonObject toJson() const;
};

// Canonical Protocol v6/v7 <-> v8 audio route translators (binding Errata C-05).
QString legacyAudioRouteToV8(const QString& legacyRoute);
QString v8AudioRouteToLegacy(const QString& v8Route);

// Persisted per PC so a desktop client remembers whether a PC last granted its
// screen (and its last known app list for rendering tiles while connecting).
struct RememberedScreenGrant {
    QString id;
    bool granted = false;
    QList<ScreenAppDto> apps;

    bool operator==(const RememberedScreenGrant&) const = default;
    QJsonObject toJson() const;
    static RememberedScreenGrant fromJson(const QJsonObject& obj);
};

} // namespace dish::models
