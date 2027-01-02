// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// TurnQueue direct-send, coalesced single-flush, deferred cold handoff,
// callback-outside-turn, lifecycle drain/reconnect, key-wipe, crossfire, and
// stop()-vs-CONNECT handshake-race guarantees for MoonlightControlChannel.

#include "MoonlightLoopbackPeer.h"
#include "moonlight_control_channel_test_access.h"

#include "Network/MoonlightControlChannel.h"
#include "core/Bits.h"
#include "core/moonlight/MoonlightControl.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <latch>
#include <mutex>
#include <thread>
#include <vector>

using dish::moonlight::ControllerState;
using dish::moonlight::RumbleEvent;
using dish::net::MoonlightControlChannel;
using dish::net::MoonlightControlChannelTestAccess;
using dish::test::MoonlightLoopbackPeer;
using namespace std::chrono_literals;

namespace {

constexpr std::array<std::uint8_t, 16> kKey1 = {0x10, 0x21, 0x32, 0x43, 0x54, 0x65, 0x76, 0x87,
                                                0x98, 0xA9, 0xBA, 0xCB, 0xDC, 0xED, 0xFE, 0x0F};
constexpr std::array<std::uint8_t, 16> kKey2 = {0xA0, 0xB1, 0xC2, 0xD3, 0xE4, 0xF5, 0x06, 0x17,
                                                0x28, 0x39, 0x4A, 0x5B, 0x6C, 0x7D, 0x8E, 0x9F};
constexpr auto kTimeout = 5s;

template <typename Pred> bool waitUntil(const Pred& pred) {
    const auto deadline = std::chrono::steady_clock::now() + kTimeout;
    while (!pred()) {
        if (std::chrono::steady_clock::now() > deadline) { return false; }
        std::this_thread::sleep_for(500us);
    }
    return true;
}

ControllerState makeMulti(std::uint16_t ctrl, std::uint16_t mask, std::int16_t rx) {
    ControllerState st;
    st.controllerNumber = ctrl;
    st.activeGamepadMask = mask;
    st.rightStickX = rx;
    return st;
}

struct RecordedInput {
    std::uint32_t seq = 0U;
    std::uint32_t inputType = 0U;
    std::uint8_t controller = 0U;
    std::int16_t rx = 0;
};

struct FlushRecorder {
    std::mutex mtx;
    std::vector<std::thread::id> flushThreads;
    std::atomic<bool> blockFirst{false};
    std::atomic<bool> entered{false};
    std::atomic<bool> release{false};

    static void hook(void* raw) noexcept {
        auto* self = static_cast<FlushRecorder*>(raw);
        {
            const std::lock_guard<std::mutex> lock(self->mtx);
            self->flushThreads.push_back(std::this_thread::get_id());
        }
        if (self->blockFirst.exchange(false, std::memory_order_acq_rel)) {
            self->entered.store(true, std::memory_order_release);
            while (!self->release.load(std::memory_order_acquire)) { std::this_thread::yield(); }
        }
    }

    std::size_t count() {
        const std::lock_guard<std::mutex> lock(mtx);
        return flushThreads.size();
    }

    std::vector<std::thread::id> threads() {
        const std::lock_guard<std::mutex> lock(mtx);
        return flushThreads;
    }

    void clear() {
        const std::lock_guard<std::mutex> lock(mtx);
        flushThreads.clear();
    }
};

struct ChannelRig {
    std::mutex pktMtx;
    std::vector<RecordedInput> packets;
    MoonlightLoopbackPeer host;
    MoonlightControlChannel channel;
    FlushRecorder flushes;

