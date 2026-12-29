// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Wire-protocol and UI-aggregation DTOs for protocol-1 (satellite/docs/contract.md).
// The REST shapes mirror dish-android's Models.kt verbatim so the JSON on the
// wire and any persisted blobs stay byte-for-byte compatible. The Qt-free
// protocol constants live in core/model/Protocol.h.

#pragma once

#include "core/model/Protocol.h"
#include "core/reducer/ApplyBindingMachine.h"
#include "core/reducer/DirectClaimFailure.h"
#include "core/reducer/PathChoice.h"
#include "core/reducer/RestOutcome.h"
#include "core/reducer/UsbPathMachine.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <cstdint>
#include <optional>
#include <string_view>

namespace dish::models {

// Sized, so no terminator is assumed behind the string_view.
inline QLatin1StringView latin1(std::string_view sv) {
    return {sv.data(), static_cast<qsizetype>(sv.size())};
}

inline constexpr int kDefaultUdpPort = 9876;
// The connection API and pairing share one HTTPS port, so both constants
// resolve to the same value; discovery still advertises them separately.
inline constexpr int kDefaultHttpPort = 9443;
inline constexpr int kDefaultPairPort = 9443;

// Not a wire field — assigned client-side by the discovery merge.
enum class DiscoverySource : std::uint8_t { Broadcast, Mdns, Both };

// Routed through translate() even though these are protocol acronyms, so the
// i18n pipeline stays complete and a translator can override. The context is
// spelled out each time because lupdate reads only a literal.
inline QString discoverySourceLabel(DiscoverySource source) {
    switch (source) {
    case DiscoverySource::Broadcast:
        return QCoreApplication::translate("dish::models::DiscoverySource", "UDP broadcast");
    case DiscoverySource::Mdns:
        return QCoreApplication::translate("dish::models::DiscoverySource", "mDNS");
    case DiscoverySource::Both:
        return QCoreApplication::translate("dish::models::DiscoverySource", "mDNS + broadcast");
    }
    return {};
}

struct DiscoveredServer {
    QString name;
    QString ip;
    int udpPort = kDefaultUdpPort;
    int pairPort = kDefaultPairPort;
    int httpPort = kDefaultHttpPort;
    // Stable per-install satellite identity from the beacon ("machineId") /
    // mDNS TXT ("mid"). Empty for satellites that predate it.
    QString machineId;
    // Optional non-IP hostname for manual connections (e.g. "desk-pc.ts.net"),
    // carried to RememberedWifi so reconnects can re-resolve DNS. Not on the wire.
    QString hostname;
    // Not serialised: `toJson`/`fromJson` omit it, so a decoded beacon keeps
    // the Broadcast default.
    DiscoverySource source = DiscoverySource::Broadcast;

    // Prefers `machineId` so a DHCP address change doesn't fork the entry;
    // falls back to ip:udpPort for satellites that don't advertise one. Both
    // discovery paths and the remembered store key on this, collapsing one
    // physical receiver to a single row instead of one per IP.
    QString id() const {
        if (!machineId.isEmpty()) { return QStringLiteral("mid:%1").arg(machineId); }
        return QStringLiteral("wifi:%1:%2").arg(ip).arg(udpPort);
    }
    bool isValid() const { return !ip.isEmpty(); }

    QJsonObject toJson() const;

    // Lenient: the beacon omits `ip`, since the recipient observes it from the
    // packet source.
    static DiscoveredServer fromJson(const QJsonObject& obj);
};

// POST /api/pair. The PIN paths always answer HTTP 200, so the dish classifies
// on ok/pending. `reachable` is NOT on the wire: it is set client-side, true
// once a JSON body parses and false on a synthesised network-error response.
struct PairResponse {
    bool ok = false;
    bool pending = false;          // Path B: awaiting operator approval
    std::optional<QString> status; // /api/pair/status: approved|pending|denied|none
    std::optional<QString> error;
    std::optional<QString> sharedKey;
    // The 409 body's range, as on SessionResponse. 0 = the server did not say.
    int supportedProtocol = 0;
    int supportedProtocolMin = 0;
    // Absent on the wire means 1 (a pre-versioning satellite), so an
    // unparsed DTO must never look like it agreed to the newest frames.
    int protocolVersion = proto::kProtocolVersionMin;
    // 0 = the transport never produced a response. Lets the manager spot a 409
    // version mismatch without re-reading the body.
    int httpStatus = 0;
    bool reachable = false;
    // Defensive 429 rate-limit / burned-PIN fields (Protocol v8).
    bool pinBurned = false;
    int retryAfterSec = 0;

