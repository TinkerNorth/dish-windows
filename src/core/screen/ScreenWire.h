// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Protocol 6 media lane wire format (satellite/docs/contract.md §The media lane).
// Pure, non-allocating big-endian encoders/decoders and Reed-Solomon shard planner,
// including the 40-byte M7/M8 REPORT with echoArrivalUs and decode10us.

#pragma once

#include "core/Bits.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace dish::screen {

inline constexpr std::size_t kMediaClearHeaderBytes = 12;
inline constexpr std::size_t kMediaTagBytes = 16;
inline constexpr std::size_t kMediaOverheadBytes = kMediaClearHeaderBytes + kMediaTagBytes;
inline constexpr std::size_t kMediaDatagramStartBytes = 1200;
inline constexpr std::size_t kMediaDatagramMaxBytes = 1472;
inline constexpr std::size_t kMediaInnerMaxBytes = kMediaDatagramMaxBytes - kMediaOverheadBytes;

inline constexpr std::size_t kVideoHeaderBytes = 32;
inline constexpr std::size_t kAudioHeaderBytes = 16;
inline constexpr std::size_t kProbeTokenBytes = 8;
inline constexpr std::size_t kProbeMinBytes = 4 + kProbeTokenBytes;
inline constexpr std::size_t kPongBytes = 32;
inline constexpr std::size_t kIdleBytes = 12;
inline constexpr std::size_t kEndBytes = 4;
inline constexpr std::size_t kCursorHeaderBytes = 12;
inline constexpr std::size_t kCursorShapeHeaderBytes = 6;
inline constexpr std::size_t kPingBytes = 16;
inline constexpr std::size_t kProbeAckBytes = 6 + kProbeTokenBytes;
inline constexpr std::size_t kReportFixedBytes = 40;
inline constexpr std::size_t kReportTimingBytes = 12;
inline constexpr std::size_t kReportGapBytes = 4;
inline constexpr std::size_t kReportMaxTimings = 4;

inline constexpr std::uint32_t kShardLimitStart = 1140;
inline constexpr std::uint32_t kShardLimitProbed = 1412;
inline constexpr std::uint32_t kMaxDataShards = 4096;
inline constexpr std::uint32_t kMaxBlockDataShards = 128;
inline constexpr std::uint32_t kMaxBlocks = kMaxDataShards / kMaxBlockDataShards;       // 32
inline constexpr std::uint32_t kMaxFrameBytesLimit = kMaxDataShards * kShardLimitStart; // 4,669,440

inline constexpr std::size_t kReportMaxNeeded = kMaxBlocks;
inline constexpr std::size_t kReportMaxBytes = kReportFixedBytes +
                                               (kReportMaxTimings * kReportTimingBytes) +
                                               kReportGapBytes + kReportMaxNeeded;

static_assert(kMediaOverheadBytes + kVideoHeaderBytes + kShardLimitStart ==
              kMediaDatagramStartBytes);
static_assert(kMediaOverheadBytes + kVideoHeaderBytes + kShardLimitProbed ==
              kMediaDatagramMaxBytes);

// Message kinds; high bit (0x80) marks client -> host.
inline constexpr std::uint8_t kKindVideo = 0x01;
inline constexpr std::uint8_t kKindAudio = 0x02;
inline constexpr std::uint8_t kKindProbe = 0x03;
inline constexpr std::uint8_t kKindPong = 0x04;
inline constexpr std::uint8_t kKindIdle = 0x05;
inline constexpr std::uint8_t kKindEnd = 0x06;
inline constexpr std::uint8_t kKindCursor = 0x07;
inline constexpr std::uint8_t kKindPing = 0x81;
inline constexpr std::uint8_t kKindReport = 0x82;
inline constexpr std::uint8_t kKindProbeAck = 0x83;