    explicit ChannelRig(const std::array<std::uint8_t, 16>& key = kKey1)
        : host(key, [this](std::uint32_t seq, std::uint32_t inputType,
                           const std::uint8_t* plaintext, std::size_t len,
                           MoonlightLoopbackPeer::Clock::time_point) {
              RecordedInput rec;
              rec.seq = seq;
              rec.inputType = inputType;
              if (inputType == dish::moonlight::kInputControllerMulti && len >= 30U) {
                  rec.controller = static_cast<std::uint8_t>(dish::bits::loadLe16(plaintext + 14U));
                  rec.rx = dish::bits::asInt16(dish::bits::loadLe16(plaintext + 28U));
              } else if (inputType == dish::moonlight::kInputControllerArrival && len >= 13U) {
                  rec.controller = plaintext[12];
              }
              const std::lock_guard<std::mutex> lock(pktMtx);
              packets.push_back(rec);
          }) {
        MoonlightControlChannelTestAccess::setFlushHook(channel, &FlushRecorder::hook, &flushes);
    }

    bool connect(const std::array<std::uint8_t, 16>& key = kKey1) {
        if (!host.listening()) { return false; }
        if (!channel.start("127.0.0.1", host.port(), key, 0U)) { return false; }
        if (!waitUntil([this] { return channel.isConnected() && host.connected(); })) {
            return false;
        }
        // Let any initial connect ACK settle before armed assertions.
        std::this_thread::sleep_for(15ms);
        flushes.clear();
        return true;
    }

    std::vector<RecordedInput> snapshot() {
        const std::lock_guard<std::mutex> lock(pktMtx);
        return packets;
    }
};

} // namespace

TEST_CASE("uncontended Moonlight input flushes directly on the calling thread",
          "[moonlight][control-channel]") {
    ChannelRig rig;
    REQUIRE(rig.connect());

    const auto caller = std::this_thread::get_id();
    rig.channel.sendControllerState(makeMulti(0U, 1U, 1234));

    const auto flushBy = rig.flushes.threads();
    REQUIRE(flushBy.size() == 1U);
    CHECK(flushBy[0] == caller);

    REQUIRE(waitUntil([&rig] { return rig.host.receivedInput() == 1U; }));
    const auto got = rig.snapshot();
    REQUIRE(got.size() == 1U);
    CHECK(got[0].seq == 0U);
    CHECK(got[0].rx == 1234);
    CHECK(rig.host.rejected() == 0U);
    rig.channel.stop(false);
}

TEST_CASE("contended producer returns without waiting and holder coalesces into one flush",
          "[moonlight][control-channel]") {
    ChannelRig rig;
    REQUIRE(rig.connect());

    rig.flushes.blockFirst.store(true, std::memory_order_release);
    std::thread holder([&rig] { rig.channel.sendControllerState(makeMulti(0U, 1U, 100)); });
    REQUIRE(waitUntil([&rig] { return rig.flushes.entered.load(std::memory_order_acquire); }));

    const auto holderId = holder.get_id();
    // Queue 6 additional commands while holder is parked inside its first flush; total 1 + 6 = 7
    // <= kMostPerCall (8), so all 6 must coalesce into ONE single extra flush on holderId.
    constexpr int kQueued = 6;
    for (int i = 1; i <= kQueued; ++i) {
        rig.channel.sendControllerState(makeMulti(0U, 1U, static_cast<std::int16_t>(100 + i)));
    }
    CHECK(rig.flushes.count() == 1U);

    rig.flushes.release.store(true, std::memory_order_release);
    holder.join();

    // Exact 2 flushes total: 1 for the first item, 1 coalesced flush for all 6 queued items.
    const auto flushBy = rig.flushes.threads();
    REQUIRE(flushBy.size() == 2U);
    CHECK(flushBy[0] == holderId);
    CHECK(flushBy[1] == holderId);

    REQUIRE(waitUntil([&rig] { return rig.host.receivedInput() == 1U + kQueued; }));
    const auto got = rig.snapshot();
    REQUIRE(got.size() == 1U + kQueued);
    for (std::size_t i = 0U; i < got.size(); ++i) {
        CHECK(got[i].seq == static_cast<std::uint32_t>(i));
        CHECK(got[i].rx == static_cast<std::int16_t>(100 + static_cast<int>(i)));
    }
    CHECK(rig.host.rejected() == 0U);
    rig.channel.stop(false);
}

