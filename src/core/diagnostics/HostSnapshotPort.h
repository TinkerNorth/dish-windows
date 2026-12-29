// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure port interface for fetching per-host connection diagnostics snapshots so
// source/http/ConnectionSnapshotGateway depends downward on core/ rather than
// upward on composer/HostSnapshotCollector.

#pragma once

#include "core/diagnostics/Json.h"

#include <functional>
#include <optional>
#include <string>

namespace dish::composer {

// The route's answer as the gateway read it: `snapshot` only when the body was
// a JSON object of the connection-diagnostics format, already converted.
struct SnapshotFetchReply {
    int status = 0;
    bool timedOut = false;
    std::optional<diagnostics::Json> snapshot;
};

class HostSnapshotGateway {
  public:
    using Reply = std::function<void(SnapshotFetchReply)>;
    virtual ~HostSnapshotGateway() = default;
    // Answers exactly once, from the event loop; within kSnapshotTimeoutMs or
    // as a timeout.
    virtual void fetch(const std::string& connectionKey, Reply reply) = 0;

  protected:
    HostSnapshotGateway() = default;
    HostSnapshotGateway(const HostSnapshotGateway&) = default;
    HostSnapshotGateway& operator=(const HostSnapshotGateway&) = default;
};

} // namespace dish::composer
