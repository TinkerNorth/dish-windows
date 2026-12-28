// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Encrypted UDP data-plane session to one satellite: a raw Winsock socket, the
// session key/token, and the heartbeat and receive threads. Streams only, since
// topology moved to REST. Crypto is delegated to core/wire/SessionCrypto, which
// is frozen byte-exact against the satellite.

#pragma once

#include "core/Bits.h"
#include "core/diagnostics/WireCounters.h"
#include "core/model/Protocol.h"
#include "core/model/Protocol7Wire.h"
#include "core/reducer/LatencyWindow.h"
#include "core/reducer/Reconcile.h"
#include "core/reducer/TouchpadRouting.h"
#include "core/thread/LatestValue.h"
#include "core/thread/MpscQueue.h"
#include "core/thread/Seqlock.h"
#include "core/thread/SpscRing.h"
#include "core/thread/TrackedMutex.h"
#include "core/thread/WorkerWake.h"

// Must precede any windows.h pull-in, which would otherwise drag in the older
// winsock.h and clash.
#include <winsock2.h>
#include <ws2tcpip.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace dish::net {

// sendReport() runs on the SDL input thread. Every other public call is expected
// on one owner thread (Qt main), but setConnectionParams MAY land on a live
// session for a proactive re-key, so materialMtx_ makes the swap atomic against
// both loops.
class SatelliteClient {
  public:
    // Aliases of core/model/Protocol.h, the single Qt-free source.
    static constexpr std::uint16_t kMsgInput = proto::kMsgInput;
    static constexpr std::uint16_t kMsgHeartbeatPing = proto::kMsgHeartbeat;
    static constexpr std::uint16_t kMsgHeartbeatAck = proto::kMsgHeartbeatAck;
    static constexpr std::uint16_t kMsgRumble = proto::kMsgRumble;
    static constexpr std::uint16_t kMsgMotion = proto::kMsgMotion;
    static constexpr std::uint16_t kMsgBattery = proto::kMsgBattery;
    static constexpr std::uint16_t kMsgTouchpad = proto::kMsgTouchpad;
    static constexpr std::uint16_t kMsgLightbar = proto::kMsgLightbar;
    static constexpr std::uint16_t kMsgSessionClose = proto::kMsgSessionClose;
    static constexpr std::uint16_t kMsgTriggerEffects = proto::kMsgTriggerEffects;
    static constexpr std::uint16_t kMsgPlayerLeds = proto::kMsgPlayerLeds;
    static constexpr std::uint16_t kMsgMicAudio = proto::kMsgMicAudio;
    static constexpr std::uint16_t kMsgSpeakerAudio = proto::kMsgSpeakerAudio;
    static constexpr std::uint16_t kMsgHapticAudio = proto::kMsgHapticAudio;
    static constexpr std::uint16_t kMsgMicLed = proto::kMsgMicLed;
    static constexpr std::uint16_t kMsgPointer = proto::kMsgPointer;
    static constexpr std::uint16_t kMsgPointerRefused = proto::kMsgPointerRefused;
    static constexpr std::uint16_t kMsgScreenState = proto::kMsgScreenState;
    static constexpr std::uint16_t kMsgKeyboard = proto::kMsgKeyboard;
    static constexpr std::uint16_t kMsgText = proto::kMsgText;
    static constexpr std::uint16_t kMsgPointerAbs = proto::kMsgPointerAbs;
    static constexpr std::uint16_t kMsgPointerRel = proto::kMsgPointerRel;
    static constexpr std::uint16_t kMsgTouch = proto::kMsgTouch;
    static constexpr std::uint16_t kMsgPen = proto::kMsgPen;
    static constexpr std::uint16_t kMsgClipboard = proto::kMsgClipboard;
    static constexpr std::uint16_t kMsgSessionMode = proto::kMsgSessionMode;

    // Carried in the REST descriptor's caps object.
    static constexpr std::uint16_t kCapAnalogTriggers = proto::kCapAnalogTriggers;
    static constexpr std::uint16_t kCapRumble = proto::kCapRumble;
    static constexpr std::uint16_t kCapMotion = proto::kCapMotion;
    static constexpr std::uint16_t kCapLightbar = proto::kCapLightbar;
    static constexpr std::uint16_t kCapTriggerEffects = proto::kCapTriggerEffects;
    static constexpr std::uint16_t kCapPlayerLeds = proto::kCapPlayerLeds;
    static constexpr std::uint16_t kCapMic = proto::kCapMic;
    static constexpr std::uint16_t kCapSpeaker = proto::kCapSpeaker;
    static constexpr std::uint16_t kCapHapticAudio = proto::kCapHapticAudio;
    static constexpr std::uint16_t kCapExtendedButtons = proto::kCapExtendedButtons;

