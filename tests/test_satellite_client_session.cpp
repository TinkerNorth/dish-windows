// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Network/SatelliteClient.h"
#include "Network/WinsockInit.h"
#include "ServerPacket.h"
#include "core/model/Protocol.h"
#include "satellite_client_test_access.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <semaphore>
#include <vector>

using dish::net::SatelliteClient;
using dish::net::SatelliteClientTestAccess;
using dish::reducer::LatencySummary;

namespace {
std::array<std::uint8_t, 4> token4() { return {0x00, 0x07, 0xA1, 0xB2}; }
std::array<std::uint8_t, 32> key32() {
    std::array<std::uint8_t, 32> k{};
    k[0] = 0xAB;
    return k;
}

// The ping's age when its ack is fed in, so the round trip is at least this.
constexpr std::int64_t kPingAgeUs = 12'000;
constexpr double kPingAgeMs = 12.0;

// A socket needs somewhere to send to; nothing is sent there.
constexpr int kUnusedPort = 9;

std::int64_t steadyNowUs() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// An enriched ack: backend up, one controller, epoch 1, controller 0 active.
std::vector<std::uint8_t> ackBody() { return {0x01, 0x01, 0x00, 0x01, 0x00, 0x01}; }

void ackAgedPing(SatelliteClient& c, std::uint32_t counter) {
    SatelliteClientTestAccess::armPing(c, steadyNowUs() - kPingAgeUs);
    const auto ack = dish::test::sealServerPacket(token4(), key32(), dish::proto::kMsgHeartbeatAck,
                                                  ackBody(), counter);
    REQUIRE_FALSE(ack.empty());
    SatelliteClientTestAccess::processIncoming(c, ack.data(), ack.size());
}
} // namespace

TEST_CASE("send counter starts at 1 after setConnectionParams", "[satellite][counter]") {
    // Counter 0 is off-spec: the first packet on the wire has to carry 1.
    SatelliteClient c;
    c.setConnectionParams(token4(), key32(), dish::proto::kProtocolVersion);
    REQUIRE(c.sendCounter() == 1u);
}

TEST_CASE("setConnectionParams resets reconcile/close state to -1", "[satellite][session]") {
    SatelliteClient c;
    c.setConnectionParams(token4(), key32(), dish::proto::kProtocolVersion);
    // -1 is the "no enriched ack / close-notify seen yet" sentinel.
    REQUIRE(c.serverEpoch() == -1);
    REQUIRE(c.serverBitmap() == -1);
    REQUIRE(c.backendAvailable() == -1);
    REQUIRE(c.activeControllerCount() == -1);
    REQUIRE_FALSE(c.latestHeartbeatAck().has_value());
    REQUIRE(c.sessionCloseReason() == -1);
    REQUIRE(c.isAlive());
}

TEST_CASE("setConnectionParams starts the latency window empty", "[satellite][latency]") {
    // A re-key must empty the RTT window so the chip only ever reflects the
    // live session.
    SatelliteClient c;
    c.setConnectionParams(token4(), key32(), dish::proto::kProtocolVersion);
    const auto snap = c.latencySnapshot();
    REQUIRE(snap.samples == 0);
    REQUIRE(snap.oneWayMs == 0.0);
    REQUIRE(c.latencySummary() == LatencySummary{});
}

TEST_CASE("an acked ping lands its round trip in the latency summary", "[satellite][latency]") {
    SatelliteClient c;
    c.setConnectionParams(token4(), key32(), dish::proto::kProtocolVersion);
    ackAgedPing(c, 1);
    const LatencySummary summary = c.latencySummary();
    REQUIRE(summary.samples == 1);
    REQUIRE(summary.rttP50Ms >= kPingAgeMs);
    REQUIRE(summary.rttP99Ms == summary.rttP50Ms);
}

TEST_CASE("an ack that is back before its ping's send returns answers that ping",
          "[satellite][latency]") {
    const dish::net::WinsockInit winsock;
    SatelliteClient* self = nullptr;
    std::uint32_t pings = 0;
    std::counting_semaphore<> answered{0};
    SatelliteClient c([&](SOCKET, const std::uint8_t*, std::size_t size, const sockaddr_in&) {
        const auto ack = dish::test::sealServerPacket(
            token4(), key32(), dish::proto::kMsgHeartbeatAck, ackBody(), ++pings);
        SatelliteClientTestAccess::processIncoming(*self, ack.data(), ack.size());
        answered.release();
        return static_cast<int>(size);
    });
    self = &c;
    c.setConnectionParams(token4(), key32(), dish::proto::kProtocolVersion);
    REQUIRE(c.openSocket("127.0.0.1", kUnusedPort));
    c.startHeartbeat();
    answered.acquire();
    c.stopHeartbeat();
    CHECK(c.latencySummary().samples == static_cast<int>(pings));
    CHECK(c.missedAcks() == 0);
}

