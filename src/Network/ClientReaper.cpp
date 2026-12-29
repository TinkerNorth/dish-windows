// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Network/ClientReaper.h"

#include <mutex>
#include <utility>

namespace dish::net {

ClientReaper::ClientReaper() : worker_([this] { workerLoop(); }) {}

ClientReaper::~ClientReaper() {
    drain();
    stopping_.store(true, std::memory_order_release);
    wake_.notify();
    if (worker_.joinable()) { worker_.join(); }
}

void ClientReaper::retire(std::shared_ptr<SatelliteClient> client) {
    if (!client) { return; }
    {
        const std::lock_guard<thread::TrackedMutex> lock(mtx_);
        // Increment inFlight_ under mtx_ before pushing onto queue_ so workerLoop()
        // can never pop/decrement before retire() increments, and drain() can never
        // observe queue_.empty() && inFlight_ == 0 while a retirement is still running.
        inFlight_.fetch_add(1U, std::memory_order_acq_rel);
        queue_.push_back(std::move(client));
    }
    wake_.notify();
}

void ClientReaper::drain() {
    for (;;) {
        if (inFlight_.load(std::memory_order_acquire) == 0U) {
            const std::lock_guard<thread::TrackedMutex> lock(mtx_);
            if (queue_.empty()) { return; }
        }
        drainedWake_.sleepUnlessFor(
            [this] { return inFlight_.load(std::memory_order_acquire) == 0U; }, 50U);
    }
}

std::size_t ClientReaper::pendingCount() const { return inFlight_.load(std::memory_order_acquire); }

void ClientReaper::workerLoop() {
    const thread::ScopedThreadRole role(thread::ThreadRole::Other);
    for (;;) {
        std::shared_ptr<SatelliteClient> next;
        {
            const std::lock_guard<thread::TrackedMutex> lock(mtx_);
            if (!queue_.empty()) {
                next = std::move(queue_.front());
                queue_.pop_front();
            }
        }
        if (next) {
            next->closeSocket();
            next.reset();
            const std::size_t prev = inFlight_.fetch_sub(1U, std::memory_order_acq_rel);
            if (prev <= 1U) { drainedWake_.notify(); }
            continue;
        }
        if (stopping_.load(std::memory_order_acquire)) { break; }
        wake_.sleepUnless([this] {
            if (stopping_.load(std::memory_order_acquire)) { return true; }
            const std::lock_guard<thread::TrackedMutex> lock(mtx_);
            return !queue_.empty();
        });
    }
}

} // namespace dish::net