    static PairResponse fromJson(const QJsonObject& obj);
    static PairResponse fromStatusJson(const QJsonObject& obj);
};

// One controller's apply outcome inside a session/controller PUT response.
// `result` is the protocol string, never localized.
struct ControllerApplyDto {
    int ctrlIdx = 0;
    QString result;
    std::uint8_t resultCode = proto::kApplyUnknown;
    int appliedType = proto::kControllerTypeXbox;
    bool motionSinkSupportedForType = false;
    bool motionBackendOk = false;

    bool ok() const { return resultCode == proto::kApplyOk; }
    // replugFailed leaves the PREVIOUS pad live, so streams keep flowing rather
    // than killing a working pad.
    bool slotIsLive() const { return proto::applyResultSlotIsLive(resultCode); }

    static ControllerApplyDto fromJson(const QJsonObject& obj);
};

// Server policy, returned in the PUT/GET response.
struct HostFeatureGrant {
    bool granted = false;
    // disabledByHost|notSupported|backendUnavailable|denied, when !granted.
    std::optional<QString> reason;

    static HostFeatureGrant fromJson(const QJsonObject& obj);
};

// PUT /api/connections response; doubles as the error body. `sessionSalt` and
// `token` feed deriveSessionKey — a missing salt means a pre-protocol-1 server
// and no derivable key.
struct SessionResponse {
    std::optional<QString> connectionId;
    std::optional<QString> token;       // 8-hex (4 bytes BE)
    std::optional<QString> sessionSalt; // 16-hex (8 bytes, v1-v6) or 64-hex (32 bytes, v7+)
    int epoch = 0;
    int maxControllers = 16;
    // Absent on the wire means 1 (a pre-versioning satellite), so an
    // unparsed DTO must never look like it agreed to the newest frames.
    int protocolVersion = proto::kProtocolVersionMin;
    // The 409 body's range. 0 means the server did not say, which is the only
    // honest reading of a mismatch whose bounds are missing.
    int supportedProtocol = 0;
    int supportedProtocolMin = 0;
    QList<ControllerApplyDto> controllers;
    HostFeatureGrant mouseControl;
    HostFeatureGrant keyboardControl;
    bool keyboardGrantPresent = false;
    HostFeatureGrant clipboard;
    bool clipboardGrantPresent = false;
    HostFeatureGrant screen;
    bool screenGrantPresent = false;
    std::optional<QString> error;
    // 401 cause: NOT_PAIRED | BAD_PROOF. Either is terminal.
    std::optional<QString> code;
    int httpStatus = 0;
    bool reachable = false;
    // Set by the gateway when `reachable` is false, so the session FSM can name
    // the cause instead of showing one sentence for every kind of silence.
    reducer::TransportFailure failure = reducer::TransportFailure::None;

    bool unauthorized() const {
        return code.has_value() && (*code == latin1(proto::kAuthCodeNotPaired) ||
                                    *code == latin1(proto::kAuthCodeBadProof));
    }

    static SessionResponse fromJson(const QJsonObject& obj);
};

// PUT /api/connections/{id}/controllers/{idx}. No token rotation on this route.
struct ControllerPutResponse {
    int epoch = 0;
    std::optional<ControllerApplyDto> controller;
    std::optional<QString> error;
    std::optional<QString> code;
    int httpStatus = 0;
    bool reachable = false;

    bool unauthorized() const {
        return code.has_value() && (*code == latin1(proto::kAuthCodeNotPaired) ||
                                    *code == latin1(proto::kAuthCodeBadProof));
    }

    static ControllerPutResponse fromJson(const QJsonObject& obj);
};

// One applied controller from GET /api/connections/{id}.
struct SessionViewControllerDto {
    int ctrlIdx = 0;
    bool active = false;
    int appliedType = proto::kControllerTypeXbox;
    QString touchpadMode;
    // `capsPresent` distinguishes "the server omitted the block" from an
    // all-false fold, so reconcile only compares caps it was actually told.
    std::uint16_t caps = 0;
    bool capsPresent = false;
    // Absent on older satellites.
    std::optional<bool> motionSinkSupportedForType;
    std::optional<bool> motionBackendOk;