    // Wire values, mirroring satellite/src/core/types.h.
    static constexpr std::uint8_t kBatteryLevelUnknown = 0xFF;
    static constexpr std::uint8_t kBatteryStatusUnknown = 0;
    static constexpr std::uint8_t kBatteryStatusDischarging = 1;
    static constexpr std::uint8_t kBatteryStatusCharging = 2;
    static constexpr std::uint8_t kBatteryStatusFull = 3;
    static constexpr std::uint8_t kBatteryStatusWired = 4;

    // Pinned to satellite types.h HEARTBEAT_INTERVAL_SEC / HEARTBEAT_MISS_MAX.
    static constexpr std::uint32_t kHeartbeatIntervalMs = 2000;
    static constexpr int kHeartbeatMissNotResponding = 2;
    static constexpr int kHeartbeatMissMax = 5;

    SatelliteClient();
    ~SatelliteClient();

    SatelliteClient(const SatelliteClient&) = delete;
    SatelliteClient& operator=(const SatelliteClient&) = delete;
    SatelliteClient(SatelliteClient&&) = delete;
    SatelliteClient& operator=(SatelliteClient&&) = delete;

    // Returns true on success. On failure the client is left closed.
    bool openSocket(const std::string& ip, int port);
    void closeSocket();

    // Takes the HKDF-derived session key, never the raw pairing key. Must be
    // called after every session PUT: the token and salt rotate there, and this
    // restarts both counters at 1, which is only safe against a fresh key.
    //
    // `settledProtocolVersion` is the version the satellite echoed for THIS
    // session, not the version this client offered — a pre-versioning satellite
    // ignores the offer and answers 1. It keys the 0x000C frame shape, so it
    // rotates with the token rather than being set once: passing our own
    // version by reflex is exactly the bug that would send 19-byte frames to a
    // 16-byte decoder.
    void setConnectionParams(const std::array<std::uint8_t, 4>& token,
                             const std::array<std::uint8_t, 32>& key, int settledProtocolVersion);

    // The version in force for the live session; proto::kProtocolVersionMin
    // until the first setConnectionParams.
    int settledProtocolVersion() const {
        return settledProtocolVersion_.load(std::memory_order_relaxed);
    }

    // Hot path: called directly from the SDL input thread. `extButtons` is the
    // protocol 4 word (proto::kExtButton*); it leaves only on a session settled
    // at 4, as the shape of the frame keys on the settled version.
    void sendReport(int controllerIndex, std::uint16_t buttons, std::uint8_t lt, std::uint8_t rt,
                    std::int16_t lx, std::int16_t ly, std::int16_t rx, std::int16_t ry,
                    std::uint32_t extButtons);

    // `base` with `cap` set when `has` holds; the capability words are std::uint16_t, which an
    // OR would promote to int.
    static std::uint16_t withCapability(std::uint16_t base, std::uint16_t cap, bool has) {
        return has ? bits::low16(bits::u32(base) | bits::u32(cap)) : base;
    }

    static std::uint16_t withLightbarCapability(std::uint16_t base, bool hasLightbar) {
        return withCapability(base, kCapLightbar, hasLightbar);
    }

    static std::uint16_t withMotionCapability(std::uint16_t base, bool hasMotion) {
        return withCapability(base, kCapMotion, hasMotion);
    }

    static std::uint16_t withRumbleCapability(std::uint16_t base, bool hasRumble) {
        return withCapability(base, kCapRumble, hasRumble);
    }

    // Protocol 2. These advertise an ACTUATOR, not a pad feature: the satellite
    // gates 0x0010 / 0x0011 on them, so a slot that cannot land the report must
    // not set the bit or the host's effect goes into a hole.
    static std::uint16_t withTriggerEffectsCapability(std::uint16_t base, bool hasTriggerEffects) {
        return withCapability(base, kCapTriggerEffects, hasTriggerEffects);
    }

    static std::uint16_t withPlayerLedsCapability(std::uint16_t base, bool hasPlayerLeds) {
        return withCapability(base, kCapPlayerLeds, hasPlayerLeds);
    }

    // Controller audio. Same actuator/source rule: kCapMic promises the client
    // sources 0x0012 (and lands the 0x0014 lamp, which rides it), kCapSpeaker
    // that it plays 0x0013. Independent directions — the fold sets each only
    // where the matching audio route exists (core/reducer/FeedbackRouting.h).
    static std::uint16_t withMicCapability(std::uint16_t base, bool hasMic) {
        return withCapability(base, kCapMic, hasMic);
    }