TEST_CASE("overflow past kMostPerCall wakes MoonlightRx to drain the rest without another send",
          "[moonlight][control-channel]") {
    ChannelRig rig;
    REQUIRE(rig.connect());

    constexpr std::size_t kTotal = MoonlightControlChannel::kMostPerCall * 3U;
    rig.flushes.blockFirst.store(true, std::memory_order_release);
    std::thread holder([&rig] { rig.channel.sendControllerState(makeMulti(0U, 1U, 1)); });
    REQUIRE(waitUntil([&rig] { return rig.flushes.entered.load(std::memory_order_acquire); }));

    const auto holderId = holder.get_id();
    for (std::size_t i = 2U; i <= kTotal; ++i) {
        rig.channel.sendControllerState(makeMulti(0U, 1U, static_cast<std::int16_t>(i)));
    }

    rig.flushes.release.store(true, std::memory_order_release);
    holder.join();

    REQUIRE(waitUntil([&rig] { return rig.host.receivedInput() == kTotal; }));
    const auto flushBy = rig.flushes.threads();
    // Holder performed at most 2 flushes (item 1 + batch up to kMostPerCall), and MoonlightRx
    // drained the overflow without another producer call.
    const auto holderFlushes =
        static_cast<std::size_t>(std::count(flushBy.begin(), flushBy.end(), holderId));
    CHECK(holderFlushes == 2U);
    CHECK(flushBy.size() > holderFlushes);

    const auto got = rig.snapshot();
    REQUIRE(got.size() == kTotal);
    for (std::size_t i = 0U; i < kTotal; ++i) {
        CHECK(got[i].seq == static_cast<std::uint32_t>(i));
        CHECK(got[i].rx == static_cast<std::int16_t>(i + 1U));
    }
    rig.channel.stop(false);
}

TEST_CASE("cold deferred commands hand off to MoonlightRx without stealing the turn on caller",
          "[moonlight][control-channel]") {
    ChannelRig rig;
    REQUIRE(rig.connect());

    const auto caller = std::this_thread::get_id();
    rig.channel.sendControllerBattery(0U, dish::moonlight::kBatteryStateDischarging, 80U);
    rig.channel.sendRequestIdrFrame();
    rig.channel.sendControllerArrival(0U, dish::moonlight::kPadTypeXbox, 0x03U, 0xFFFFU);

    REQUIRE(waitUntil([&rig] { return rig.host.receivedInput() >= 2U; }));
    const auto flushBy = rig.flushes.threads();
    REQUIRE_FALSE(flushBy.empty());
    for (const auto& tid : flushBy) { CHECK(tid != caller); }
    CHECK(rig.host.rejected() == 0U);
    rig.channel.stop(false);
}

TEST_CASE("MoonlightRx invokes linkHandler and rumbleHandler strictly outside the turn",
          "[moonlight][control-channel]") {
    MoonlightLoopbackPeer host(kKey1);
    REQUIRE(host.listening());
    MoonlightControlChannel channel;

    std::atomic<bool> sentInLinkHandler{false};
    std::atomic<bool> sentInRumbleHandler{false};
    channel.setLinkHandler([&](bool connected) {
        if (connected) {
            // Re-entrant direct send inside linkHandler must not deadlock.
            channel.sendControllerState(makeMulti(0U, 1U, 501));
            sentInLinkHandler.store(true, std::memory_order_release);
        }
    });
    channel.setRumbleHandler([&](const RumbleEvent&) {
        // Re-entrant direct send inside rumbleHandler must not deadlock.
        channel.sendControllerState(makeMulti(0U, 1U, 502));
        sentInRumbleHandler.store(true, std::memory_order_release);
    });

    REQUIRE(channel.start("127.0.0.1", host.port(), kKey1, 0U));
    REQUIRE(waitUntil([&] { return sentInLinkHandler.load(std::memory_order_acquire); }));
    REQUIRE(waitUntil([&] { return host.receivedInput() >= 1U; }));

    host.sendRumble(0U, 0x2000U, 0x1000U);
    REQUIRE(waitUntil([&] { return sentInRumbleHandler.load(std::memory_order_acquire); }));
    REQUIRE(waitUntil([&] { return host.receivedInput() >= 2U; }));
    CHECK(host.rejected() == 0U);
    channel.stop(false);
}