inline constexpr std::uint8_t kVideoFlagKeyframe = 0x01;
inline constexpr std::uint8_t kVideoFlagRepair = 0x02;
inline constexpr std::uint8_t kVideoFlagHdr10 = 0x04;
inline constexpr std::uint8_t kVideoFlagChroma444 = 0x08;
inline constexpr std::uint8_t kVideoFlagFecGf16 = 0x10;
inline constexpr std::uint8_t kVideoFlagIntraOnly = 0x20;
inline constexpr std::uint8_t kCursorFlagVisible = 0x01;
inline constexpr std::uint8_t kCursorFlagHasShape = 0x02;
inline constexpr std::uint8_t kCursorFlagStandardShape = 0x04;
inline constexpr std::uint8_t kAudioFlagRedundant = 0x01;
inline constexpr std::uint8_t kAudioFlagPcm16 = 0x02;
inline constexpr std::uint8_t kAudioFlagChShift = 2U;
inline constexpr std::uint8_t kAudioFlagChMask = 0x0CU;
inline constexpr std::uint8_t kAudioChTagNegotiated = 0U;
inline constexpr std::uint8_t kAudioChTag20 = 1U;
inline constexpr std::uint8_t kAudioChTag51 = 2U;
inline constexpr std::uint8_t kAudioChTag71 = 3U;

inline constexpr std::uint8_t audioChannelsFromFlags(std::uint8_t flags,
                                                     std::uint8_t fallback) noexcept {
    const auto tag = static_cast<std::uint8_t>(
        (static_cast<unsigned int>(flags) & static_cast<unsigned int>(kAudioFlagChMask)) >>
        kAudioFlagChShift);
    switch (tag) {
    case kAudioChTag20:
        return 2U;
    case kAudioChTag51:
        return 6U;
    case kAudioChTag71:
        return 8U;
    case kAudioChTagNegotiated:
    default:
        return (fallback == 6U || fallback == 8U) ? fallback : 2U;
    }
}

inline constexpr std::uint8_t audioFlagsForChannels(std::uint8_t channels) noexcept {
    if (channels == 8U) { return static_cast<std::uint8_t>(kAudioChTag71 << kAudioFlagChShift); }
    if (channels == 6U) { return static_cast<std::uint8_t>(kAudioChTag51 << kAudioFlagChShift); }
    if (channels == 2U) { return static_cast<std::uint8_t>(kAudioChTag20 << kAudioFlagChShift); }
    return 0U;
}
inline constexpr std::uint8_t kReportFlagGap = 0x01;
inline constexpr std::uint8_t kReportFlagNeedKeyframe = 0x02;
inline constexpr std::uint8_t kReportFlagBehind = 0x04;
inline constexpr std::uint16_t kReportFieldSaturated = 0xFFFFU;
inline constexpr std::uint8_t kIdleStateUnchanged = 0;
inline constexpr std::uint8_t kIdleStateBlocked = 1;

// Protocol 7 standard cursor shapes carried in byte 12 when
// kCursorFlagStandardShape is set and kCursorFlagHasShape is clear.
enum class StandardCursorShape : std::uint8_t {
    Custom = 0,
    Arrow = 1,
    IBeam = 2,
    Hand = 3,
    Wait = 4,
    Crosshair = 5,
    ResizeNS = 6,
    ResizeEW = 7,
    ResizeNESW = 8,
    ResizeNWSE = 9,
    Move = 10,
    NotAllowed = 11,
};

// Sound constants: 48 kHz 5 ms Opus packets (240 frames/channel), supporting
// 2.0 stereo, 5.1 surround (6 ch), and 7.1 surround (8 ch).
inline constexpr std::uint32_t kSoundRateHz = 48000;
inline constexpr std::uint32_t kSoundChannels = 2;
inline constexpr std::uint32_t kSoundMaxChannels = 8;
inline constexpr std::uint32_t kSoundPacketUs = 5000;
inline constexpr std::uint32_t kSoundPacketFrames = (kSoundRateHz * kSoundPacketUs) / 1'000'000U;

enum class MediaCipher : std::uint8_t { ChaCha20Poly1305, Aes256Gcm };

inline constexpr std::string_view mediaCipherName(MediaCipher cipher) noexcept {
    return cipher == MediaCipher::Aes256Gcm ? "aes256gcm" : "chacha20poly1305";
}

inline constexpr bool parseMediaCipher(std::string_view name, MediaCipher& out) noexcept {
    if (name == "aes256gcm") {
        out = MediaCipher::Aes256Gcm;
        return true;
    }
    if (name == "chacha20poly1305") {
        out = MediaCipher::ChaCha20Poly1305;
        return true;
    }
    return false;
}