    static SessionViewControllerDto fromJson(const QJsonObject& obj);
};

// GET /api/connections/{id}: the reconcile endpoint's applied state.
struct SessionViewDto {
    std::optional<QString> connectionId;
    int epoch = 0;
    // Absent on the wire means 1 (a pre-versioning satellite), so an
    // unparsed DTO must never look like it agreed to the newest frames.
    int protocolVersion = proto::kProtocolVersionMin;
    int maxControllers = 16;
    QList<SessionViewControllerDto> controllers;
    HostFeatureGrant mouseControl;
    HostFeatureGrant keyboardControl;
    bool keyboardGrantPresent = false;
    HostFeatureGrant clipboard;
    bool clipboardGrantPresent = false;
    HostFeatureGrant screen;
    bool screenGrantPresent = false;
    std::optional<QString> error;
    std::optional<QString> code;
    int httpStatus = 0;
    bool reachable = false;

    bool unauthorized() const {
        return code.has_value() && (*code == latin1(proto::kAuthCodeNotPaired) ||
                                    *code == latin1(proto::kAuthCodeBadProof));
    }

    static SessionViewDto fromJson(const QJsonObject& obj);
};

// The receiver's own inventory for a feature slug. `supported` is the static
// fact; `available` is a coarse runtime read, absent when unreported.
struct HostCapabilityDto {
    bool supported = false;
    std::optional<bool> available;

    bool operator==(const HostCapabilityDto&) const = default;
};

// D-95 additive strategy option reported under `capabilities.host.screen.strategies[]`
// and `capabilities.host.sound.strategies[]`.
struct HostStrategyOptionDto {
    QString id;
    bool supported = false;
    bool available = false;
    std::optional<QString> reason;

    bool operator==(const HostStrategyOptionDto&) const = default;
    static HostStrategyOptionDto fromJson(const QJsonObject& obj);
};

// D-95 additive virtual display driver inventory reported under
// `capabilities.host.screen.virtualDisplayDriver`.
struct HostVirtualDisplayDriverDto {
    QString
        id; // "satellite"|"sudovda"|"mttvdd"|"kwin"|"mutter"|"hyprland"|"sway"|"gamescope"|"cgvirtualdisplay"|"none"
    bool installed = false;
    std::optional<QString> version;
    std::optional<QString> bundledVersion;
    QString versionState; // "current"|"outdated"|"newer"|"unknown"
    bool inDriverEncode = false;
    int maxRefreshHz = 0;

    bool operator==(const HostVirtualDisplayDriverDto&) const = default;
    static HostVirtualDisplayDriverDto fromJson(const QJsonObject& obj);
};

// D-95 additive display inventory item under `capabilities.host.screen.displays[]`.
struct HostDisplayDto {
    QString id;
    QString label;
    int width = 0;
    int height = 0;
    int refreshHz = 0;
    bool hdr10 = false;
    bool primary = false;
    bool isVirtual = false;

    bool operator==(const HostDisplayDto&) const = default;
    static HostDisplayDto fromJson(const QJsonObject& obj);
};

// D-95 additive screen capabilities under `capabilities.host.screen`.
struct HostScreenCapabilitiesDto {
    bool supported = false;
    std::optional<bool> available;
    QString
        strategyConfigured; // "auto"|"virtual_driver_encode"|"virtual_capture"|"physical_mirror"
    QString strategyActive;
    QList<HostStrategyOptionDto> strategies;
    std::optional<HostVirtualDisplayDriverDto> virtualDisplayDriver;
    QString hdrMode; // "auto"|"sdr"|"hdr10"
    bool hdr10Supported = false;
    std::optional<bool> hdrActive;
    bool matchClientMode = false;
    QString refreshMultiplier; // "1x"|"2x"|"4x"|"max"
    bool blankPhysicalSupported = false;
    bool blankPhysicalEnabled = false;
    QString encoderName;
    bool softwareEncoder = false;
    QList<HostDisplayDto> displays;
    bool hasStrategyMetadata = false;
    // D-103 additive capability fields under `capabilities.host.screen`.
    QStringList codecs;
    QStringList encoders;
    bool chroma444 = false;
    bool pyrowave = false;
    int virtualDisplayMaxWidth = 0;
    int virtualDisplayMaxHeight = 0;
    int virtualDisplayMaxRefreshHz = 0;
    int physicalMaxRefreshHz = 0;
    bool liveReconfigureSupported = true;
    bool hasLiveReconfigureField = false;
    QStringList pacingModes;
    int maxAudioChannels = 0;
    bool hasD103Capabilities = false;