TEST_CASE("unkeyed sends before start are rejected and stop wipes keys and blocks stale stragglers",
          "[moonlight][control-channel]") {
    MoonlightControlChannel channel;
    CHECK(MoonlightControlChannelTestAccess::currentSession(channel) == 0U);
    CHECK_FALSE(MoonlightControlChannelTestAccess::cipherHasKey(channel));
    // Sending before start must be a safe no-op.
    channel.sendControllerState(makeMulti(0U, 1U, 42));
    channel.sendControllerBattery(0U, dish::moonlight::kBatteryStateFull, 100U);
    CHECK(MoonlightControlChannelTestAccess::currentSession(channel) == 0U);

    // Connect session 1, capture its session id, then stop(true) and verify TERMINATION + key wipe.
    ChannelRig rig1(kKey1);
    REQUIRE(rig1.connect(kKey1));
    const std::uint32_t session1 = MoonlightControlChannelTestAccess::currentSession(rig1.channel);
    CHECK(session1 != 0U);
    CHECK(MoonlightControlChannelTestAccess::cipherHasKey(rig1.channel));

    rig1.channel.stop(true);
    CHECK(MoonlightControlChannelTestAccess::currentSession(rig1.channel) == 0U);
    CHECK_FALSE(MoonlightControlChannelTestAccess::cipherHasKey(rig1.channel));
    CHECK(waitUntil([&rig1] { return rig1.host.terminations() == 1U; }));

    // Simulate >kMostPerCall pre-stop stragglers left in the ring carrying session1's id,
    // then reconnect to a fresh host with kKey2: zero stale packets may leave on session 2.
    constexpr std::size_t kStale = MoonlightControlChannel::kMostPerCall * 3U;
    for (std::size_t i = 0U; i < kStale; ++i) {
        REQUIRE(MoonlightControlChannelTestAccess::leaveMultiInRing(
            rig1.channel, session1, 0U, 1U, static_cast<std::int16_t>(700 + i)));
    }

    MoonlightLoopbackPeer host2(kKey2);
    REQUIRE(host2.listening());
    REQUIRE(rig1.channel.connect("127.0.0.1", host2.port(), kKey2, 0U));
    REQUIRE(waitUntil([&] { return rig1.channel.isConnected() && host2.connected(); }));
    const std::uint32_t session2 = MoonlightControlChannelTestAccess::currentSession(rig1.channel);
    CHECK(session2 != 0U);
    CHECK(session2 != session1);

    // Inject one more late straggler carrying session1 after session2 is live.
    REQUIRE(
        MoonlightControlChannelTestAccess::leaveMultiInRing(rig1.channel, session1, 0U, 1U, 999));
    rig1.channel.sendControllerState(makeMulti(0U, 1U, 888));

    REQUIRE(waitUntil([&host2] { return host2.receivedInput() == 1U; }));
    std::this_thread::sleep_for(30ms);
    CHECK(host2.receivedInput() == 1U);
    CHECK(host2.rejected() == 0U);
    rig1.channel.stop(false);
}

