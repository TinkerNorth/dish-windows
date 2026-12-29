// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Asynchronous off-GUI teardown queue for SatelliteClient instances. Joining
// UDP receive/TX/heartbeat threads and closing Winsock/qWave handles runs on a
// dedicated Background worker thread so GUI disconnects and reconnects never
// stall the Qt event loop.

#pragma once

#include "Network/SatelliteClient.h"
#include "core/thread/TrackedMutex.h"
#include "core/thread/WorkerWake.h"

#include <atomic>
#include <cstddef>
#include <deque>
#include <memory>
#include <thread>

namespace dish::net {

class ClientReaper {
  public:
    ClientReaper();
    ~ClientReaper();

    ClientReaper(const ClientReaper&) = delete;
    ClientReaper& operator=(const ClientReaper&) = delete;

    // Hands ownership of `client` to the background reaper thread and returns
    // immediately (non-blocking on the GUI thread).
    void retire(std::shared_ptr<SatelliteClient> client);

    // Blocks until every retired client submitted prior to this call has
    // finished closing its threads and socket. Called during shutdown so no
    // callbacks outlive the owning WifiConnectionManager.
    void drain();

    std::size_t pendingCount() const;

  private:
    void workerLoop();

    mutable thread::TrackedMutex mtx_{"wifi.reaper"};
    std::deque<std::shared_ptr<SatelliteClient>> queue_;
    std::atomic<bool> stopping_{false};
    std::atomic<std::size_t> inFlight_{0U};
    thread::WorkerWake wake_;
    thread::WorkerWake drainedWake_;
    std::thread worker_;
};

} // namespace dish::net
