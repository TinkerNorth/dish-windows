// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Stream-local monotonic clock (microseconds since stream creation) and
// shortest-RTT PING/PONG clock-offset estimator (satellite/docs/contract.md §Clocks).

#pragma once

#include "core/Bits.h"
#include "core/screen/ScreenWire.h"

#include <chrono>
#include <cstdint>
#include <limits>

namespace dish::screen {

inline constexpr std::uint64_t kUnknownUs = std::numeric_limits<std::uint64_t>::max();

class StreamClock {
  public:
    StreamClock() noexcept : origin_(std::chrono::steady_clock::now()) {}

    std::uint64_t nowUs() const noexcept {
        const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
                                 std::chrono::steady_clock::now() - origin_)
                                 .count();
        return elapsed > 0 ? static_cast<std::uint64_t>(elapsed) : 0ULL;
    }

  private:
    std::chrono::steady_clock::time_point origin_;
};

class ClockOffset {
  public:
    void take(const Pong& pong, std::uint64_t arrivedUs) noexcept {
        if (arrivedUs < pong.clientTimeUs || pong.hostSendUs < pong.hostReceiveUs) { return; }
        const std::uint64_t totalSpan = arrivedUs - pong.clientTimeUs;
        const std::uint64_t hostHold = pong.hostSendUs - pong.hostReceiveUs;
        const std::uint64_t rtt = totalSpan > hostHold ? (totalSpan - hostHold) : 0ULL;
        latestRoundTripUs_ = rtt;
        if (!known_ || rtt <= shortestRoundTripUs_) {
            known_ = true;
            shortestRoundTripUs_ = rtt;
            // Offset = hostMidpoint - clientMidpoint in signed 64-bit microseconds.
            const std::uint64_t clientMid = pong.clientTimeUs + (totalSpan / 2ULL);
            const std::uint64_t hostMid = pong.hostReceiveUs + (hostHold / 2ULL);
            offsetUs_ = static_cast<std::int64_t>(hostMid - clientMid);
        }
    }

    bool isKnown() const noexcept { return known_; }
    std::uint64_t latestRoundTripUs() const noexcept { return latestRoundTripUs_; }
    std::uint64_t shortestRoundTripUs() const noexcept { return shortestRoundTripUs_; }
    std::int64_t offsetUs() const noexcept { return offsetUs_; }

    // Translates a client stream-clock timestamp to low 32 bits of the host stream clock.
    std::uint32_t onHost(std::uint64_t clientUs) const noexcept {
        return bits::low32(clientUs + static_cast<std::uint64_t>(offsetUs_));
    }

  private:
    bool known_ = false;
    std::uint64_t latestRoundTripUs_ = 0ULL;
    std::uint64_t shortestRoundTripUs_ = 0ULL;
    std::int64_t offsetUs_ = 0;
};

} // namespace dish::screen
