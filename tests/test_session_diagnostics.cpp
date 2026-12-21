// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/model/Protocol.h"
#include "core/reducer/SessionDiagnostics.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <optional>
#include <vector>

using dish::reducer::ackArrived;
using dish::reducer::advertisedCaps;
using dish::reducer::Agreement;
using dish::reducer::bitmapAgreement;
using dish::reducer::bitmapHasIndex;
using dish::reducer::bitmapIndices;
using dish::reducer::epochAgreement;
using dish::reducer::HostBackend;
using dish::reducer::hostBackendOf;
using dish::reducer::hostControllerIndices;
using dish::reducer::isSatelliteBackendAvailable;
using dish::reducer::kControllerBitmapWidth;
using dish::reducer::Streaming;
using dish::reducer::streamingOf;
using dish::reducer::WireCap;
namespace proto = dish::proto;

namespace {
// What SatelliteClient's ack fields read before the first enriched ack.
constexpr int kNotAcked = -1;
} // namespace

TEST_CASE("an ack field has arrived once it reads zero or more", "[diagnostics][session]") {
    REQUIRE_FALSE(ackArrived(kNotAcked));
    REQUIRE(ackArrived(0));
    REQUIRE(ackArrived(7));
}

TEST_CASE("epoch agreement is unknown before the first enriched ack", "[diagnostics][session]") {
    REQUIRE(epochAgreement(kNotAcked, 4) == Agreement::Unknown);
}

TEST_CASE("epoch agreement is in step while the host is on the applied epoch",
          "[diagnostics][session]") {
    REQUIRE(epochAgreement(4, 4) == Agreement::InStep);
    REQUIRE(epochAgreement(0, 0) == Agreement::InStep);
}

TEST_CASE("epoch agreement diverges once the host moves past the applied epoch",
          "[diagnostics][session]") {
    REQUIRE(epochAgreement(5, 4) == Agreement::Diverged);
}

TEST_CASE("bitmap agreement is unknown before the first enriched ack", "[diagnostics][session]") {
    REQUIRE(bitmapAgreement(kNotAcked, 0x0001) == Agreement::Unknown);
}

TEST_CASE("bitmap agreement is in step when the host runs exactly the confirmed controllers",
          "[diagnostics][session]") {
    REQUIRE(bitmapAgreement(0x0005, 0x0005) == Agreement::InStep);
    REQUIRE(bitmapAgreement(0, 0) == Agreement::InStep);
}

TEST_CASE("bitmap agreement diverges on a controller only one side has", "[diagnostics][session]") {
    // The host runs one this client never confirmed, and misses one it did.
    REQUIRE(bitmapAgreement(0x0003, 0x0001) == Agreement::Diverged);
    REQUIRE(bitmapAgreement(0x0001, 0x0003) == Agreement::Diverged);
}

TEST_CASE("bitmap indices name the set bits lowest first", "[diagnostics][session]") {
    REQUIRE(bitmapIndices(0x8005) == std::vector<int>{0, 2, 15});
    REQUIRE(bitmapIndices(0).empty());
}

TEST_CASE("the host reports no controllers before its first enriched ack",
          "[diagnostics][session]") {
    REQUIRE(hostControllerIndices(kNotAcked).empty());
}

TEST_CASE("the host's controllers are the ones its bitmap names", "[diagnostics][session]") {
    REQUIRE(hostControllerIndices(0x0005) == std::vector<int>{0, 2});
    REQUIRE(hostControllerIndices(0).empty());
}

TEST_CASE("a bitmap never holds an index outside its sixteen bits", "[diagnostics][session]") {
    REQUIRE(bitmapHasIndex(0xFFFF, 0));
    REQUIRE(bitmapHasIndex(0xFFFF, kControllerBitmapWidth - 1));
    REQUIRE_FALSE(bitmapHasIndex(0xFFFF, -1));
    REQUIRE_FALSE(bitmapHasIndex(0xFFFF, kControllerBitmapWidth));
    REQUIRE_FALSE(bitmapHasIndex(0x0002, 0));
}