    bool operator==(const HostScreenCapabilitiesDto&) const = default;
    static HostScreenCapabilitiesDto fromJson(const QJsonObject& obj);
};

// D-95 additive sound capabilities under `capabilities.host.sound`.
struct HostSoundCapabilitiesDto {
    bool supported = false;
    std::optional<bool> available;
    QString strategyConfigured; // "auto"|"virtual_sink"|"loopback_shared"
    QString strategyActive;
    QList<HostStrategyOptionDto> strategies;
    std::optional<bool> virtualAudioActive;
    double periodMs = 0.0;
    bool hasStrategyMetadata = false;

    bool operator==(const HostSoundCapabilitiesDto&) const = default;
    static HostSoundCapabilitiesDto fromJson(const QJsonObject& obj);
};

// One entry of the additive `backends[]` array: the host's full backend option
// list, most-preferred first. Read for the runtime-switched `audio` flag; the
// singular flattened backend fields below stay what every other caller uses.
struct CapabilitiesBackendDto {
    QString id;
    bool supported = false;
    bool available = false;
    // Whether this backend will materialize a pad with real audio endpoints
    // right now: its own ability AND the host's controllerAudio setting. Absent
    // on satellites predating controller audio, which reads as false.
    bool audio = false;
};

// GET /api/server/capabilities: live backend health. Unauthenticated, so it is
// the only pre-pairing signal that the receiver's driver stack is broken.
struct CapabilitiesDto {
    // Absent on the wire means 1 (a pre-versioning satellite), so an
    // unparsed DTO must never look like it agreed to the newest frames.
    int protocolVersion = proto::kProtocolVersionMin;
    QString serverVersion;
    int maxControllers = 16;
    QString backendId;
    bool backendSupported = false;
    bool backendAvailable = false;
    // Presence-aware driver availability from `backend`: nullopt when
    // `backend.id` is empty (a legacy Satellite), otherwise `backend.available`
    // (including false for an unentitled macOS stub `"none"`).
    std::optional<bool> capabilitiesBackendAvailable;
    std::optional<QString> backendErrorCode;
    bool motionAvailable = false;
    // An older satellite omits the `host` block entirely, so the client must
    // fall back to catalog-era defaults rather than read four false entries as
    // "the receiver can do nothing".
    bool hasHostBlock = false;
    HostCapabilityDto hostCatalog;
    HostCapabilityDto hostMouseControl;
    HostCapabilityDto hostKeyboardControl;
    HostCapabilityDto hostClipboard;
    HostCapabilityDto hostTouchPen;
    HostCapabilityDto hostRumble;
    bool hostSleepSupported = false;
    bool hostSleepAllowed = false;
    bool hostGamestreamEnabled = false;
    QString macAddress;
    QStringList macAddresses;
    // Protocol 6: PC screen and sound capabilities (plus D-95 strategy details).
    HostCapabilityDto hostScreen;
    HostCapabilityDto hostSound;
    HostScreenCapabilitiesDto hostScreenDetail;
    HostSoundCapabilitiesDto hostSoundDetail;
    bool hasHostScreen = false;
    bool hasHostSound = false;
    // Additive; empty on satellites that predate the array.
    QList<CapabilitiesBackendDto> backends;
    // The top-level `controllerAudio` block: the host's audio switch split by
    // direction. `hasControllerAudioBlock` distinguishes ABSENT (unknown — an
    // older satellite may still carry audio, reported per-backend) from a
    // present block whose fields are false; reducer/HostAudioVerdict.h owns the
    // fold, so no other caller should read these four directly. A field missing
    // from a PRESENT block reads false, the opt-out the rest of this document
    // takes.
    bool hasControllerAudioBlock = false;
    bool controllerAudioEnabled = false;
    bool controllerAudioMic = false;
    bool controllerAudioSpeaker = false;
    bool controllerAudioHapticAudio = false;
    int httpStatus = 0;
    bool reachable = false;