enum class EndReason : std::uint8_t {
    None = 0,
    AppExited = 1,
    LaunchFailed = 2,
    Closed = 3,
    Stopped = 4,
    TakenOver = 5,
    DisabledByHost = 6,
    CaptureFailed = 7,
    EncoderFailed = 8,
    ViewerLost = 9,
    SessionClosed = 10,
    Shutdown = 11,
    Restarted = 12,
    ViewerFailed = 13,
    AdminStopped = 14,
    // Client-local Cast target disappearance (HTTP 404 unknownTarget); never sent on wire.
    CastTargetGone = 255,
};

inline constexpr std::string_view endReasonName(EndReason reason) noexcept {
    switch (reason) {
    case EndReason::AppExited:
        return "appExited";
    case EndReason::LaunchFailed:
        return "launchFailed";
    case EndReason::Closed:
        return "closed";
    case EndReason::Stopped:
        return "stopped";
    case EndReason::TakenOver:
        return "takenOver";
    case EndReason::DisabledByHost:
        return "disabledByHost";
    case EndReason::CaptureFailed:
        return "captureFailed";
    case EndReason::EncoderFailed:
        return "encoderFailed";
    case EndReason::ViewerLost:
        return "viewerLost";
    case EndReason::SessionClosed:
        return "sessionClosed";
    case EndReason::Shutdown:
        return "shutdown";
    case EndReason::Restarted:
        return "restarted";
    case EndReason::ViewerFailed:
        return "viewerFailed";
    case EndReason::AdminStopped:
        return "adminStopped";
    case EndReason::CastTargetGone:
        return "castTargetGone";
    case EndReason::None:
        break;
    }
    return {};
}

// Contract rule: wire bytes 1..14 map to known EndReasons; any unknown reason maps to `stopped`.
inline constexpr EndReason endReasonFromWireByte(std::uint8_t byte) noexcept {
    if (byte >= static_cast<std::uint8_t>(EndReason::AppExited) &&
        byte <= static_cast<std::uint8_t>(EndReason::AdminStopped)) {
        return static_cast<EndReason>(byte);
    }
    return EndReason::Stopped;
}

inline constexpr EndReason endReasonFromName(std::string_view name) noexcept {
    if (name == "appExited") { return EndReason::AppExited; }
    if (name == "launchFailed") { return EndReason::LaunchFailed; }
    if (name == "closed") { return EndReason::Closed; }
    if (name == "stopped") { return EndReason::Stopped; }
    if (name == "takenOver") { return EndReason::TakenOver; }
    if (name == "disabledByHost") { return EndReason::DisabledByHost; }
    if (name == "captureFailed") { return EndReason::CaptureFailed; }
    if (name == "encoderFailed") { return EndReason::EncoderFailed; }
    if (name == "viewerLost") { return EndReason::ViewerLost; }
    if (name == "sessionClosed") { return EndReason::SessionClosed; }
    if (name == "shutdown") { return EndReason::Shutdown; }
    if (name == "restarted") { return EndReason::Restarted; }
    if (name == "viewerFailed") { return EndReason::ViewerFailed; }
    if (name == "adminStopped") { return EndReason::AdminStopped; }
    if (name == "castTargetGone") { return EndReason::CastTargetGone; }
    return EndReason::Stopped;
}

inline constexpr std::uint16_t saturate16(std::uint64_t value) noexcept {
    return value >= kReportFieldSaturated ? kReportFieldSaturated
                                          : static_cast<std::uint16_t>(value);
}

inline constexpr bool isNewer32(std::uint32_t candidate, std::uint32_t reference) noexcept {
    return candidate != reference && (candidate - reference) < 0x80000000U;
}

inline constexpr std::int32_t clockDiff32(std::uint32_t later, std::uint32_t earlier) noexcept {
    return bits::asInt32(later - earlier);
}

// ── Shard plan (contract §Frames, shards and parity) ────────────────────────

