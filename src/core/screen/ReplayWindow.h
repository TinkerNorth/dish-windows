// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// 16,384-packet sliding replay window (satellite/docs/contract.md §The media lane).
// Marks a packet number only after AEAD authentication succeeds.
// Uses 64-bit word skipping in longestGapSince() so full/empty words advance in O(1).

#pragma once

#include <algorithm>
#include <array>
#include <bit>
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
    // Scans 64 bits at a time via countr_zero / countl_zero for zero-overhead 60-120 Hz reporting.
    std::uint32_t longestGapSince(std::uint64_t since) const noexcept {
        if (!any_ || highest_ <= since) { return 0U; }
        const std::uint64_t floor = highest_ >= kWindow ? (highest_ - kWindow + 1ULL) : 0ULL;
        const std::uint64_t start = std::max(since + std::uint64_t{1}, floor);
        if (start >= highest_) { return 0U; }

        std::uint64_t remaining = highest_ - start;
        std::uint64_t p = start;
        std::uint32_t best = 0U;
        std::uint32_t run = 0U;

        while (remaining > 0ULL) {
            const auto slot = static_cast<std::size_t>(p % kWindow);
            const std::size_t wordIdx = slot / kWordBits;
            const auto bitOff = static_cast<unsigned int>(slot % kWordBits);
            const auto chunk =
                static_cast<unsigned int>(std::min<std::uint64_t>(remaining, kWordBits - bitOff));

            const std::uint64_t shifted = bits_[wordIdx] >> bitOff;
            const std::uint64_t chunkMask =
                chunk == kWordBits ? ~std::uint64_t{0} : ((std::uint64_t{1} << chunk) - 1ULL);
            const std::uint64_t accepted = shifted & chunkMask;

            if (accepted == chunkMask) {
                // Every packet in this chunk arrived.
                run = 0U;
            } else if (accepted == 0ULL) {
                // Every packet in this chunk is missing.
                run += chunk;
                if (run > best) { best = run; }
            } else {
                // Mixed chunk: scan alternating runs of 0-bits and 1-bits via ctz.
                std::uint64_t bitsLeft = accepted;
                unsigned int pos = 0U;
                while (pos < chunk) {
                    if ((bitsLeft & 1ULL) == 0ULL) {
                        const auto zeros = std::min<unsigned int>(
                            static_cast<unsigned int>(std::countr_zero(bitsLeft)), chunk - pos);
                        run += zeros;
                        if (run > best) { best = run; }
                        pos += zeros;
                        bitsLeft = zeros >= kWordBits ? 0ULL : (bitsLeft >> zeros);
                    } else {
                        run = 0U;
                        const auto ones = std::min<unsigned int>(
                            static_cast<unsigned int>(std::countr_one(bitsLeft)), chunk - pos);
                        pos += ones;
                        bitsLeft = ones >= kWordBits ? 0ULL : (bitsLeft >> ones);
                    }
                }
            }
            p += chunk;
            remaining -= chunk;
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
