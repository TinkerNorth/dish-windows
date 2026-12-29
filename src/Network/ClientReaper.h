// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Asynchronous off-GUI teardown queue for SatelliteClient instances. Joining
// UDP receive/TX/heartbeat threads and closing Winsock/qWave handles runs on a
// dedicated Background worker thread so GUI disconnects and reconnects never
// stall the Qt event loop.

#pragma once

#include "Network/SatelliteClient.h"

#include <QThreadPool>

#include <atomic>
#include <cstddef>
#include <memory>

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
    QThreadPool pool_;
    std::atomic<std::size_t> pending_{0U};
};

} // namespace dish::net