struct ShardPlan {
    std::uint32_t frameBytes = 0;
    std::uint32_t dataShards = 0;
    std::uint32_t shardBytes = 0;
    std::uint32_t blocks = 0;

    constexpr std::uint32_t blockDataShards(std::uint32_t block) const noexcept {
        if (blocks == 0U || block >= blocks) { return 0U; }
        return (dataShards - 1U - block) / blocks + 1U;
    }

    constexpr std::uint32_t dataShardBytes(std::uint32_t shard) const noexcept {
        if (shard >= dataShards) { return 0U; }
        const std::uint32_t offset = shard * shardBytes;
        const std::uint32_t remaining = frameBytes - offset;
        return remaining < shardBytes ? remaining : shardBytes;
    }
};

// Receiver-side plan from wire (frameBytes, dataShards).
inline constexpr bool planFrame(std::uint32_t frameBytes, std::uint32_t dataShards,
                                ShardPlan& out) noexcept {
    if (frameBytes == 0U || dataShards == 0U || dataShards > kMaxDataShards) { return false; }
    const std::uint32_t shardBytes = (frameBytes + dataShards - 1U) / dataShards;
    if (shardBytes == 0U || shardBytes > kShardLimitProbed) { return false; }
    // Ensure shard K-1 actually starts inside frameBytes (valid ceil(frameBytes / K) invariant).
    if (static_cast<std::uint64_t>(dataShards - 1U) * shardBytes >= frameBytes) { return false; }
    out.frameBytes = frameBytes;
    out.dataShards = dataShards;
    out.shardBytes = shardBytes;
    out.blocks = (dataShards + kMaxBlockDataShards - 1U) / kMaxBlockDataShards;
    return out.blocks >= 1U && out.blocks <= kMaxBlocks;
}

// Sender-side plan from (frameBytes, shardLimit), used to check the contract plan vectors.
inline constexpr bool planFrameForLimit(std::uint32_t frameBytes, std::uint32_t shardLimit,
                                        ShardPlan& out) noexcept {
    if (frameBytes == 0U || shardLimit == 0U || shardLimit > kShardLimitProbed) { return false; }
    const std::uint32_t dataShards = (frameBytes + shardLimit - 1U) / shardLimit;
    return planFrame(frameBytes, dataShards, out);
}

// ── Message structs ─────────────────────────────────────────────────────────

struct ClearHeader {
    std::uint32_t streamId = 0;
    std::uint64_t packetNumber = 0;
};

struct VideoHeader {
    bool keyframe = false;
    bool repair = false;
    bool hdr10 = false;
    bool chroma444 = false;
    bool fecGf16 = false;
    bool intraOnly = false;
    std::uint16_t capture10us = 0; // bytes 2..3 (u16 BE), 10 us units; 0 = unmeasured
    std::uint32_t frame = 0;
    std::uint32_t refFrame = 0;
    std::uint32_t frameBytes = 0;
    std::uint16_t dataShards = 0;
    std::uint16_t parityShards = 0;
    std::uint16_t shard = 0;
    std::uint16_t encode10us = 0; // bytes 22..23 (u16 BE), 10 us units; 0 = unmeasured
    std::uint32_t sendTimeUs = 0;
    std::uint32_t captureAgeUs = 0;
};

struct CursorHeader {
    bool visible = false;
    bool hasShape = false;
    bool hasStandardShape = false;
    std::uint8_t standardShapeId = 0;
    std::uint16_t shapeGen = 0;
    std::int16_t x = 0;
    std::int16_t y = 0;
    std::uint16_t hotspotX = 0;
    std::uint16_t hotspotY = 0;
    std::uint16_t width = 0;
    std::uint16_t height = 0;
    std::uint8_t chunkIdx = 0;
    std::uint8_t chunkTotal = 0;
    const std::uint8_t* shapeData = nullptr;
    std::size_t shapeDataBytes = 0;
};

struct AudioHeader {
    std::uint8_t flags = 0;
    std::uint32_t seq = 0;
    std::uint32_t sendTimeUs = 0;
    std::uint32_t captureAgeUs = 0;
    bool pcm16 = false;
    const std::uint8_t* primary = nullptr;
    std::size_t primaryBytes = 0;
    const std::uint8_t* previous = nullptr;
    std::size_t previousBytes = 0;
};

