// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <semaphore>
#include <utility>

namespace dish::thread {

// The satellite's WorkerWake: a worker sleeps on a counting semaphore that a producer releases only
// after it sees the worker asleep, so a busy stream costs its producer one load and no system call.
// The worker announces it is going to sleep before it checks for work one last time; a producer
// publishes its work before it looks, so one of the two always sees the other (both sequentially
// consistent).
class WorkerWake {
  public:
    void notify() noexcept {
        // Defense-in-depth Dekker barrier so sleeping_.load cannot hoist ahead of a
        // caller's preceding store on x86-64 TSO or ARM64.
        std::atomic_thread_fence(std::memory_order_seq_cst);
        if (sleeping_.load(std::memory_order_seq_cst) &&
            sleeping_.exchange(false, std::memory_order_seq_cst)) {
            wake_.release();
        }
    }

    template <typename HasWork> void sleepUnless(HasWork&& hasWork) {
        sleeping_.store(true, std::memory_order_seq_cst);
        const bool waited = !hasWork();
        if (waited) { wake_.acquire(); }
        if (!sleeping_.exchange(false, std::memory_order_seq_cst) && !waited) { wake_.acquire(); }
    }

    // sleepUnless, but no later than `deadline`. A producer that saw this sleep owes it exactly
    // one release, and one that wins the race past the deadline still pays: the sleep takes that
    // release before it returns, so the semaphore is back at zero and the next sleep waits as long
    // as it should.
    template <typename HasWork, typename TimePoint>
    void sleepUnlessUntil(HasWork&& hasWork, const TimePoint& deadline) {
        sleeping_.store(true, std::memory_order_seq_cst);
        const bool tookRelease = !hasWork() && wake_.try_acquire_until(deadline);
        const bool producerFlippedIt = !sleeping_.exchange(false, std::memory_order_seq_cst);
        const bool releaseOwed = producerFlippedIt && !tookRelease;
        if (releaseOwed) { wake_.acquire(); }
    }

    template <typename HasWork> void sleepUnlessFor(HasWork&& hasWork, std::uint32_t timeoutMs) {
        sleepUnlessUntil(std::forward<HasWork>(hasWork),
                         std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs));
    }

  private:
    std::counting_semaphore<> wake_{0};
    std::atomic<bool> sleeping_{false};
};

} // namespace dish::thread