TEST_CASE("multi-producer crossfire with concurrent host rumble preserves strict sequence order",
          "[moonlight][control-channel]") {
    ChannelRig rig;
    REQUIRE(rig.connect());

    constexpr std::uint32_t kProducers = 3U;
    constexpr std::uint32_t kPerProducer = 60U;
    constexpr std::uint32_t kExpected = kProducers * kPerProducer;

    std::atomic<int> rumblesReceived{0};
    rig.channel.setRumbleHandler([&rumblesReceived](const RumbleEvent&) {
        rumblesReceived.fetch_add(1, std::memory_order_relaxed);
    });

    const std::uint64_t fallbackBefore = dish::net::enetSlabFallbackAllocations();
    std::latch ready{static_cast<std::ptrdiff_t>(kProducers + 1U)};

    std::vector<std::thread> producers;
    for (std::uint32_t p = 0U; p < kProducers; ++p) {
        producers.emplace_back([&rig, &ready, p] {
            ready.arrive_and_wait();
            for (std::uint32_t i = 0U; i < kPerProducer; ++i) {
                rig.channel.sendControllerState(
                    makeMulti(static_cast<std::uint16_t>(p), 0x07U,
                              static_cast<std::int16_t>((p * 1000U) + i)));
                std::this_thread::sleep_for(200us);
            }
        });
    }

    std::thread hostFeedback([&rig, &ready] {
        ready.arrive_and_wait();
        for (int i = 0; i < 20; ++i) {
            rig.host.sendRumble(0U, static_cast<std::uint16_t>(0x1000 + i), 0x2000U);
            std::this_thread::sleep_for(1ms);
        }
    });

    for (auto& t : producers) { t.join(); }
    hostFeedback.join();

    REQUIRE(waitUntil([&rig] { return rig.host.receivedInput() == kExpected; }));
    const std::uint64_t fallbackAfter = dish::net::enetSlabFallbackAllocations();

    const auto got = rig.snapshot();
    REQUIRE(got.size() == kExpected);
    for (std::size_t i = 1U; i < got.size(); ++i) { CHECK(got[i].seq > got[i - 1U].seq); }
    // On ENet reliable channel 0, every sequence number before got.back().seq was
    // delivered before got.back() as either an input packet or a PERIODIC_PING keepalive.
    CHECK(got.back().seq + 1U <= got.size() + rig.host.keepalives());
    CHECK(rig.host.rejected() == 0U);
    CHECK(rumblesReceived.load() > 0);
    CHECK(fallbackAfter == fallbackBefore);
    rig.channel.stop(false);
}

TEST_CASE("stop waits for an in-flight holder inside flushLink and drains pre-stop items first",
          "[moonlight][control-channel]") {
    ChannelRig rig;
    REQUIRE(rig.connect());

    rig.flushes.blockFirst.store(true, std::memory_order_release);
    std::thread holder([&rig] { rig.channel.sendControllerState(makeMulti(0U, 1U, 301)); });
    REQUIRE(waitUntil([&rig] { return rig.flushes.entered.load(std::memory_order_acquire); }));

    // Queue a second item while holder is parked inside flushLink.
    rig.channel.sendControllerState(makeMulti(0U, 1U, 302));

    std::atomic<bool> stopReturned{false};
    std::thread stopper([&rig, &stopReturned] {
        rig.channel.stop(true);
        stopReturned.store(true, std::memory_order_release);
    });

    std::this_thread::sleep_for(20ms);
    CHECK_FALSE(stopReturned.load(std::memory_order_acquire));

    rig.flushes.release.store(true, std::memory_order_release);
    holder.join();
    stopper.join();

    CHECK(stopReturned.load(std::memory_order_acquire));
    CHECK(waitUntil([&rig] { return rig.host.receivedInput() == 2U; }));
    CHECK(waitUntil([&rig] { return rig.host.terminations() == 1U; }));
    const auto got = rig.snapshot();
    REQUIRE(got.size() == 2U);
    CHECK(got[0].rx == 301);
    CHECK(got[1].rx == 302);
    CHECK(rig.host.rejected() == 0U);
}

TEST_CASE("atomic Replug stays consecutive under concurrent Multi crossfire",
          "[moonlight][control-channel]") {
    ChannelRig rig;
    REQUIRE(rig.connect());

    std::atomic<bool> keepSending{true};
    std::thread spammer([&rig, &keepSending] {
        std::int16_t rx = 1;
        while (keepSending.load(std::memory_order_acquire)) {
            rig.channel.sendControllerState(makeMulti(1U, 0b11U, rx++));
            std::this_thread::sleep_for(100us);
        }
    });

    std::this_thread::sleep_for(5ms);
    rig.channel.sendControllerReplug(0U, 0b10U, dish::moonlight::kPadTypePlayStation, 0x3BU,
                                     0xFFFFU);
    std::this_thread::sleep_for(10ms);
    keepSending.store(false, std::memory_order_release);
    spammer.join();

    REQUIRE(waitUntil([&rig] {
        const auto pkts = rig.snapshot();
        return std::any_of(pkts.begin(), pkts.end(), [](const RecordedInput& r) {
            return r.inputType == dish::moonlight::kInputControllerArrival && r.controller == 0U;
        });
    }));

    const auto pkts = rig.snapshot();
    bool foundPair = false;
    for (std::size_t i = 1U; i < pkts.size(); ++i) {
        if (pkts[i].inputType == dish::moonlight::kInputControllerArrival &&
            pkts[i].controller == 0U) {
            const auto& prev = pkts[i - 1U];
            CHECK(prev.inputType == dish::moonlight::kInputControllerMulti);
            CHECK(prev.controller == 0U);
            CHECK(pkts[i].seq == prev.seq + 1U);
            foundPair = true;
            break;
        }
    }
    CHECK(foundPair);
    CHECK(rig.host.rejected() == 0U);
    rig.channel.stop(false);
}

