// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The support report's thin edge to each Satellite's connection-diagnostics
// route (docs/diagnostics-bundle.md, "The hosts, from both ends"). Validates
// that the body is a JSON object of the connection-diagnostics format and
// returns compact UTF-8 JSON text for DiagnosticsBundleJson to embed & scrub.

#pragma once

#include "core/diagnostics/HostSnapshotPort.h"

#include <QByteArray>
#include <QString>

#include <functional>
#include <optional>
#include <string>

namespace dish::source {

// The body as validated compact UTF-8 JSON text: empty unless it is an object
// whose `format` is the route's own.
std::optional<std::string> connectionSnapshotFromBody(const QByteArray& body);

class ConnectionSnapshotGateway : public composer::HostSnapshotGateway {
  public:
    // The answer as the network layer heard it: the status (0 for none), whether the deadline
    // passed first, and the body.
    using RawReply = std::function<void(int status, bool timedOut, const QByteArray& body)>;
    // Sends the GET for one link, or answers at once with status 0 when it could not.
    using Fetch =
        std::function<void(const QString& connectionKey, int timeoutMs, const RawReply& reply)>;

    explicit ConnectionSnapshotGateway(Fetch fetch);

    void fetch(const std::string& connectionKey, Reply reply) override;

  private:
    Fetch fetch_;
};

} // namespace dish::source