struct Probe {
    std::uint16_t probeId = 0;
    std::array<std::uint8_t, kProbeTokenBytes> token{};
};

struct Pong {
    std::uint32_t seq = 0;
    std::uint64_t clientTimeUs = 0;
    std::uint64_t hostReceiveUs = 0;
    std::uint64_t hostSendUs = 0;
};

struct Idle {
    bool cannotCapture = false;
    std::uint32_t newestFrame = 0;
    std::uint32_t sendTimeUs = 0;
};

struct FrameTiming {
    std::uint32_t frame = 0;
    std::uint32_t firstArrivalUs = 0;
    std::uint16_t spanUs = 0;
    std::uint16_t packets = 0;
};

struct Report {
    bool gap = false;
    bool needKeyframe = false;
    bool behind = false;
    std::uint8_t timingCount = 0;
    std::uint8_t neededCount = 0;
    std::uint32_t ackFrame = 0;
    std::uint32_t ackMask = 0;
    std::uint32_t highestFrame = 0;
    std::uint32_t highestPacket = 0;
    std::uint32_t receivedPackets = 0;
    std::uint32_t echoSendTimeUs = 0;
    std::uint32_t echoArrivalUs = 0;
    std::uint16_t holdUs = kReportFieldSaturated;
    std::uint16_t maxLossRun = 0;
    std::uint16_t pipelineUs = 0;
    std::uint16_t decode10us = 0;
    std::array<FrameTiming, kReportMaxTimings> timings{};
    std::uint32_t gapFrame = 0;
    std::array<std::uint8_t, kReportMaxNeeded> needed{};
};

// ── Encoders (client -> host, plus header helpers for vector tests) ─────────

inline std::size_t encodePing(std::uint8_t* out, std::uint32_t seq,
                              std::uint64_t clientTimeUs) noexcept {
    out[0] = kKindPing;
    out[1] = 0U;
    out[2] = 0U;
    out[3] = 0U;
    bits::storeBe32(out + 4, seq);
    bits::storeBe64(out + 8, clientTimeUs);
    return kPingBytes;
}

inline std::size_t encodeProbeAck(std::uint8_t* out, const Probe& probe,
                                  std::uint16_t datagramBytes) noexcept {
    out[0] = kKindProbeAck;
    out[1] = 0U;
    bits::storeBe16(out + 2, probe.probeId);
    bits::storeBe16(out + 4, datagramBytes);
    std::memcpy(out + 6, probe.token.data(), kProbeTokenBytes);
    return kProbeAckBytes;
}

inline std::size_t encodeReport(std::uint8_t* out, const Report& report) noexcept {
    const std::uint8_t timingCount =
        static_cast<std::uint8_t>(std::min<std::size_t>(report.timingCount, kReportMaxTimings));
    const bool hasGap = report.gap || report.gapFrame != 0U;
    const std::uint8_t neededCount =
        hasGap
            ? static_cast<std::uint8_t>(std::min<std::size_t>(report.neededCount, kReportMaxNeeded))
            : std::uint8_t{0};

    std::uint32_t flags = 0U;
    if (hasGap) { flags |= bits::u32(kReportFlagGap); }
    if (report.needKeyframe) { flags |= bits::u32(kReportFlagNeedKeyframe); }
    if (report.behind) { flags |= bits::u32(kReportFlagBehind); }

    out[0] = kKindReport;
    out[1] = bits::lowByte(flags);
    out[2] = timingCount;
    out[3] = neededCount;
    bits::storeBe32(out + 4, report.ackFrame);
    bits::storeBe32(out + 8, report.ackMask);
    bits::storeBe32(out + 12, report.highestFrame);
    bits::storeBe32(out + 16, report.highestPacket);
    bits::storeBe32(out + 20, report.receivedPackets);
    bits::storeBe32(out + 24, report.echoSendTimeUs);
    bits::storeBe32(out + 28, report.echoArrivalUs);
    bits::storeBe16(out + 32, report.holdUs);
    bits::storeBe16(out + 34, report.maxLossRun);
    bits::storeBe16(out + 36, report.pipelineUs);
    bits::storeBe16(out + 38, report.decode10us);

    std::size_t pos = kReportFixedBytes;
    for (std::uint8_t i = 0; i < timingCount; ++i) {
        const FrameTiming& t = report.timings[i];
        bits::storeBe32(out + pos, t.frame);
        bits::storeBe32(out + pos + 4, t.firstArrivalUs);
        bits::storeBe16(out + pos + 8, t.spanUs);
        bits::storeBe16(out + pos + 10, t.packets);
        pos += kReportTimingBytes;
    }
    if (hasGap) {
        bits::storeBe32(out + pos, report.gapFrame);
        pos += kReportGapBytes;
        if (neededCount > 0U) {
            std::memcpy(out + pos, report.needed.data(), neededCount);
            pos += neededCount;
        }
    }
    return pos;
}