TEST_CASE(
    "rapid start and stop racing connect never leaves channel connected or emits late link up",
    "[moonlight][control-channel]") {
    MoonlightLoopbackPeer host(kKey1, {}, 64U);
    REQUIRE(host.listening());
    host.setSpinning(true);

    MoonlightControlChannel channel;
    std::atomic<bool> stopCompleted{false};
    std::atomic<bool> lateConnect{false};
    channel.setLinkHandler([&stopCompleted, &lateConnect](bool connected) {
        if (connected && stopCompleted.load(std::memory_order_acquire)) {
            lateConnect.store(true, std::memory_order_release);
        }
    });

    for (int i = 0; i < 40; ++i) {
        stopCompleted.store(false, std::memory_order_release);
        REQUIRE(channel.start("127.0.0.1", host.port(), kKey1, 0U));
        // Sweep across the ENet handshake window (0..350 us) so stop() collides
        // with ENET_EVENT_TYPE_CONNECT inside serviceLoop.
        const int delayUs = (i % 8) * 50;
        if (delayUs > 0) { std::this_thread::sleep_for(std::chrono::microseconds(delayUs)); }
        channel.stop((i % 2) == 0);
        stopCompleted.store(true, std::memory_order_release);
        REQUIRE_FALSE(channel.isConnected());
    }

    CHECK_FALSE(lateConnect.load(std::memory_order_acquire));
    host.setSpinning(false);

    // A clean session after rapid teardown races still connects and sends normally.
    ChannelRig rig;
    REQUIRE(rig.connect());
    rig.channel.sendControllerState(makeMulti(0U, 1U, 404));
    REQUIRE(waitUntil([&rig] { return rig.host.receivedInput() >= 1U; }));
    const auto got = rig.snapshot();
    REQUIRE_FALSE(got.empty());
    CHECK(got.back().rx == 404);
    CHECK(rig.host.rejected() == 0U);
    rig.channel.stop(false);
    CHECK_FALSE(rig.channel.isConnected());
}

TEST_CASE("disconnect cancels a blocked synchronous connect promptly and wipes keys",
          "[moonlight][control-channel]") {
    MoonlightControlChannel channel;
    std::atomic<bool> connectReturned{false};
    std::atomic<bool> connectOk{true};

    // RFC 5737 TEST-NET-1: HermeticNetwork swallows packets so connect() waits on handshake.
    const auto started = std::chrono::steady_clock::now();
    std::thread dialer([&] {
        connectOk.store(channel.connect("192.0.2.99", 47999U, kKey1, 0U, 5000),
                        std::memory_order_release);
        connectReturned.store(true, std::memory_order_release);
    });

    std::this_thread::sleep_for(30ms);
    channel.disconnect();
    dialer.join();
    const auto elapsed = std::chrono::steady_clock::now() - started;

    CHECK(connectReturned.load(std::memory_order_acquire));
    CHECK_FALSE(connectOk.load(std::memory_order_acquire));
    CHECK_FALSE(channel.isConnected());
    CHECK_FALSE(MoonlightControlChannelTestAccess::cipherHasKey(channel));
    CHECK(MoonlightControlChannelTestAccess::currentSession(channel) == 0U);
    CHECK(elapsed < 2s);
}