    static CapabilitiesDto fromJson(const QJsonObject& obj);
};

// GET /api/catalog sub-DTOs — the localized controller-type catalog behind the
// Emulate picker. Feature slugs are capability data the client only offers when
// it has code for them.
struct CatalogFeatureDto {
    bool supported = false;
    std::optional<QString> requires_; // structured code e.g. "vigembus>=1.17"
    // Empty means a pre-modes catalog: the client falls back to its prior
    // assumption rather than gating the feature off.
    QStringList modes;
};

// Optional hint for which detected pad a virtual type is the natural default
// for. The mapping policy lives on the server so new hardware needs no client
// release.
struct CatalogEmulatesDto {
    QString sdlType; // clients' SDL_GameControllerType vocabulary (ps4, ps5, …)
    QStringList usb; // lowercase "vid:pid" identities
};

struct CatalogTypeDto {
    int id = 0;
    QString slug;
    QString name;
    QString shortName;
    QString description;
    QString imageHref;
    QString imageEtag;
    // Keys are protocol constants (rumble, motion, …).
    QHash<QString, CatalogFeatureDto> features;
    std::optional<CatalogEmulatesDto> emulates;

    static CatalogTypeDto fromJson(const QJsonObject& obj);
};

struct CatalogHostFeatureDto {
    bool supported = false;
    QStringList modes; // valid descriptor touchpadMode values for this host feature
};

struct CatalogDto {
    QString locale;
    // Absent on the wire means 1 (a pre-versioning satellite), so an
    // unparsed DTO must never look like it agreed to the newest frames.
    int protocolVersion = proto::kProtocolVersionMin;
    // Catalog SCHEMA version, distinct from the wire protocol and the build. A
    // response omitting it is the legacy v1 catalog, so absent reads as 1 and
    // clients branch on schema level instead of sniffing for fields.
    int catalogVersion = 1;
    QString serverVersion;
    QString etag; // "<serverVersion>+<locale>" — cache key for If-None-Match
    QList<CatalogTypeDto> controllerTypes;
    QHash<QString, CatalogHostFeatureDto> hostFeatures;
    int httpStatus = 0;
    bool notModified = false; // 304 → caller serves its cache
    bool reachable = false;

    static CatalogDto fromJson(const QJsonObject& obj);
};

// Declarative per-controller desired state for the session/controller PUT body.
// Always sent WHOLE — a toggle is a re-send with one field changed, and the
// server converges.
struct ControllerDescriptor {
    int ctrlIdx = 0;
    std::uint8_t type = proto::kControllerTypeXbox;
    std::uint16_t caps = 0; // proto::kCap* word
    std::uint8_t touchpadMode = proto::kTouchpadModeOff;

    // `ctrlIdx` is included, though on the per-controller route the path's
    // index wins server-side anyway.
    QJsonObject toJson() const;
};

QJsonArray controllersJson(const QList<ControllerDescriptor>& descriptors);

// The chip a connection row renders: the persistent "have we paired?" axis
// crossed with the live "do we see it / is the session up?" axis.
//
// | LinkState  | Pairing axis    | Presence axis    | User-facing chip |
// |------------|-----------------|------------------|------------------|
// | Found      | unpaired        | seen             | "Found"          |
// | Stale      | broken (lost)   | any              | "Needs pairing"  |
// | Saved      | paired          | absent           | "Offline"        |
// | Ready      | paired          | seen, no session | "Ready"          |
// | Connecting | paired          | linking          | "Connecting…"    |
// | Connected  | paired          | live             | "Online"         |
// | Unstable   | paired          | faltering        | "Unsteady"       |
//
// Stale is entered by a terminal 401 or a close-notify(unpaired), which drops
// the key and stops auto-retry. Unstable enters at two consecutive missed
// heartbeat acks (the contract's "not responding" threshold) and recovers to
// Connected the moment an ack lands.
enum class LinkState : std::uint8_t { Found, Stale, Saved, Ready, Connecting, Connected, Unstable };

// What a physical controller's HARDWARE exposes, detected once at attach.
// Distinct from any user "forward this feature?" preference, so the slot card
// can tell "my pad has no gyro" apart from "gyro is switched off".
struct ControllerCapabilities {
    bool hasMotion = false;
    bool hasLightbar = false;
    // Gates both the Touchpad and the Mouse rows of the capability solver:
    // mouse is a routing of the touchpad, so a pad without one can't drive it.
    bool hasTouchpad = false;
    // Whether the pad carries rumble motors at all: the SDL probe for a
    // Standard slot, the parser family for a USB-direct claim. The wire fold
    // additionally requires a path that can drive them (CAP_RUMBLE is never
    // advertised for a Direct claim — no output write path exists yet).
    bool hasRumble = false;