TEST_CASE("streaming is unknown before the first enriched ack", "[diagnostics][session]") {
    REQUIRE(streamingOf(kNotAcked, 0) == Streaming::Unknown);
}

TEST_CASE("streaming follows the controller's bit in the host's bitmap", "[diagnostics][session]") {
    REQUIRE(streamingOf(0x0004, 2) == Streaming::Yes);
    REQUIRE(streamingOf(0x0004, 0) == Streaming::No);
    REQUIRE(streamingOf(0, 0) == Streaming::No);
}

TEST_CASE("satellite backend availability distinguishes an idle bus from a broken driver",
          "[diagnostics][session]") {
    // Healthy idle: driver is available, lazy bus closed with zero controllers.
    REQUIRE(isSatelliteBackendAvailable(true, 0, 0));
    // Healthy active: bus open with active controllers.
    REQUIRE(isSatelliteBackendAvailable(true, 1, 1));
    // Missing driver or unentitled macOS stub ("none" with available=false).
    REQUIRE_FALSE(isSatelliteBackendAvailable(false, 0, 0));
    REQUIRE_FALSE(isSatelliteBackendAvailable(false, 1, 1));
    // Live bus crash: capabilities said ok, but bus closed while a pad is active.
    REQUIRE_FALSE(isSatelliteBackendAvailable(true, 0, 1));
    // Legacy Satellite (empty backend.id -> nullopt): idle is healthy, active crash is not.
    REQUIRE(isSatelliteBackendAvailable(std::nullopt, 0, 0));
    REQUIRE_FALSE(isSatelliteBackendAvailable(std::nullopt, 0, 1));
    // Pre-ack: broken capabilities already flags unavailable; healthy/unknown stay available.
    REQUIRE_FALSE(isSatelliteBackendAvailable(false, kNotAcked, kNotAcked));
    REQUIRE(isSatelliteBackendAvailable(true, kNotAcked, kNotAcked));
    REQUIRE(isSatelliteBackendAvailable(std::nullopt, kNotAcked, kNotAcked));
}

TEST_CASE("hostBackendOf classifies unknown, available, idle and unavailable",
          "[diagnostics][session]") {
    // Healthy idle (`caps=true, ack=0, active=0`).
    REQUIRE(hostBackendOf(true, 0, 0) == HostBackend::Idle);
    // Healthy active (`caps=true, ack=1, active=1`).
    REQUIRE(hostBackendOf(true, 1, 1) == HostBackend::Available);
    // Missing driver / unentitled macOS stub (`caps=false`).
    REQUIRE(hostBackendOf(false, 0, 0) == HostBackend::Unavailable);
    REQUIRE(hostBackendOf(false, 1, 1) == HostBackend::Unavailable);
    // Live bus crash (`caps=true, ack=0, active=1`).
    REQUIRE(hostBackendOf(true, 0, 1) == HostBackend::Unavailable);
    // Legacy Satellite (`caps=nullopt`).
    REQUIRE(hostBackendOf(std::nullopt, 0, 0) == HostBackend::Idle);
    REQUIRE(hostBackendOf(std::nullopt, 1, 1) == HostBackend::Available);
    REQUIRE(hostBackendOf(std::nullopt, 0, 1) == HostBackend::Unavailable);
    // Pre-ack (`ack=-1`).
    REQUIRE(hostBackendOf(false, kNotAcked, kNotAcked) == HostBackend::Unavailable);
    REQUIRE(hostBackendOf(true, kNotAcked, kNotAcked) == HostBackend::Unknown);
    REQUIRE(hostBackendOf(std::nullopt, kNotAcked, kNotAcked) == HostBackend::Unknown);
    // Ack zero without an active count stays Unknown rather than falsely reporting Unavailable.
    REQUIRE(hostBackendOf(true, 0, kNotAcked) == HostBackend::Unknown);
}

