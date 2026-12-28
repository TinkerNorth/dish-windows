// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Stream-local monotonic clock (microseconds since stream creation) and
// shortest-RTT PING/PONG clock-offset estimator (satellite/docs/contract.md §Clocks).

#pragma once

#include "core/Bits.h"
#include "core/screen/ScreenWire.h"

#include <array>
#include <chrono>
#include <cstddef>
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
    static constexpr std::size_t kWindowSize = 16U;

    void take(const Pong& pong, std::uint64_t arrivedUs) noexcept {
        if (arrivedUs < pong.clientTimeUs || pong.hostSendUs < pong.hostReceiveUs) { return; }
        const std::uint64_t totalSpan = arrivedUs - pong.clientTimeUs;
        const std::uint64_t hostHold = pong.hostSendUs - pong.hostReceiveUs;
        const std::uint64_t rtt = totalSpan > hostHold ? (totalSpan - hostHold) : 0ULL;
        const std::uint64_t clientMid = pong.clientTimeUs + (totalSpan / 2ULL);
        const std::uint64_t hostMid = pong.hostReceiveUs + (hostHold / 2ULL);
        const auto sampleOffset = static_cast<std::int64_t>(hostMid - clientMid);

        latestRoundTripUs_ = rtt;
        samples_[writeIdx_] = Sample{rtt, sampleOffset};
        writeIdx_ = (writeIdx_ + 1U) % kWindowSize;
        if (count_ < kWindowSize) { ++count_; }

        // Pick the minimum-RTT sample inside the 16-sample sliding window so
        // multi-hour crystal clock drift is tracked instead of freezing forever.
        std::size_t bestIdx = 0U;
        for (std::size_t i = 1U; i < count_; ++i) {
            if (samples_[i].rttUs <= samples_[bestIdx].rttUs) { bestIdx = i; }
        }
        known_ = true;
        shortestRoundTripUs_ = samples_[bestIdx].rttUs;
        offsetUs_ = samples_[bestIdx].offsetUs;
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
    struct Sample {
        std::uint64_t rttUs = 0ULL;
        std::int64_t offsetUs = 0;
    };

    std::array<Sample, kWindowSize> samples_{};
    std::size_t writeIdx_ = 0U;
    std::size_t count_ = 0U;
    bool known_ = false;
    std::uint64_t latestRoundTripUs_ = 0ULL;
    std::uint64_t shortestRoundTripUs_ = 0ULL;
    std::int64_t offsetUs_ = 0;
};

} // namespace dish::screen
