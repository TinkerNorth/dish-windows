// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// 10-second sliding minimum over 1-second buckets, tracking the baseline
// one-way arrival delay for M8 late-datagram reporting (satellite/docs/contract.md
// §A path that is behind).

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace dish::screen {

class WindowedMinimum {
  public:
    static constexpr std::uint64_t kWindowUs = 10'000'000ULL;

    void add(std::int64_t sample, std::uint64_t nowUs) noexcept {
        const std::uint64_t slot = (nowUs / kBucketUs) + 1ULL;
        Bucket& bucket = buckets_[static_cast<std::size_t>((slot - 1ULL) % kBuckets)];
        if (bucket.slot != slot || sample < bucket.minimum) {
            bucket.slot = slot;
            bucket.minimum = sample;
        }
    }

    std::optional<std::int64_t> value(std::uint64_t nowUs) const noexcept {
        const std::uint64_t currentSlot = (nowUs / kBucketUs) + 1ULL;
        const std::uint64_t minValidSlot =
            currentSlot >= kBuckets ? (currentSlot - kBuckets + 1ULL) : 1ULL;
        std::optional<std::int64_t> best;
        for (const Bucket& bucket : buckets_) {
            if (bucket.slot == 0ULL || bucket.slot < minValidSlot || bucket.slot > currentSlot) {
                continue;
            }
            if (!best.has_value() || bucket.minimum < *best) { best = bucket.minimum; }
        }
        return best;
    }

    void reset() noexcept { buckets_ = {}; }

  private:
    static constexpr std::size_t kBuckets = 10;
    static constexpr std::uint64_t kBucketUs = kWindowUs / kBuckets;

    struct Bucket {
        std::uint64_t slot = 0ULL; // (nowUs / kBucketUs) + 1; 0 means empty
        std::int64_t minimum = 0;
    };

    std::array<Bucket, kBuckets> buckets_{};
};

} // namespace dish::screen