    // For a wireless pad this is the controller's own charge; for a wired or
    // unknown one on the SDL path it is the HOST machine's battery, and for a
    // Direct-claimed pad it is the charge its own report carries. `batteryLevel`
    // is 0..100 or 0xFF for unknown, `batteryStatus` a
    // SatelliteClient::kBatteryStatus* constant. 0xFF / 0 until the first 30 s
    // poll (or the first Direct report) completes.
    std::uint8_t batteryLevel = 0xFF;
    std::uint8_t batteryStatus = 0;

    bool operator==(const ControllerCapabilities&) const = default;
};

struct ConnectionSummary {
    QString id;
    QString label;
    QString detail;
    LinkState live = LinkState::Saved;
    std::optional<QString> boundSlotId;
    QStringList boundSlotIds;

    bool operator==(const ConnectionSummary&) const = default;
};

// The live-stats numbers the slot card shows. `*Hz` are the current quantized
// rates, `*PeakHz` the high-water marks shown with a "~" when the live value is
// idle, `directPollHz` the independently-measured USB-direct poll rate (0 for a
// non-direct pad). All 0 until a reading lands; `hasAny()` gates the row.
struct SlotLiveRates {
    int gamepadHz = 0;
    int gamepadPeakHz = 0;
    int motionHz = 0;
    int motionPeakHz = 0;
    int directPollHz = 0;

    bool hasAny() const {
        return gamepadHz > 0 || gamepadPeakHz > 0 || motionHz > 0 || motionPeakHz > 0 ||
               directPollHz > 0;
    }
    bool operator==(const SlotLiveRates& o) const {
        return gamepadHz == o.gamepadHz && gamepadPeakHz == o.gamepadPeakHz &&
               motionHz == o.motionHz && motionPeakHz == o.motionPeakHz &&
               directPollHz == o.directPollHz;
    }
    bool operator!=(const SlotLiveRates& o) const { return !(*this == o); }
};

// Windows exposes no virtual touch-controller slot, so android's SlotInputType
// and physicalDeviceId have no counterpart here.
struct ControllerSlot {
    QString id;
    QString name;
    // 0 when the transport does not report one (Bluetooth through SDL).
    int vendorId = 0;
    int productId = 0;
    // The controls built into the machine Dish runs on (core/reducer/HostBuiltInPad.h).
    bool hostBuiltIn = false;
    // The bridge's identity for the pad here, empty for a synthetic: what a standing binding
    // follows.
    QString padIdentity;
    std::optional<QString> boundConnectionId;
    std::optional<ConnectionSummary> boundStatus;
    std::optional<std::uint8_t> controllerResult;
    reducer::BindingStatus bindingStatus() const {
        const bool connected = boundStatus.has_value() && boundStatus->live == LinkState::Connected;
        return reducer::bindingStatus(connected, controllerResult);
    }
    // The resolved type's localized short name for the "· as <type>" suffix.
    // Empty when unbound or the catalog offers no name, and the row then omits
    // the suffix rather than guessing.
    QString emulateName;
    // SDL saw the device but the slot hasn't settled; the card renders the busy
    // state instead of chips and actions.
    bool registering = false;
    ControllerCapabilities capabilities;
    // A USB-direct (raw-HID) synthetic rather than an SDL pad. Direct streams
    // continuously, so its gamepad Hz reads live rather than as a "~peak".
    bool usbDirect = false;
    // Attached over Bluetooth. reducer::slotPathFields refuses USB-path fields
    // for a BT slot and twin-dedup hides BT twins last — the raw-HID claim is
    // USB-only, so a BT instance is never the claimed device. Always false for
    // a USB-direct synthetic.
    bool bluetooth = false;
    // A raw-joystick-backed SDL pad the "Configure controls" page may remap.
    // False for synthetics and SDL-recognised game controllers, which use SDL's
    // own mapping and ignore any remap, so the page entry must not show.
    bool remappable = false;
    SlotLiveRates liveRates;