inline std::size_t encodeVideoHeader(std::uint8_t* out, const VideoHeader& header) noexcept {
    std::uint32_t flags = 0U;
    if (header.keyframe) { flags |= bits::u32(kVideoFlagKeyframe); }
    if (header.repair) { flags |= bits::u32(kVideoFlagRepair); }
    if (header.hdr10) { flags |= bits::u32(kVideoFlagHdr10); }
    if (header.chroma444) { flags |= bits::u32(kVideoFlagChroma444); }
    if (header.fecGf16) { flags |= bits::u32(kVideoFlagFecGf16); }
    if (header.intraOnly) { flags |= bits::u32(kVideoFlagIntraOnly); }
    out[0] = kKindVideo;
    out[1] = bits::lowByte(flags);
    bits::storeBe16(out + 2, header.capture10us);
    bits::storeBe32(out + 4, header.frame);
    bits::storeBe32(out + 8, header.refFrame);
    bits::storeBe32(out + 12, header.frameBytes);
    bits::storeBe16(out + 16, header.dataShards);
    bits::storeBe16(out + 18, header.parityShards);
    bits::storeBe16(out + 20, header.shard);
    bits::storeBe16(out + 22, header.encode10us);
    bits::storeBe32(out + 24, header.sendTimeUs);
    bits::storeBe32(out + 28, header.captureAgeUs);
    return kVideoHeaderBytes;
}

inline std::size_t encodeCursor(std::uint8_t* out, const CursorHeader& cursor) noexcept {
    std::uint32_t flags = 0U;
    if (cursor.visible) { flags |= bits::u32(kCursorFlagVisible); }
    if (cursor.hasShape) { flags |= bits::u32(kCursorFlagHasShape); }
    if (!cursor.hasShape && cursor.hasStandardShape) {
        flags |= bits::u32(kCursorFlagStandardShape);
    }
    out[0] = kKindCursor;
    out[1] = bits::lowByte(flags);
    bits::storeBe16(out + 2, cursor.shapeGen);
    bits::storeBe16(out + 4, bits::asUint16(cursor.x));
    bits::storeBe16(out + 6, bits::asUint16(cursor.y));
    bits::storeBe16(out + 8, cursor.hotspotX);
    bits::storeBe16(out + 10, cursor.hotspotY);
    if (!cursor.hasShape) {
        if (cursor.hasStandardShape) {
            out[kCursorHeaderBytes] = cursor.standardShapeId;
            return kCursorHeaderBytes + 1U;
        }
        return kCursorHeaderBytes;
    }
    bits::storeBe16(out + 12, cursor.width);
    bits::storeBe16(out + 14, cursor.height);
    out[16] = cursor.chunkIdx;
    out[17] = cursor.chunkTotal;
    if (cursor.shapeData != nullptr && cursor.shapeDataBytes > 0U) {
        std::memcpy(out + kCursorHeaderBytes + kCursorShapeHeaderBytes, cursor.shapeData,
                    cursor.shapeDataBytes);
    }
    return kCursorHeaderBytes + kCursorShapeHeaderBytes + cursor.shapeDataBytes;
}

// ── Decoders (host -> client, plus Report decoder for vector tests) ─────────

