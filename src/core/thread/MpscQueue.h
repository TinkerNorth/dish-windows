// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <optional>
#include <type_traits>

namespace dish::thread {

namespace detail {

template <typename T> struct MpscCellFields {
    std::atomic<std::uint64_t> sequence{0};
    T item{};
};

// Explicit trailing padding rounds every cell up to a whole cache line without alignas(64),
// keeping enclosing classes (TurnQueue, SpeakerPlayoutEngine, etc.) free of MSVC /W4 /WX C4324.
template <typename T, std::size_t LineBytes,
          std::size_t Pad = (LineBytes - (sizeof(MpscCellFields<T>) % LineBytes)) % LineBytes>
struct MpscCell {
    std::atomic<std::uint64_t> sequence{0};
    T item{};
    std::array<char, Pad> padding{};
};

template <typename T, std::size_t LineBytes> struct MpscCell<T, LineBytes, 0> {
    std::atomic<std::uint64_t> sequence{0};
    T item{};
};

} // namespace detail

// The satellite's bounded multi-producer, single-consumer queue (Vyukov's): each cell carries a
// sequence that says whose turn it is, a producer claims a position with a compare-and-swap, and a
// full queue refuses the push. Neither side waits or locks.
template <typename T, std::size_t Capacity> class MpscQueue {
    static_assert(Capacity >= 2 && (Capacity & (Capacity - 1)) == 0, "a power of two");

  public:
    static constexpr std::size_t kCapacity = Capacity;

    MpscQueue() noexcept(std::is_nothrow_default_constructible_v<Cell>)
        : cells_{initCells(cellStorage_.data(), cellStorage_.size()), {}} {}
    MpscQueue(const MpscQueue&) = delete;
    MpscQueue& operator=(const MpscQueue&) = delete;
    MpscQueue(MpscQueue&&) = delete;
    MpscQueue& operator=(MpscQueue&&) = delete;
    ~MpscQueue() { cells_.value->~CellArray(); }

    // `fill` writes the claimed cell; false when the queue is full.
    template <typename Fill> bool push(Fill&& fill) noexcept {
        std::uint64_t pos = enqueuePos_.value.load(std::memory_order_relaxed);
        for (;;) {
            Cell& cell = (*cells_.value)[static_cast<std::size_t>(pos & kMask)];
            const std::uint64_t sequence = cell.sequence.load(std::memory_order_acquire);
            const auto lag = static_cast<std::int64_t>(sequence - pos);
            if (lag == 0) {
                if (enqueuePos_.value.compare_exchange_weak(pos, pos + 1, std::memory_order_seq_cst,
                                                            std::memory_order_relaxed)) {
                    fill(cell.item);
                    // Sequentially consistent so a WorkerWake::notify() that runs next cannot
                    // reorder ahead of publishing this cell (Dekker StoreLoad).
                    cell.sequence.store(pos + 1, std::memory_order_seq_cst);
                    return true;
                }
            } else if (lag < 0) {
                return false;
            } else {
                pos = enqueuePos_.value.load(std::memory_order_relaxed);
            }
        }
    }

    // The oldest item, used where it lies and its cell freed after; false when the queue is empty.
    template <typename Use> bool consume(Use&& use) noexcept {
        const std::uint64_t pos = dequeuePos_.value.load(std::memory_order_relaxed);
        Cell& cell = (*cells_.value)[static_cast<std::size_t>(pos & kMask)];
        if (cell.sequence.load(std::memory_order_acquire) != pos + 1) { return false; }
        use(cell.item);
        cell.sequence.store(pos + Capacity, std::memory_order_release);
        dequeuePos_.value.store(pos + 1, std::memory_order_release);
        return true;
    }

    // The oldest item, copied out; false when the queue is empty.
    bool pop(T& out) noexcept {
        return consume([&out](const T& item) { out = item; });
    }

    // The oldest item, returned by value; std::nullopt when the queue is empty.
    std::optional<T> tryPop() noexcept {
        std::optional<T> out;
        consume([&out](const T& item) { out = item; });
        return out;
    }

    bool empty() const noexcept {
        const std::uint64_t pos = dequeuePos_.value.load(std::memory_order_relaxed);
        const Cell& cell = (*cells_.value)[static_cast<std::size_t>(pos & kMask)];
        return cell.sequence.load(std::memory_order_seq_cst) != pos + 1;
    }

    // Single-consumer: true when any producer has claimed a slot ahead of the consumer (either
    // ready to pop or still writing its payload).
    bool hasPending() const noexcept {
        return enqueuePos_.value.load(std::memory_order_acquire) !=
               dequeuePos_.value.load(std::memory_order_relaxed);
    }

  private:
    static constexpr std::uint64_t kMask = Capacity - 1;
    static constexpr std::size_t kLineBytes = 64;

    using Cell = detail::MpscCell<T, kLineBytes>;
    using CellArray = std::array<Cell, Capacity>;
    static_assert(sizeof(Cell) % kLineBytes == 0, "each cell spans whole cache lines");
    static_assert(alignof(Cell) <= kLineBytes, "cell alignment fits inside a cache line");

    struct CellsSlot {
        CellArray* const value;
        std::array<char, kLineBytes - sizeof(CellArray*)> padding{};
    };
    static_assert(sizeof(CellsSlot) == kLineBytes);

    struct Position {
        std::atomic<std::uint64_t> value{0};
        std::array<char, kLineBytes - sizeof(std::atomic<std::uint64_t>)> padding{};
    };
    static_assert(sizeof(Position) == kLineBytes);

    static CellArray*
    initCells(std::byte* storage,
              std::size_t space) noexcept(std::is_nothrow_default_constructible_v<Cell>) {
        void* raw = storage;
        void* const aligned = std::align(kLineBytes, sizeof(CellArray), raw, space);
        auto* const array = ::new (aligned) CellArray();
        for (std::size_t i = 0; i < Capacity; ++i) {
            (*array)[i].sequence.store(i, std::memory_order_relaxed);
        }
        return array;
    }

    // Inline storage with kLineBytes slack aligned in initCells(): guarantees every Cell starts at
    // byte 0 of a 64-byte cache line (so a controller report shares the single line empty() just
    // read) without putting alignas(64) on Cell or MpscQueue. CellsSlot keeps the read-only
    // cells_.value pointer 64 bytes clear of enqueuePos_.value so producer CAS writes never bounce
    // the consumer's pointer line.
    alignas(Cell) std::array<std::byte, sizeof(CellArray) + kLineBytes> cellStorage_;
    CellsSlot cells_;
    Position enqueuePos_{};
    Position dequeuePos_{};
};

} // namespace dish::thread
