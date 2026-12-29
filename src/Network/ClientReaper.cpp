// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Network/ClientReaper.h"

#include "core/thread/TrackedMutex.h"

#include <utility>

namespace dish::net {

ClientReaper::ClientReaper() { pool_.setMaxThreadCount(1); }

ClientReaper::~ClientReaper() { drain(); }

void ClientReaper::retire(std::shared_ptr<SatelliteClient> client) {
    if (!client) { return; }
    pending_.fetch_add(1U, std::memory_order_acq_rel);
    pool_.start([this, c = std::move(client)]() mutable {
        const thread::ScopedThreadRole role(thread::ThreadRole::Other);
        c->closeSocket();
        c.reset();
        pending_.fetch_sub(1U, std::memory_order_acq_rel);
    });
}

void ClientReaper::drain() { pool_.waitForDone(); }

std::size_t ClientReaper::pendingCount() const { return pending_.load(std::memory_order_acquire); }

} // namespace dish::net