inline bool decodeVideo(const std::uint8_t* inner, std::size_t len, VideoHeader& header,
                        const std::uint8_t*& shard, std::size_t& shardLen) noexcept {
    if (inner == nullptr || len <= kVideoHeaderBytes || inner[0] != kKindVideo) { return false; }
    header.keyframe = bits::anySet(inner[1], kVideoFlagKeyframe);
    header.repair = bits::anySet(inner[1], kVideoFlagRepair);
    header.hdr10 = bits::anySet(inner[1], kVideoFlagHdr10);
    header.chroma444 = bits::anySet(inner[1], kVideoFlagChroma444);
    header.fecGf16 = bits::anySet(inner[1], kVideoFlagFecGf16);
    header.intraOnly = bits::anySet(inner[1], kVideoFlagIntraOnly);
    header.capture10us = bits::loadBe16(inner + 2);
    header.frame = bits::loadBe32(inner + 4);
    header.refFrame = bits::loadBe32(inner + 8);
    header.frameBytes = bits::loadBe32(inner + 12);
    header.dataShards = bits::loadBe16(inner + 16);
    header.parityShards = bits::loadBe16(inner + 18);
    header.shard = bits::loadBe16(inner + 20);
    header.encode10us = bits::loadBe16(inner + 22);
    header.sendTimeUs = bits::loadBe32(inner + 24);
    header.captureAgeUs = bits::loadBe32(inner + 28);
    shard = inner + kVideoHeaderBytes;
    shardLen = len - kVideoHeaderBytes;
    return header.frame != 0U;
}

inline bool decodeCursor(const std::uint8_t* inner, std::size_t len, CursorHeader& out) noexcept {
    if (inner == nullptr || len < kCursorHeaderBytes || inner[0] != kKindCursor) { return false; }
    out = CursorHeader{};
    out.visible = bits::anySet(inner[1], kCursorFlagVisible);
    out.hasShape = bits::anySet(inner[1], kCursorFlagHasShape);
    out.hasStandardShape = !out.hasShape && bits::anySet(inner[1], kCursorFlagStandardShape);
    out.shapeGen = bits::loadBe16(inner + 2);
    out.x = bits::asInt16(bits::loadBe16(inner + 4));
    out.y = bits::asInt16(bits::loadBe16(inner + 6));
    out.hotspotX = bits::loadBe16(inner + 8);
    out.hotspotY = bits::loadBe16(inner + 10);
    if (!out.hasShape) {
        if (out.hasStandardShape) {
            if (len < kCursorHeaderBytes + 1U) { return false; }
            out.standardShapeId = inner[kCursorHeaderBytes];
        }
        return true;
    }
    if (len < kCursorHeaderBytes + kCursorShapeHeaderBytes) { return false; }
    out.width = bits::loadBe16(inner + 12);
    out.height = bits::loadBe16(inner + 14);
    out.chunkIdx = inner[16];
    out.chunkTotal = inner[17];
    out.shapeDataBytes = len - (kCursorHeaderBytes + kCursorShapeHeaderBytes);
    out.shapeData =
        out.shapeDataBytes > 0U ? (inner + kCursorHeaderBytes + kCursorShapeHeaderBytes) : nullptr;
    return true;
}

inline bool decodeAudio(const std::uint8_t* inner, std::size_t len, AudioHeader& out) noexcept {
    if (inner == nullptr || len <= kAudioHeaderBytes || inner[0] != kKindAudio) { return false; }
    out.flags = inner[1];
    const bool redundant = bits::anySet(inner[1], kAudioFlagRedundant);
    out.pcm16 = bits::anySet(inner[1], kAudioFlagPcm16);
    const std::size_t primaryBytes = bits::loadBe16(inner + 2);
    if (primaryBytes == 0U || kAudioHeaderBytes + primaryBytes > len) { return false; }
    out.seq = bits::loadBe32(inner + 4);
    if (out.seq == 0U) { return false; }
    out.sendTimeUs = bits::loadBe32(inner + 8);
    out.captureAgeUs = bits::loadBe32(inner + 12);
    out.primary = inner + kAudioHeaderBytes;
    out.primaryBytes = primaryBytes;
    const std::size_t tail = len - kAudioHeaderBytes - primaryBytes;
    if (redundant && tail > 0U) {
        out.previous = out.primary + primaryBytes;
        out.previousBytes = tail;
    } else {
        out.previous = nullptr;
        out.previousBytes = 0U;
    }
    return true;
}