TEST_CASE("packed heartbeat ack snapshot round-trips all fields in one 64-bit word",
          "[diagnostics][session][heartbeat]") {
    // 0 means no enriched ack yet (or reset).
    REQUIRE_FALSE(proto::unpackHeartbeatAck(0U).has_value());
    // Any word without the present bit stays empty even if payload bits are set.
    REQUIRE_FALSE(
        proto::unpackHeartbeatAck(proto::kHeartbeatAckBackendBit | 0x0100040001ULL).has_value());

    // Exact bit layout: bit 63 = present, bit 40 = backendAvailable, bits 32..39 = active count,
    // bits 16..31 = epoch, bits 0..15 = activeBitmap.
    const std::uint64_t activeWord = proto::packHeartbeatAck(true, 3U, 0x0102U, 0x0005U);
    REQUIRE((activeWord & proto::kHeartbeatAckPresentBit) != 0U);
    REQUIRE((activeWord & proto::kHeartbeatAckBackendBit) != 0U);
    REQUIRE(((activeWord >> 32U) & 0xFFU) == 3U);
    REQUIRE(((activeWord >> 16U) & 0xFFFFU) == 0x0102U);
    REQUIRE((activeWord & 0xFFFFU) == 0x0005U);
    const auto active = proto::unpackHeartbeatAck(activeWord);
    REQUIRE(active.has_value());
    REQUIRE(active->backendAvailable);
    REQUIRE(active->totalActiveControllers == 3U);
    REQUIRE(active->epoch == 0x0102U);
    REQUIRE(active->activeBitmap == 0x0005U);

    // Healthy idle ack: backendAvailable=false, totalActiveControllers=0.
    const std::uint64_t idleWord = proto::packHeartbeatAck(false, 0U, 4U, 0x0000U);
    REQUIRE((idleWord & proto::kHeartbeatAckPresentBit) != 0U);
    REQUIRE((idleWord & proto::kHeartbeatAckBackendBit) == 0U);
    const auto idle = proto::unpackHeartbeatAck(idleWord);
    REQUIRE(idle.has_value());
    REQUIRE_FALSE(idle->backendAvailable);
    REQUIRE(idle->totalActiveControllers == 0U);
    REQUIRE(idle->epoch == 4U);
    REQUIRE(idle->activeBitmap == 0x0000U);

    // Boundary maxima across every field without cross-field bleed.
    const std::uint64_t maxWord = proto::packHeartbeatAck(true, 0xFFU, 0xFFFFU, 0xFFFFU);
    const auto maxAck = proto::unpackHeartbeatAck(maxWord);
    REQUIRE(maxAck.has_value());
    REQUIRE(maxAck->backendAvailable);
    REQUIRE(maxAck->totalActiveControllers == 0xFFU);
    REQUIRE(maxAck->epoch == 0xFFFFU);
    REQUIRE(maxAck->activeBitmap == 0xFFFFU);
}

TEST_CASE("an empty caps word advertises nothing", "[diagnostics][session]") {
    REQUIRE(advertisedCaps(0).empty());
}

TEST_CASE("every advertised cap bit names its capability, in wire order",
          "[diagnostics][session]") {
    const std::uint16_t all = proto::kCapAnalogTriggers | proto::kCapRumble | proto::kCapMotion |
                              proto::kCapLightbar | proto::kCapTriggerEffects |
                              proto::kCapPlayerLeds | proto::kCapMic | proto::kCapSpeaker |
                              proto::kCapHapticAudio | proto::kCapExtendedButtons;
    REQUIRE(advertisedCaps(all) ==
            std::vector<WireCap>{WireCap::AnalogTriggers, WireCap::Rumble, WireCap::Motion,
                                 WireCap::Lightbar, WireCap::TriggerEffects, WireCap::PlayerLeds,
                                 WireCap::Mic, WireCap::Speaker, WireCap::HapticAudio,
                                 WireCap::ExtendedButtons});
}

TEST_CASE("a descriptor's caps advertise only the bits it set", "[diagnostics][session]") {
    const std::uint16_t caps = proto::kCapAnalogTriggers | proto::kCapMotion | proto::kCapMic;
    REQUIRE(advertisedCaps(caps) ==
            std::vector<WireCap>{WireCap::AnalogTriggers, WireCap::Motion, WireCap::Mic});
}