    static std::uint16_t withSpeakerCapability(std::uint16_t base, bool hasSpeaker) {
        return withCapability(base, kCapSpeaker, hasSpeaker);
    }

    // Protocol 3. kCapHapticAudio promises the client plays 0x0015 into the
    // pad's own actuator lanes; without it the host reduces those lanes to
    // 0x0009 rumble, so the bit is set only where the 4-channel route exists.
    static std::uint16_t withHapticAudioCapability(std::uint16_t base, bool hasHapticAudio) {
        return withCapability(base, kCapHapticAudio, hasHapticAudio);
    }

    // Protocol 4. The house rule again: the bit says this pad SOURCES the
    // extended-buttons word, so only a slot whose input has one of those
    // buttons sets it.
    static std::uint16_t withExtendedButtonsCapability(std::uint16_t base,
                                                       bool hasExtendedButtons) {
        return withCapability(base, kCapExtendedButtons, hasExtendedButtons);
    }

    // Axes are the satellite's right-handed frame (+X right, +Y up, +Z toward
    // player); SDL already applies the manufacturer rotation for HIDAPI pads, so
    // samples arrive in that frame. Scale: gyro LSB = 2000/32767 deg/s, accel LSB
    // = 4/32767 g. `timestampDeltaUs` is 0 on the controller's first packet.
    void sendMotion(int controllerIndex, std::int16_t gyroX, std::int16_t gyroY, std::int16_t gyroZ,
                    std::int16_t accelX, std::int16_t accelY, std::int16_t accelZ,
                    std::uint32_t timestampDeltaUs);

    // `level` is 0..100 or kBatteryLevelUnknown; `status` a kBatteryStatus*.
    void sendBattery(int controllerIndex, std::uint8_t level, std::uint8_t status);

    // `eventTimeMs` is the sender-side uptime stamp; the host's mouse-mode timing
    // depends on it, so it is not optional. Coordinates are normalised int16.
    // `rightPressed` and `scrollV` are the POINTER frame's (protocol 2); a v1
    // session has nowhere to put them and drops them.
    void sendTouchpad(int controllerIndex, bool finger0Active, std::uint8_t finger0Id,
                      std::int16_t finger0X, std::int16_t finger0Y, bool finger1Active,
                      std::uint8_t finger1Id, std::int16_t finger1X, std::int16_t finger1Y,
                      bool buttonPressed, std::uint32_t eventTimeMs, bool rightPressed = false,
                      std::int16_t scrollV = 0);

    // MSG_MIC_AUDIO: ctrlIdx(1) + seq(u16 BE) + exactly one 20 ms Opus packet.
    // `seq` wraps and exists only for the receiver's gap detection and
    // late-drop; the caller advances it once per encoded frame. An empty packet
    // is malformed by contract (a DTX silence frame is a 1-byte packet, not an
    // empty one) and is refused here, as is a packet the datagram ceiling
    // cannot carry. Returns false when nothing was sent.
    bool sendMicAudio(int controllerIndex, std::uint16_t seq, const std::uint8_t* opus,
                      std::size_t opusLen);

    // The 3-byte header both audio messages carry ahead of their Opus bytes,
    // big-endian unlike the LE up-stream payloads: it mirrors the satellite's
    // own encodeAudioFrameHeader (core/types.h). Explicit shifts keep it
    // host-byte-order-independent.
    static std::array<std::uint8_t, 3> encodeAudioFrameHeader(std::uint8_t controllerIndex,
                                                              std::uint16_t seq);

    // MSG_MOTION inner payload, after the 4-byte type+length header: ctrlIdx +
    // 6×i16 + u32, little-endian to match the satellite's decodeMotionReport.
    static std::array<std::uint8_t, 17>
    encodeMotionPayload(std::uint8_t controllerIndex, std::int16_t gyroX, std::int16_t gyroY,
                        std::int16_t gyroZ, std::int16_t accelX, std::int16_t accelY,
                        std::int16_t accelZ, std::uint32_t timestampDeltaUs);

    // ctrlIdx + level + status.
    static std::array<std::uint8_t, 3>
    encodeBatteryPayload(std::uint8_t controllerIndex, std::uint8_t level, std::uint8_t status);

