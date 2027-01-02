// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Every datagram one session sends. The thread that made a report seals and sends it itself: it
// leaves the report in the ring and takes the turn (core/thread/TurnQueue.h). When another thread
// has the turn it goes on at once, and that thread sends the report too. So a report leaves with
// no other thread to wake, no producer ever waits, and the counters leave in the order they are
// drawn, which the satellite's replay guard requires.

#pragma once

#include "core/diagnostics/WireCounters.h"
#include "core/model/Protocol.h"
#include "core/reducer/Reconcile.h"
#include "core/thread/MpscQueue.h"
#include "core/thread/TurnQueue.h"

// Must precede any windows.h pull-in, which would otherwise drag in the older winsock.h and clash.
#include <winsock2.h>
#include <ws2tcpip.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <semaphore>
#include <thread>

namespace dish::net {

class SatelliteSender {
  public:
    // Hands one sealed datagram to the system and answers as Winsock sendto does.
    using SendDatagram = std::function<int(SOCKET socket, const std::uint8_t* datagram,
                                           std::size_t size, const sockaddr_in& to)>;

    // What one call sends at most, its own report included. Past it the sender thread goes on.
    // Calibrated empirically on Windows (see tools/bench/README.md): ~22 us wake cost over ~5 us
    // per Winsock sendto gives 1 + floor(22 / 5) = 5, covering a simultaneous two-pad + motion +
    // touchpad + mic burst inline while keeping worst-case caller work tightly bounded.
    static constexpr std::size_t kMostPerCall = 5;

    explicit SatelliteSender(diagnostics::WireCounters& counters);
    SatelliteSender(diagnostics::WireCounters& counters, SendDatagram sendDatagram);
    ~SatelliteSender();

    SatelliteSender(const SatelliteSender&) = delete;
    SatelliteSender& operator=(const SatelliteSender&) = delete;
    SatelliteSender(SatelliteSender&&) = delete;
    SatelliteSender& operator=(SatelliteSender&&) = delete;

    // The owner's calls. Each takes effect between two datagrams, and once it returns no thread
    // sends to the socket, or under the key, it replaced. A close first sends what was left before
    // it; a re-key drops it, as the satellite no longer takes the old key.
    void open(SOCKET socket, const sockaddr_in& to);
    void close();
    void rekey(const std::array<std::uint8_t, 4>& token, const std::array<std::uint8_t, 32>& key);

    // Any thread. The session a report is made in (0 until the first re-key): a queued or
    // in-flight datagram whose session has since been ended by a re-key or close is dropped, so it
    // is never sealed under a new key or sent on a later socket.
    std::uint32_t session() const { return session_.load(std::memory_order_acquire); }

    // Any thread. The payload is `head` and then `body`. False when the datagram was refused:
    // unkeyed (session 0), no socket, over the datagram ceiling, counters exhausted, or a full
    // ring.
    bool send(std::uint32_t session, std::uint16_t msgType, const std::uint8_t* head,
              std::size_t headSize, const std::uint8_t* body, std::size_t bodySize);

    // Any thread. Same refusal rules as send(), but hands the datagram straight to the sender
    // thread without taking the turn: for low-priority callers (e.g. NORMAL-priority heartbeat)
    // that must never hold the turn across a sendto ahead of MMCSS Games input threads.
    bool sendDeferred(std::uint32_t session, std::uint16_t msgType, const std::uint8_t* head,
                      std::size_t headSize, const std::uint8_t* body, std::size_t bodySize);

    // The next counter value, for the proactive re-PUT guard. Clamped rather than truncated so that
    // past exhaustion the poll keeps reading "re-PUT needed" instead of wrapping back under the
    // threshold.
    std::uint32_t nextCounter() const {
        return reducer::clampedSendCounter(nextCounter_.load(std::memory_order_relaxed));
    }

  private:
    // Test-only seam to park the counter near exhaustion and inspect handover / thread state.
    friend class SatelliteClientTestAccess;

    // A datagram in the making, sealed where it lies: token(4), counter(4), the inner message, and
    // its tag.
    struct Datagram {
        std::uint16_t msgType = 0;
        std::uint16_t innerSize = 0;
        std::uint32_t session = 0;
        std::array<std::uint8_t, proto::kUdpDatagramMaxBytes> bytes{};
    };
    // How long the thread with the turn can be kept from running before a report is refused: 2048
    // datagrams are a third of a second of two pads at 1000 Hz with motion and touch.
    static constexpr std::size_t kRingCapacity = 2048;
    using Ring = thread::MpscQueue<Datagram, kRingCapacity>;

    bool fits(std::uint16_t msgType, std::size_t headSize, std::size_t bodySize);
    bool writeToRing(std::uint32_t session, std::uint16_t msgType, const std::uint8_t* head,
                     std::size_t headSize, const std::uint8_t* body, std::size_t bodySize);
    bool enqueue(std::uint32_t session, std::uint16_t msgType, const std::uint8_t* head,
                 std::size_t headSize, const std::uint8_t* body, std::size_t bodySize);
    bool sendWhatIsLeft();
    void sendOnThisThread();
    void sealAndSend(Datagram& datagram);
    template <typename Change> void betweenDatagrams(Change&& change);
    void advanceSession();
    void sendAllThatIsIn(Ring& ring);
    static void discardAllThatIsIn(Ring& ring);
    void runSenderThread();

    diagnostics::WireCounters& counters_;
    const SendDatagram sendDatagram_;
    const std::unique_ptr<thread::TurnQueue<Ring>> outbound_ =
        std::make_unique<thread::TurnQueue<Ring>>();

    // The turn guards these four: only the thread that has it reads or writes them.
    SOCKET socket_ = INVALID_SOCKET;
    sockaddr_in to_{};
    std::array<std::uint8_t, 4> token_{};
    std::array<std::uint8_t, 32> key_{};

    // Written with the turn, read by any thread. The counter is 64-bit so exhaustion goes silent
    // instead of wrapping the 32-bit wire field into nonce reuse.
    std::atomic<std::uint64_t> nextCounter_{1};
    std::atomic<std::uint32_t> session_{0};
    std::atomic<bool> open_{false};
    std::atomic<bool> oversizeLogged_{false};

    // The sender thread sleeps on the semaphore and is released once for every time a caller
    // stopped at kMostPerCall with datagrams left, or deferred a cold low-priority datagram.
    std::counting_semaphore<> handedOver_{0};
    std::atomic<bool> stopping_{false};
    std::thread thread_;
};

} // namespace dish::net