TEST_CASE("a re-key empties the latency summary", "[satellite][latency]") {
    SatelliteClient c;
    c.setConnectionParams(token4(), key32(), dish::proto::kProtocolVersion);
    ackAgedPing(c, 1);
    c.setConnectionParams(token4(), key32(), dish::proto::kProtocolVersion);
    REQUIRE(c.latencySummary() == LatencySummary{});
}

TEST_CASE("a fresh client re-keyed twice keeps the counter at 1", "[satellite][counter]") {
    // Each session PUT rotates token/salt/key, so no counter is reused under a
    // key it already ran under.
    SatelliteClient c;
    c.setConnectionParams(token4(), key32(), dish::proto::kProtocolVersion);
    c.setConnectionParams({0x11, 0x22, 0x33, 0x44}, key32(), dish::proto::kProtocolVersion);
    REQUIRE(c.sendCounter() == 1u);
}

TEST_CASE("heartbeat cadence + miss thresholds match the contract", "[satellite][heartbeat]") {
    REQUIRE(SatelliteClient::kHeartbeatIntervalMs == 2000);
    REQUIRE(SatelliteClient::kHeartbeatMissNotResponding == 2);
    REQUIRE(SatelliteClient::kHeartbeatMissMax == 5);
}

TEST_CASE("close + heartbeat handler installation is null-safe", "[satellite][session]") {
    // The handlers fire from the receive thread once live; installing them
    // before any socket exists must still be safe.
    SatelliteClient c;
    c.setHeartbeatAckHandler([](const SatelliteClient::HeartbeatAck&) {});
    c.setCloseHandler([](std::uint8_t) {});
    c.setRumbleHandler([](const SatelliteClient::RumbleMessage&) {});
    c.setLightbarHandler([](const SatelliteClient::LightbarMessage&) {});
    SUCCEED();
}

TEST_CASE("latestHeartbeatAck returns one atomic snapshot and resets on re-key and close",
          "[satellite][session][heartbeat]") {
    SatelliteClient c;
    c.setConnectionParams(token4(), key32(), dish::proto::kProtocolVersion);
    REQUIRE_FALSE(c.latestHeartbeatAck().has_value());

    ackAgedPing(c, 1);
    const auto active = c.latestHeartbeatAck();
    REQUIRE(active.has_value());
    CHECK(active->backendAvailable);
    CHECK(active->totalActiveControllers == 1U);
    CHECK(active->epoch == 1U);
    CHECK(active->activeBitmap == 0x0001U);
    CHECK(c.backendAvailable() == 1);
    CHECK(c.activeControllerCount() == 1);
    CHECK(c.serverEpoch() == 1);
    CHECK(c.serverBitmap() == 0x0001);

    // Transition to idle ack (0, 0, epoch=2, bitmap=0): all fields flip together.
    const auto idlePkt = dish::test::sealServerPacket(
        token4(), key32(), dish::proto::kMsgHeartbeatAck, {0x00, 0x00, 0x00, 0x02, 0x00, 0x00}, 2);
    REQUIRE_FALSE(idlePkt.empty());
    SatelliteClientTestAccess::processIncoming(c, idlePkt.data(), idlePkt.size());
    const auto idle = c.latestHeartbeatAck();
    REQUIRE(idle.has_value());
    CHECK_FALSE(idle->backendAvailable);
    CHECK(idle->totalActiveControllers == 0U);
    CHECK(idle->epoch == 2U);
    CHECK(idle->activeBitmap == 0x0000U);

    // Re-key resets latestAck_ to 0 (nullopt / -1 accessors).
    c.setConnectionParams({0x11, 0x22, 0x33, 0x44}, key32(), dish::proto::kProtocolVersion);
    CHECK_FALSE(c.latestHeartbeatAck().has_value());
    CHECK(c.backendAvailable() == -1);
    CHECK(c.activeControllerCount() == -1);

    // Close also clears latestAck_ to 0.
    const auto activeAgain = dish::test::sealServerPacket(
        {0x11, 0x22, 0x33, 0x44}, key32(), dish::proto::kMsgHeartbeatAck, ackBody(), 1);
    REQUIRE_FALSE(activeAgain.empty());
    SatelliteClientTestAccess::processIncoming(c, activeAgain.data(), activeAgain.size());
    REQUIRE(c.latestHeartbeatAck().has_value());
    c.closeSocket();
    CHECK_FALSE(c.latestHeartbeatAck().has_value());
    CHECK(c.serverEpoch() == -1);
    CHECK(c.serverBitmap() == -1);
}