    // ctrlIdx(1) + flags(1) + f0(id1 x2 y2) + f1(id1 x2 y2) + eventTimeMs(u32),
    // little-endian. flags bit0 = finger0 active, bit1 = finger1, bit2 = button.
    // The 15 bytes after ctrlIdx match satellite types.h::TouchpadReport.
    static std::array<std::uint8_t, 16>
    encodeTouchpadPayload(std::uint8_t controllerIndex, bool finger0Active, std::uint8_t finger0Id,
                          std::int16_t finger0X, std::int16_t finger0Y, bool finger1Active,
                          std::uint8_t finger1Id, std::int16_t finger1X, std::int16_t finger1Y,
                          bool buttonPressed, std::uint32_t eventTimeMs);

    // Protocol 2's POINTER frame on the same opcode: ctrlIdx(1) +
    // fingerFlags(1) + buttons(1) + f0(id1 x2 y2) + f1(id1 x2 y2) +
    // eventTimeMs(u32) + scrollV(i16), little-endian. The click that was
    // flags bit2 in v1 is buttons bit0 here.
    static std::array<std::uint8_t, 19> encodePointerPayload(std::uint8_t controllerIndex,
                                                             const reducer::TouchpadForward& f);

    // Protocol 5 session-scoped MSG_POINTER (0x0016): 18-byte TouchpadReportV2
    // with NO ctrlIdx byte.
    static std::array<std::uint8_t, 18>
    encodeSessionPointerPayload(const reducer::TouchpadForward& f);

    // Sends a session-scoped pointer frame on sessions settled at protocol >= 5.
    // Returns false when the settled protocol is below 5 or sendEncrypted fails.
    bool sendSessionPointer(const reducer::TouchpadForward& f);

    // Protocol 7 input, clipboard, and session-mode senders (all lock-free,
    // zero heap allocation; return false on settled sessions < 7).
    bool sendSessionPointerV7(const reducer::TouchpadForward& f, std::int16_t scrollH,
                              std::uint32_t eventTimeUs);
    bool sendKeyboard(const proto7::KeyboardEvent& ev);
    bool sendText(std::uint16_t seq, const std::uint8_t* utf8, std::size_t utf8Len);
    bool sendPointerAbs(const proto7::PointerAbsEvent& ev);
    bool sendPointerRel(const proto7::PointerRelEvent& ev);
    bool sendTouch(const proto7::TouchContact* contacts, std::size_t count,
                   std::uint8_t displayTarget = 0U);
    bool sendPen(const proto7::PenEvent& ev);
    bool sendClipboardChunk(const proto7::ClipboardChunk& chunk);
    bool sendSessionMode(const proto7::SessionModeMessage& msg);

    using ClipboardHandler = std::function<void(const proto7::ClipboardChunk&)>;
    void setClipboardHandler(ClipboardHandler handler);
    using SessionModeHandler = std::function<void(const proto7::SessionModeMessage&)>;
    void setSessionModeHandler(SessionModeHandler handler);

    // MSG_INPUT, sized by the settled version: ctrlIdx(1) + the 12-byte XUSB
    // report, then from protocol 4 the extended-buttons word (u32 LE). A fixed
    // record rather than a vector, because sendReport is the hot path.
    static constexpr std::size_t kInputFrameMaxBytes =
        1 + static_cast<std::size_t>(proto::kInputExtendedPayloadBytes);
    struct InputFrame {
        std::array<std::uint8_t, kInputFrameMaxBytes> bytes{};
        std::size_t length = 0;
    };
    static InputFrame encodeInputPayload(int settledVersion, std::uint8_t controllerIndex,
                                         std::uint16_t buttons, std::uint8_t lt, std::uint8_t rt,
                                         std::int16_t lx, std::int16_t ly, std::int16_t rx,
                                         std::int16_t ry, std::uint32_t extButtons);

    struct TriggerEffectsMessage {
        int controllerIndex = 0;
        // The game's own DualSense effect blocks, left then right, forwarded
        // verbatim by the satellite. Never interpreted here: byte 0 of each is
        // the effect mode and the remaining ten are its parameters, and a
        // client that "understood" them would be guessing at firmware.
        std::array<std::uint8_t, proto::kTriggerEffectBlockBytes> left{};
        std::array<std::uint8_t, proto::kTriggerEffectBlockBytes> right{};
    };

    using TriggerEffectsHandler = std::function<void(const TriggerEffectsMessage&)>;
    void setTriggerEffectsHandler(TriggerEffectsHandler handler);

    static constexpr std::size_t kTriggerEffectsPayloadLen =
        1 + static_cast<std::size_t>(proto::kTriggerEffectsPayloadBytes);