inline bool decodeProbe(const std::uint8_t* inner, std::size_t len, Probe& out) noexcept {
    if (inner == nullptr || len < kProbeMinBytes || inner[0] != kKindProbe) { return false; }
    out.probeId = bits::loadBe16(inner + 2);
    std::memcpy(out.token.data(), inner + 4, kProbeTokenBytes);
    return true;
}

inline bool decodePong(const std::uint8_t* inner, std::size_t len, Pong& out) noexcept {
    if (inner == nullptr || len < kPongBytes || inner[0] != kKindPong) { return false; }
    out.seq = bits::loadBe32(inner + 4);
    out.clientTimeUs = bits::loadBe64(inner + 8);
    out.hostReceiveUs = bits::loadBe64(inner + 16);
    out.hostSendUs = bits::loadBe64(inner + 24);
    return true;
}

inline bool decodeIdle(const std::uint8_t* inner, std::size_t len, Idle& out) noexcept {
    if (inner == nullptr || len < kIdleBytes || inner[0] != kKindIdle) { return false; }
    out.cannotCapture = inner[1] == kIdleStateBlocked;
    out.newestFrame = bits::loadBe32(inner + 4);
    out.sendTimeUs = bits::loadBe32(inner + 8);
    return true;
}

inline bool decodeEnd(const std::uint8_t* inner, std::size_t len, std::uint8_t& reason) noexcept {
    if (inner == nullptr || len < kEndBytes || inner[0] != kKindEnd) { return false; }
    reason = inner[1];
    return true;
}

inline bool decodeReport(const std::uint8_t* inner, std::size_t len, Report& out) noexcept {
    if (inner == nullptr || len < kReportFixedBytes || inner[0] != kKindReport) { return false; }
    out = Report{};
    const std::uint8_t flags = inner[1];
    out.gap = bits::anySet(flags, kReportFlagGap);
    out.needKeyframe = bits::anySet(flags, kReportFlagNeedKeyframe);
    out.behind = bits::anySet(flags, kReportFlagBehind);
    out.timingCount = inner[2];
    out.neededCount = inner[3];
    if (out.timingCount > kReportMaxTimings || out.neededCount > kReportMaxNeeded) { return false; }
    if (!out.gap && out.neededCount != 0U) { return false; }
    std::size_t expected =
        kReportFixedBytes + (static_cast<std::size_t>(out.timingCount) * kReportTimingBytes);
    if (out.gap) { expected += kReportGapBytes + static_cast<std::size_t>(out.neededCount); }
    if (len < expected) { return false; }

    out.ackFrame = bits::loadBe32(inner + 4);
    out.ackMask = bits::loadBe32(inner + 8);
    out.highestFrame = bits::loadBe32(inner + 12);
    out.highestPacket = bits::loadBe32(inner + 16);
    out.receivedPackets = bits::loadBe32(inner + 20);
    out.echoSendTimeUs = bits::loadBe32(inner + 24);
    out.echoArrivalUs = bits::loadBe32(inner + 28);
    out.holdUs = bits::loadBe16(inner + 32);
    out.maxLossRun = bits::loadBe16(inner + 34);
    out.pipelineUs = bits::loadBe16(inner + 36);
    out.decode10us = bits::loadBe16(inner + 38);

    std::size_t pos = kReportFixedBytes;
    for (std::uint8_t i = 0; i < out.timingCount; ++i) {
        out.timings[i] = FrameTiming{
            bits::loadBe32(inner + pos),
            bits::loadBe32(inner + pos + 4),
            bits::loadBe16(inner + pos + 8),
            bits::loadBe16(inner + pos + 10),
        };
        pos += kReportTimingBytes;
    }
    if (out.gap) {
        out.gapFrame = bits::loadBe32(inner + pos);
        pos += kReportGapBytes;
        if (out.neededCount > 0U) { std::memcpy(out.needed.data(), inner + pos, out.neededCount); }
    }
    return true;
}

} // namespace dish::screen
