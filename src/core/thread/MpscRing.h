// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace dish::thread {

// Bounded lock-free multi-producer, single-consumer ring buffer (Vyukov sequence ring).
// Any number of producer threads may call tryPush() concurrently with zero locks and zero heap
// allocations; one consumer thread drains via tryPop(). Capacity must be a power of two >= 2.
template <typename T, std::size_t Capacity> class MpscRing {
    static_assert(Capacity >= 2 && (Capacity & (Capacity - 1)) == 0, "Capacity must be power of 2");

  public:
    static constexpr std::size_t kCapacity = Capacity;

    MpscRing() {
        for (std::size_t i = 0; i < Capacity; ++i) {
            cells_[i].sequence.store(i, std::memory_order_relaxed);
        }
    }

    MpscRing(const MpscRing&) = delete;
    MpscRing& operator=(const MpscRing&) = delete;
    MpscRing(MpscRing&&) = delete;
    MpscRing& operator=(MpscRing&&) = delete;

    // Multi-producer: returns false when the ring is full.
    bool tryPush(const T& item) noexcept {
        std::size_t pos = enqueuePos_.value.load(std::memory_order_relaxed);
        for (;;) {
            Cell& cell = cells_[pos & kMask];
            const std::size_t seq = cell.sequence.load(std::memory_order_acquire);
            const auto diff = static_cast<std::ptrdiff_t>(seq - pos);
            if (diff == 0) {
                if (enqueuePos_.value.compare_exchange_weak(pos, pos + 1,
                                                            std::memory_order_relaxed)) {
                    cell.data = item;
                    cell.sequence.store(pos + 1, std::memory_order_release);
                    return true;
                }
                continue;
            }
            if (diff < 0) { return false; }
            pos = enqueuePos_.value.load(std::memory_order_relaxed);
        }
    }

    // Single-consumer: returns false when empty or the head producer has not yet finished writing.
    bool tryPop(T& out) noexcept {
        Cell& cell = cells_[dequeuePos_.value & kMask];
        const std::size_t seq = cell.sequence.load(std::memory_order_acquire);
        const auto diff = static_cast<std::ptrdiff_t>(seq - (dequeuePos_.value + 1));
        if (diff != 0) { return false; }
        out = cell.data;
        cell.sequence.store(dequeuePos_.value + Capacity, std::memory_order_release);
        ++dequeuePos_.value;
        return true;
    }

    // Single-consumer: true when an entry is ready to pop immediately.
    bool hasReady() const noexcept {
        const Cell& cell = cells_[dequeuePos_.value & kMask];
        return cell.sequence.load(std::memory_order_acquire) == dequeuePos_.value + 1;
    }

    // Single-consumer: true when any producer has claimed a slot ahead of the consumer (either
    // ready to pop or still copying its payload).
    bool hasPending() const noexcept {
        return enqueuePos_.value.load(std::memory_order_acquire) != dequeuePos_.value;
    }

  private:
    static constexpr std::size_t kMask = Capacity - 1;
    static constexpr std::size_t kLineBytes = 64;

    struct Cell {
        std::atomic<std::size_t> sequence{0};
        T data{};
    };

    // Explicit 64-byte padding separates enqueuePos_ from both cells_ and dequeuePos_ without
    // triggering MSVC /W4 /WX C4324 on enclosing types.
    struct AtomicPosition {
        std::atomic<std::size_t> value{0};
        std::array<char, kLineBytes - sizeof(std::atomic<std::size_t>)> padding{};
    };
    static_assert(sizeof(AtomicPosition) == kLineBytes);

    struct ConsumerPosition {
        std::size_t value = 0;
        std::array<char, kLineBytes - sizeof(std::size_t)> padding{};
    };
    static_assert(sizeof(ConsumerPosition) == kLineBytes);

    std::array<Cell, Capacity> cells_{};
    std::array<char, kLineBytes> cellsPad_{};
    AtomicPosition enqueuePos_{};
    ConsumerPosition dequeuePos_{};
};

} // namespace dish::thread