    // Header already stripped. Fixed 23 bytes: ctrlIdx(1) + left(11) + right(11).
    static std::optional<TriggerEffectsMessage>
    parseTriggerEffectsMessage(const std::uint8_t* payload, std::size_t len);

    struct PlayerLedsMessage {
        int controllerIndex = 0;
        std::uint8_t ledMask = 0; // bit 0 = leftmost LED
    };

    using PlayerLedsHandler = std::function<void(const PlayerLedsMessage&)>;
    void setPlayerLedsHandler(PlayerLedsHandler handler);

    static constexpr std::size_t kPlayerLedsPayloadLen = 2;

    // Header already stripped. Fixed 2 bytes: ctrlIdx(1) + ledMask(1).
    static std::optional<PlayerLedsMessage> parsePlayerLedsMessage(const std::uint8_t* payload,
                                                                   std::size_t len);

    struct SpeakerAudioMessage {
        int controllerIndex = 0;
        std::uint16_t seq = 0;
        // One Opus packet, borrowed from the receive buffer: valid only for the
        // duration of the handler call, so a consumer that queues must copy.
        // Opus packets are self-delimiting, so the length IS the packet.
        const std::uint8_t* opus = nullptr;
        std::size_t opusLen = 0;
    };

    using SpeakerAudioHandler = std::function<void(const SpeakerAudioMessage&)>;
    void setSpeakerAudioHandler(SpeakerAudioHandler handler);

    // kMsgHapticAudio has the speaker message's exact shape (one stereo Opus
    // packet behind ctrlIdx + seq), so it shares the struct, the parser and
    // the borrowing contract; only the handler differs.
    using HapticAudioHandler = std::function<void(const SpeakerAudioMessage&)>;
    void setHapticAudioHandler(HapticAudioHandler handler);

    // Header already stripped. Floor kAudioWireMinPayloadLen (header + at least
    // one Opus byte); everything past the header is the packet.
    static constexpr std::size_t kAudioWireMinPayloadLen =
        static_cast<std::size_t>(proto::kAudioWireMinPayloadBytes);
    static std::optional<SpeakerAudioMessage> parseSpeakerAudioMessage(const std::uint8_t* payload,
                                                                       std::size_t len);

    struct MicLedMessage {
        int controllerIndex = 0;
        std::uint8_t state = 0; // proto::kMicLedState*
    };

    using MicLedHandler = std::function<void(const MicLedMessage&)>;
    void setMicLedHandler(MicLedHandler handler);

    // Header already stripped. Exactly 2 bytes — ctrlIdx(1) + state(1) — and
    // the state must be a known kMicLedState*: an unknown lamp mode can only
    // come from a host speaking something we do not, so it is dropped rather
    // than guessed at (the same rule as the satellite's own decoder).
    static constexpr std::size_t kMicLedPayloadLen = 2;
    static std::optional<MicLedMessage> parseMicLedMessage(const std::uint8_t* payload,
                                                           std::size_t len);

    struct RumbleMessage {
        int controllerIndex = 0;
        std::uint16_t strongMagnitude = 0;
        std::uint16_t weakMagnitude = 0;
        std::uint16_t durationMs = 0;
    };

    using RumbleHandler = std::function<void(const RumbleMessage&)>;
    void setRumbleHandler(RumbleHandler handler);

    static constexpr std::size_t kRumblePayloadLen = 7;

    // Header already stripped. Fixed 7 bytes: ctrlIdx(1) strong(2) weak(2)
    // durMs(2), big-endian unlike the LE up-stream payloads.
    static std::optional<RumbleMessage> parseRumbleMessage(const std::uint8_t* payload,
                                                           std::size_t len);

    struct LightbarMessage {
        int controllerIndex = 0;
        std::uint8_t r = 0;
        std::uint8_t g = 0;
        std::uint8_t b = 0;
    };

    using LightbarHandler = std::function<void(const LightbarMessage&)>;
    void setLightbarHandler(LightbarHandler handler);

    // ctrlIdx + r + g + b.
    static std::optional<LightbarMessage> parseLightbarMessage(const std::uint8_t* payload,
                                                               std::size_t len);

    // backendAvailable(1) + totalActiveControllers(1) + epoch(u16 BE) +
    // activeBitmap(u16 BE). Byte 0 (`backendAvailable`) carries the lazy
    // bus-open state (`isBusOpen()`), which is false while idle.
    using HeartbeatAck = proto::HeartbeatAckFields;

    // nullopt for a short payload, which is the bare ack an older server sends:
    // it still counts for liveness but carries nothing to reconcile against.
    static std::optional<HeartbeatAck> parseHeartbeatAck(const std::uint8_t* payload,
                                                         std::size_t len);

