// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// 16,384-packet sliding replay window (satellite/docs/contract.md §The media lane).
// Marks a packet number only after AEAD authentication succeeds.

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace dish::screen {

class ReplayWindow {
  public:
    static constexpr std::uint64_t kWindow = 16'384ULL;

    bool any() const noexcept { return any_; }
    std::uint64_t highest() const noexcept { return highest_; }

    bool mayAccept(std::uint64_t number) const noexcept {
        if (!any_) { return true; }
        if (number > highest_) { return true; }
        const std::uint64_t back = highest_ - number;
        if (back >= kWindow) { return false; }
        return !bitAt(number);
    }

    void accept(std::uint64_t number) noexcept {
        if (!any_) {
            any_ = true;
            highest_ = number;
            setBit(number);
            return;
        }
        if (number > highest_) {
            const std::uint64_t step = number - highest_;
            if (step >= kWindow) {
                bits_.fill(0ULL);
            } else {
                for (std::uint64_t p = highest_ + 1ULL; p < number; ++p) { clearBit(p); }
            }
            highest_ = number;
        }
        setBit(number);
    }

    // Longest consecutive run of unaccepted packet numbers in (since, highest_], bounded to window.
    std::uint32_t longestGapSince(std::uint64_t since) const noexcept {
        if (!any_ || highest_ <= since) { return 0U; }
        const std::uint64_t floor = highest_ >= kWindow ? (highest_ - kWindow + 1ULL) : 0ULL;
        const std::uint64_t start = std::max(since + std::uint64_t{1}, floor);
        std::uint32_t best = 0U;
        std::uint32_t run = 0U;
        // highest_ is always marked accepted (bitAt(highest_) == true), so iterating
        // strictly below highest_ gives the exact same max gap and cannot wrap at UINT64_MAX.
        for (std::uint64_t p = start; p < highest_; ++p) {
            if (bitAt(p)) {
                run = 0U;
            } else {
                ++run;
                if (run > best) { best = run; }
            }
        }
        return best;
    }

  private:
    static constexpr std::size_t kWordBits = 64;
    static constexpr std::size_t kWords = static_cast<std::size_t>(kWindow) / kWordBits;

    bool bitAt(std::uint64_t number) const noexcept {
        const auto idx = static_cast<std::size_t>(number % kWindow);
        return ((bits_[idx / kWordBits] >> (idx % kWordBits)) & 1ULL) != 0ULL;
    }

    void setBit(std::uint64_t number) noexcept {
        const auto idx = static_cast<std::size_t>(number % kWindow);
        bits_[idx / kWordBits] |= (std::uint64_t{1} << (idx % kWordBits));
    }

    void clearBit(std::uint64_t number) noexcept {
        const auto idx = static_cast<std::size_t>(number % kWindow);
        bits_[idx / kWordBits] &= ~(std::uint64_t{1} << (idx % kWordBits));
    }

    bool any_ = false;
    std::uint64_t highest_ = 0ULL;
    std::array<std::uint64_t, kWords> bits_{};
};

} // namespace dish::screen