    // Stamped in AppModel::rebuild() from the matching UsbController via
    // reducer::slotPathFields. `pathSupported` is false for a pad the raw-HID
    // gateway can't claim (an Xbox/XInput pad), which hides the control.
    // Defaults are the inert "no controller" state.
    reducer::UsbPhase pathPhase = reducer::UsbPhase::Routed;
    reducer::PathChoice desiredPath = reducer::PathChoice::Standard;
    bool pathSupported = false;
    std::optional<reducer::DirectClaimFailure> directFailure;
    // A wireless receiver Dish reads directly while none of its controllers is
    // connected (reducer::modelCardFor): the card says it waits for one.
    bool waitingForController = false;
    // The slot can carry a binding. False for a receiver's card (reducer::modelCardFor), which
    // stands for the receiver and not for a pad and carries the path control only.
    bool bindable = true;

    // The raw-HID fast lane knows this model's report layout. Drives the
    // "Layout guessed" warn chip, which belongs on the Direct option card
    // because the risk exists only there. Always false for a Bluetooth pad.
    bool verifiedModel = false;

    // Controller audio. `micArmed` is "this slot's descriptor claims a
    // microphone" (route matched AND the per-binding toggle on) — the
    // condition for showing a mute control at all, because a mute over no
    // microphone is dead chrome. `micMuted` is the LOCAL mute truth
    // (MicMuteStore), shown unconditionally where armed: the pad's own lamp
    // may later be repainted by the host, but the app never reports a state it
    // did not decide.
    bool micArmed = false;
    bool micMuted = false;

    bool operator==(const ControllerSlot&) const = default;
};

struct RememberedWifi {
    QString id;
    QString name;
    QString ip;
    int udpPort = kDefaultUdpPort;
    int pairPort = kDefaultPairPort;
    int httpPort = kDefaultHttpPort;
    // Persisted so a remembered satellite that changes IP keeps its identity.
    QString machineId;
    // Optional non-IP hostname for manual connections so reconnects can
    // re-resolve if the host's IP changes (e.g. DHCP or Tailscale MagicDNS).
    QString hostname;
    // Auto-learned primary LAN NIC MAC address for zero-config Wake-on-LAN (D-101).
    QString macAddress;

    DiscoveredServer toDiscovered() const;
    QJsonObject toJson() const;
    static RememberedWifi fromJson(const QJsonObject& obj);
};

QJsonArray rememberedListToJson(const QList<RememberedWifi>& list);
QList<RememberedWifi> rememberedListFromJson(const QJsonArray& arr);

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
// Canonical Protocol v8 input policy badge labels (binding Errata C-06).
QString inputPolicyDisplayLabel(const QString& policy);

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

// A typed user-facing notification. `kind` is a free-form tag for callers that
// want to dedup or categorise; the renderer does not switch on it. A persistent
// banner the user can't dismiss sets `dismissible` false.
struct DishNotification {
    enum class Severity : std::uint8_t { Info, Success, Warn, Error };

    // kDurationPersistent keeps the toast up until NotificationQueue::dismiss.
    static constexpr int kDurationShortMs = 3'500;
    static constexpr int kDurationLongMs = 6'000;
    static constexpr int kDurationPersistent = 0;

    int id = 0;
    QString kind;
    Severity severity = Severity::Info;
    QString message;
    // Optional single action (e.g. Undo for D-91 bindings made by playing).
    // Empty `actionLabel` means no action button; `actionToken` correlates
    // clicks back to the registered handler without exposing callbacks to QML.
    QString actionLabel;
    QString actionToken;
    bool dismissible = true;
    int durationMs = kDurationShortMs;
};

} // namespace dish::models