    // Invoked on the receive thread.
    using HeartbeatAckHandler = std::function<void(const HeartbeatAck&)>;
    void setHeartbeatAckHandler(HeartbeatAckHandler handler);

    // Invoked on the receive thread with the proto::kCloseReason* byte, which the
    // session maps to a teardown action.
    using CloseHandler = std::function<void(std::uint8_t reason)>;
    void setCloseHandler(CloseHandler handler);

    // Protocol 5 MSG_POINTER_REFUSED (0x0017): 1-byte state (1=refused, 0=cleared).
    struct PointerRefusedMessage {
        bool refused = false;
    };
    static constexpr std::size_t kPointerRefusedPayloadLen =
        static_cast<std::size_t>(proto::kPointerRefusedPayloadBytes);
    static std::optional<PointerRefusedMessage>
    parsePointerRefusedMessage(const std::uint8_t* payload, std::size_t len);
    using PointerRefusedHandler = std::function<void(const PointerRefusedMessage&)>;
    void setPointerRefusedHandler(PointerRefusedHandler handler);
    bool pointerRefused() const { return pointerRefused_.load(std::memory_order_relaxed); }

    // Protocol 6 MSG_SCREEN_STATE (0x0018): 4-byte BE screenEpoch.
    struct ScreenStateMessage {
        std::uint32_t epoch = 0;
    };
    static constexpr std::size_t kScreenEpochPayloadLen =
        static_cast<std::size_t>(proto::kScreenEpochPayloadBytes);
    static std::optional<ScreenStateMessage> parseScreenStateMessage(const std::uint8_t* payload,
                                                                     std::size_t len);
    static std::array<std::uint8_t, kScreenEpochPayloadLen>
    encodeScreenHeartbeatPayload(std::uint32_t epoch);
    using ScreenStateHandler = std::function<void(const ScreenStateMessage&)>;
    void setScreenStateHandler(ScreenStateHandler handler);
    // When `carryEpoch` is true on a session settled at protocol >= 6, HEARTBEAT
    // (0x0002) carries the 4-byte BE screenEpoch so a lost 0x0018 notice heals
    // within one heartbeat interval.
    void setScreenHeartbeatEpoch(bool carryEpoch, std::uint32_t epoch);
    std::optional<std::uint32_t> latestScreenEpoch() const;

    void startHeartbeat();
    void stopHeartbeat();
    void startReceiveLoop();
    void stopReceiveLoop();

    bool isOpen() const { return sock_.load(std::memory_order_acquire) != INVALID_SOCKET; }
    bool isAlive() const { return connectionAlive_.load(std::memory_order_relaxed); }
    int missedAcks() const { return missedAcks_.load(std::memory_order_relaxed); }
    // Atomic snapshot of the latest enriched heartbeat ack (nullopt until the
    // first enriched ack lands, and reset to nullopt on close/reset). Prefer
    // this over the individual accessors below whenever two fields must come
    // from the same ack without torn reads.
    std::optional<HeartbeatAck> latestHeartbeatAck() const {
        return proto::unpackHeartbeatAck(latestAck_.load(std::memory_order_acquire));
    }
    // Poll alternatives to the ack handler. -1 until the first enriched ack.
    std::int32_t serverEpoch() const {
        const auto ack = latestHeartbeatAck();
        if (!ack.has_value()) { return -1; }
        return static_cast<std::int32_t>(ack->epoch);
    }
    std::int32_t serverBitmap() const {
        const auto ack = latestHeartbeatAck();
        if (!ack.has_value()) { return -1; }
        return static_cast<std::int32_t>(ack->activeBitmap);
    }
    std::int8_t backendAvailable() const {
        const auto ack = latestHeartbeatAck();
        if (!ack.has_value()) { return -1; }
        return ack->backendAvailable ? std::int8_t{1} : std::int8_t{0};
    }
    std::int8_t activeControllerCount() const {
        const auto ack = latestHeartbeatAck();
        if (!ack.has_value()) { return -1; }
        return static_cast<std::int8_t>(ack->totalActiveControllers);
    }
    // -1 if no SESSION_CLOSE arrived. Non-negative is terminal immediately, so
    // the alive-poll need not wait out the heartbeat death count.
    std::int32_t sessionCloseReason() const {
        return sessionCloseReason_.load(std::memory_order_relaxed);
    }
    // The next counter value, for the proactive re-PUT guard. Clamped rather than
    // truncated so that past exhaustion the poll keeps reading "re-PUT needed"
    // instead of wrapping back under the threshold.
    std::uint32_t sendCounter() const {
        return reducer::clampedSendCounter(sendCounter_.load(std::memory_order_relaxed));
    }

