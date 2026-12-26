// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Tracks decoder queue depth, BEHIND signalling, 100 ms hold-back learning,
// 2 s stall detection, and M7 decode10us (rolling mean of last 4 inter-picture
// decode durations while a frame was waiting, each forgotten after 2 s).
// See satellite/docs/contract.md §A viewer that is behind.

#pragma once

#include "core/screen/ScreenWire.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace dish::screen {

class DecoderLoad {
  public:
    static constexpr std::uint64_t kNever = UINT64_MAX;
    static constexpr std::uint32_t kWaitingAtPicture = 2;
    static constexpr std::uint32_t kWaitingAtAnyTime = 4;
    static constexpr std::uint64_t kLongestBehindUs = 100'000ULL;
    static constexpr std::uint64_t kStoppedAfterUs = 2'000'000ULL;
    static constexpr std::uint64_t kDecodeSampleMaxAgeUs = 2'000'000ULL;
    static constexpr std::uint32_t kMostHeldAtFirst = 3;

    void startOver() noexcept { *this = DecoderLoad{}; }

    void given(std::uint32_t frame, std::uint64_t nowUs) noexcept {
        if (count_ == kMostFollowed) { forgetOldest(); }
        frames_[(first_ + count_) % kMostFollowed] = frame;
        ++count_;
        if (givenAtUs_ == kNever) { givenAtUs_ = nowUs; }
        lastGivenUs_ = nowUs;
        givenSinceTaught_ = true;
    }

    // Marks that `frame` left the decoder (and implicitly any earlier frames the
    // decoder discarded/coalesced).
    void left(std::uint32_t frame) noexcept {
        std::size_t at = 0;
        while (at < count_ && frames_[(first_ + at) % kMostFollowed] != frame) { ++at; }
        const std::size_t gone = at == count_ ? std::min<std::size_t>(count_, 1U) : (at + 1U);
        for (std::size_t i = 0; i < gone; ++i) { forgetOldest(); }
        hasLeft_ = true;
    }

    // Updates BEHIND, hold-back estimate, and M7 decode10us after processing inputs/outputs.
    void judge(std::size_t atTheDoor, std::uint64_t nowUs) noexcept {
        const auto held = static_cast<std::uint32_t>(count_ + atTheDoor);
        if (hasLeft_) {
            hasLeft_ = false;
            if (hasPrevLeft_ && waitingAtLastLeft_ && nowUs >= lastLeftAtUs_) {
                recordDecodeTime(nowUs - lastLeftAtUs_, nowUs);
            }
            learnFrom(held, nowUs);
            waitingAtLastLeft_ = held > keepsUpWith_;
            lastLeftAtUs_ = nowUs;
            hasPrevLeft_ = true;
            givenAtUs_ = (count_ == 0U && atTheDoor == 0U) ? kNever : nowUs;
            behindSinceUs_ = nowUs;
            behind_ = held >= keepsUpWith_ + kWaitingAtPicture;
            return;
        }
        if (givenAtUs_ == kNever && atTheDoor != 0U) { givenAtUs_ = nowUs; }
        if (!behind_ && returnsPictures_ && held >= keepsUpWith_ + kWaitingAtAnyTime) {
            behind_ = true;
            behindSinceUs_ = nowUs;
        }
        if (behind_ && nowUs >= behindSinceUs_ && (nowUs - behindSinceUs_) >= kLongestBehindUs) {
            teach(held);
        }
    }

    bool isBehind() const noexcept { return behind_; }
    bool returnsPictures() const noexcept { return returnsPictures_; }

    bool hasStopped(std::uint64_t nowUs) const noexcept {
        return givenAtUs_ != kNever && nowUs >= givenAtUs_ &&
               (nowUs - givenAtUs_) >= kStoppedAfterUs;
    }

    // Mean of up to 4 recent inter-picture decode durations (measured when a frame
    // was already waiting as the prior picture left), each forgotten after 2 s,
    // expressed in units of 10 us (0 when none valid, saturating at 65,535).
    std::uint16_t decode10us(std::uint64_t nowUs) const noexcept {
        std::uint64_t sumUs = 0ULL;
        std::uint32_t valid = 0U;
        for (const DecodeSample& sample : decodeSamples_) {
            if (!sample.valid) { continue; }
            if (nowUs < sample.recordedAtUs ||
                (nowUs - sample.recordedAtUs) >= kDecodeSampleMaxAgeUs) {
                continue;
            }
            sumUs += sample.durationUs;
            ++valid;
        }
        if (valid == 0U) { return 0U; }
        const std::uint64_t meanUs = sumUs / valid;
        return saturate16((meanUs + 5ULL) / 10ULL);
    }

    std::uint64_t nextUs() const noexcept {
        const std::uint64_t stopped =
            givenAtUs_ == kNever ? kNever : (givenAtUs_ + kStoppedAfterUs);
        return behind_ ? std::min(stopped, behindSinceUs_ + kLongestBehindUs) : stopped;
    }

  private:
    static constexpr std::size_t kMostFollowed = 128;
    static constexpr std::size_t kDecodeSamples = 4;

    struct DecodeSample {
        bool valid = false;
        std::uint64_t durationUs = 0ULL;
        std::uint64_t recordedAtUs = 0ULL;
    };

    void forgetOldest() noexcept {
        first_ = (first_ + 1U) % kMostFollowed;
        --count_;
    }

    void recordDecodeTime(std::uint64_t durationUs, std::uint64_t nowUs) noexcept {
        decodeSamples_[decodeSampleNext_] = DecodeSample{true, durationUs, nowUs};
        decodeSampleNext_ = (decodeSampleNext_ + 1U) % kDecodeSamples;
    }

    void learnFrom(std::uint32_t held, std::uint64_t nowUs) noexcept {
        if (!returnsPictures_) {
            returnsPictures_ = true;
            keepsUpWith_ = std::min(held, kMostHeldAtFirst);
            return;
        }
        const bool isSpurred =
            givenSinceTaught_ && nowUs >= lastGivenUs_ && (nowUs - lastGivenUs_) < kLongestBehindUs;
        if (isTaught_ && !isSpurred) { keepsUpWith_ = beforeTaught_; }
        keepsUpWith_ = std::min(keepsUpWith_, held);
        isTaught_ = isTaught_ && keepsUpWith_ > beforeTaught_;
    }

    void teach(std::uint32_t held) noexcept {
        if (!isTaught_) { beforeTaught_ = keepsUpWith_; }
        keepsUpWith_ = held;
        isTaught_ = true;
        givenSinceTaught_ = false;
        behind_ = false;
    }

    std::array<std::uint32_t, kMostFollowed> frames_{};
    std::size_t first_ = 0U;
    std::size_t count_ = 0U;
    std::uint32_t keepsUpWith_ = 0U;
    std::uint32_t beforeTaught_ = 0U;
    std::uint64_t givenAtUs_ = kNever;
    std::uint64_t lastGivenUs_ = 0ULL;
    std::uint64_t behindSinceUs_ = 0ULL;
    bool returnsPictures_ = false;
    bool hasLeft_ = false;
    bool behind_ = false;
    bool isTaught_ = false;
    bool givenSinceTaught_ = false;

    // M7 decode10us state.
    bool hasPrevLeft_ = false;
    bool waitingAtLastLeft_ = false;
    std::uint64_t lastLeftAtUs_ = 0ULL;
    std::array<DecodeSample, kDecodeSamples> decodeSamples_{};
    std::size_t decodeSampleNext_ = 0U;
};

} // namespace dish::screen