    // Datagrams dropped because the socket's send buffer was full: the socket never blocks, so a
    // burst the network cannot take is dropped, as the network itself would.
    std::uint64_t softDrops() const { return softDrops_.load(std::memory_order_relaxed); }

    // Half the median of the sliding heartbeat-RTT window. Zeroed by
    // setConnectionParams so the readout always answers the current session.
    // Polled from the main thread; samples land on the receive thread.
    struct LatencySnapshot {
        double oneWayMs = 0.0;
        int samples = 0;
    };
    LatencySnapshot latencySnapshot() const;

    // The same window's round trips for the diagnostics page, emptied with it.
    reducer::LatencySummary latencySummary() const;

    // What this session put on the wire and what came back, per message kind, for the support
    // report. Counted by every sending thread and the receive thread with one relaxed add each.
    diagnostics::WireCounts wireCounts() const { return wireCounters_.counts(); }

  private:
    // Test-only seam to park the send counter near exhaustion.
    friend class SatelliteClientTestAccess;

    // False when nothing went on the wire: no socket, counter exhausted, a re-key
    // under way, the AEAD refused, a full send buffer, or the payload is over the
    // datagram ceiling (the one-time logged refusal — see the guard in the definition).
    bool sendEncrypted(std::uint16_t msgType, const std::uint8_t* payload, std::size_t len);
    void heartbeatLoop();
    void receiveLoop();
    // Copies the datagram to the stack and opens it there; the receive loop opens its own buffer
    // in place.
    void processIncoming(const std::uint8_t* buf, std::size_t n);
    void processIncomingInPlace(std::uint8_t* buf, std::size_t n);

    struct Material {
        std::array<std::uint8_t, 4> token{};
        std::array<std::uint8_t, 32> key{};
    };
    // False on a torn read, a re-key being written; `generation` is the write it came from.
    bool readMaterial(Material& out, std::uint32_t& generation) const;
    bool decryptIncoming(std::uint8_t* buf, std::size_t n, unsigned long long& plainLen);
    void dispatchIncoming(std::uint16_t msgType, const std::uint8_t* body, std::size_t bodyLen);
    void recordAckLatency();
    void onHeartbeatAck(const std::uint8_t* body, std::size_t bodyLen);
    void onSessionClose(const std::uint8_t* body, std::size_t bodyLen);
    void onPointerRefused(const std::uint8_t* body, std::size_t bodyLen);
    void onScreenState(const std::uint8_t* body, std::size_t bodyLen);
    void onClipboard(const std::uint8_t* body, std::size_t bodyLen);
    void onSessionMode(const std::uint8_t* body, std::size_t bodyLen);
    void startTxLoop();
    void stopTxLoop();
    void txLoop();
    void sealAndSendOnTx(std::uint32_t generation, std::uint16_t msgType,
                         const std::uint8_t* payload, std::size_t len);
    // Moves the receive thread's round trips into the window. Caller holds latencyMtx_.
    void drainLatencySamplesLocked() const;

    struct TxPacket {
        std::uint32_t generation = 0;
        std::uint16_t msgType = 0;
        std::uint16_t len = 0;
        std::array<std::uint8_t, proto::kUdpMaxInnerPayloadBytes> payload{};
    };
    static constexpr std::size_t kTxQueueCapacity = 4096;
    using TxQueue = thread::MpscQueue<TxPacket, kTxQueueCapacity>;

    std::atomic<SOCKET> sock_{INVALID_SOCKET};
    sockaddr_in dest_{};
    void* qwaveModule_ = nullptr;
    void* qosHandle_ = nullptr;
    std::uint32_t qosFlowId_ = 0U;
    // Session material: written by a re-key under materialMtx_, copied out by the dedicated
    // sender thread and the receive thread through the seqlock. Producers stamp the current
    // material generation when pushing into txQueue_; the single sender thread drops any entry
    // whose generation no longer matches, so a re-key boundary never mixes keys and counters.
    thread::TrackedMutex materialMtx_{"satellite.material"};
    thread::Seqlock materialSeq_;
    thread::AtomicWords<Material> material_;
    // 64-bit so exhaustion parks the sender silent rather than wrapping the
    // 32-bit wire field into nonce reuse.
    std::atomic<std::uint64_t> sendCounter_{1};
    // Lock-free MPSC outbound ring drained solely by txThread_ (MMCSS Games priority),
    // eliminating any spinlock or priority inversion across AEAD + sendto() on SdlInput,
    // UsbReader, AudioCapture, Heartbeat, and Gui threads. Allocated once for the full
    // lifetime of SatelliteClient so concurrent sendEncrypted() can never race closeSocket().
    std::unique_ptr<TxQueue> txQueue_ = std::make_unique<TxQueue>();
    thread::WorkerWake txWake_;
    std::atomic<bool> txRunning_{false};
    std::atomic<bool> txStopping_{false};
    std::thread txThread_;
    std::atomic<std::uint64_t> softDrops_{0};
    // Hot path: a relaxed add per datagram sent and per message dispatched, never a lock.
    diagnostics::WireCounters wireCounters_;
    // The receive thread's replay guard: the material generation it belongs to (high word) and the
    // last accepted counter (low word, 0 lets the first packet in). A re-key stores its own
    // generation with counter 0; only the receive thread advances it.
    std::atomic<std::uint64_t> recvMark_{0};

    std::atomic<bool> heartbeatRunning_{false};
    std::atomic<bool> ackRunning_{false};
    thread::WorkerWake heartbeatWake_;
    SOCKET rxWakeSock_ = INVALID_SOCKET;
    std::thread heartbeatThread_;
    std::thread ackThread_;

    void initRxWakeSocket();
    void closeRxWakeSocket();
    void signalRxWake() noexcept;
    void drainRxWake() noexcept;

    // µs stamp of the in-flight heartbeat ping, 0 for none. Armed on the
    // heartbeat thread, consumed on the receive thread via exchange(0). Per
    // client, so concurrent satellites cannot cross-pair a ping with another's
    // ack.
    std::atomic<std::int64_t> pingSentUs_{0};
    // Round trips go from the receive thread to the readers through the ring; the window belongs
    // to the readers, under latencyMtx_.
    mutable thread::SpscRing<double, 16> latencySamples_;
    mutable thread::TrackedMutex latencyMtx_{"satellite.latency"};
    mutable reducer::LatencyWindow latencyWindow_;

    std::atomic<int> missedAcks_{0};
    std::atomic<bool> connectionAlive_{true};
    // Single packed enriched ack word (proto::packHeartbeatAck / unpackHeartbeatAck);
    // 0 until the first enriched ack and on close/reset.
    std::atomic<std::uint64_t> latestAck_{0};
    std::atomic<std::int32_t> sessionCloseReason_{-1};
    std::atomic<bool> pointerRefused_{false};
    // Bit 63 = present/enabled; low 32 bits = screenEpoch (protocol 6).
    static constexpr std::uint64_t kScreenEpochActiveBit = std::uint64_t{1} << 63U;
    std::atomic<std::uint64_t> screenHeartbeatEpoch_{0};
    std::atomic<std::uint64_t> latestScreenEpoch_{0};

    // Every handler the receive thread calls. The setters edit their own copy under handlersMtx_
    // and hand the receive thread a fresh immutable one, which it takes before its next message.
    struct Handlers {
        RumbleHandler rumble;
        LightbarHandler lightbar;
        TriggerEffectsHandler triggerEffects;
        PlayerLedsHandler playerLeds;
        SpeakerAudioHandler speakerAudio;
        HapticAudioHandler hapticAudio;
        MicLedHandler micLed;
        HeartbeatAckHandler ack;
        CloseHandler close;
        PointerRefusedHandler pointerRefused;
        ScreenStateHandler screenState;
        ClipboardHandler clipboard;
        SessionModeHandler sessionMode;
    };
    template <typename Edit> void editHandlers(Edit&& edit);
    thread::TrackedMutex handlersMtx_{"satellite.handlers"};
    Handlers handlersDraft_;
    thread::LatestValue<const Handlers> handlersBox_;
    // The receive thread's own.
    std::unique_ptr<const Handlers> handlers_ = std::make_unique<const Handlers>();
    // One log line per client for an oversize send, not one per frame: at 50
    // audio frames a second a misconfigured caller would otherwise turn one
    // mistake into a log flood.
    std::atomic<bool> oversizeSendLogged_{false};

    // Read on the input thread (frame selection) and written on the owner
    // thread (a re-PUT), so it is atomic rather than guarded by materialMtx_:
    // the hot path must not take a lock to pick a frame shape, and a stale read
    // across a re-key can only cost one mis-shaped packet, which the receiver
    // disambiguates by length anyway.
    std::atomic<int> settledProtocolVersion_{proto::kProtocolVersionMin};
};

} // namespace dish::net
