// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include "Models/Models.h"
#include "core/model/UserNotice.h"

#include <QString>

#include <optional>
#include <variant>

namespace dish::net {

// What one pairing reply means, as the arm the manager visits.
//
// The exchange itself (POST /api/pair and GET /api/pair/status) goes through
// HTTPClient like every other call to the satellite, so it passes the same TOFU
// pin gate on the same thread. Only the reading of the reply is its own concern.
struct PairingOutcome {
    // Arms map 1:1 onto reducer::PairVerdict; the success arm carries the shared
    // key directly.
    struct Success {
        QString sharedKeyHex;
    };
    struct Pending {}; // Path B accepted - poll /api/pair/status
    struct AuthRequired {
        bool pinBurned = false;
        int retryAfterSec = 0;
        bool windowClosed = false;
        bool rateLimited = false;
    }; // reachable, no key - wrong PIN, 403 pairingWindowClosed, or 429 rateLimited/pinBurned
    // 409 - protocol skew, with the satellite's range (0 where the body named no bound)
    struct VersionMismatch {
        int supported = 0;
        int supportedMin = 0;
    };
    struct IdentityChanged {}; // TOFU pin mismatch - terminal, forget and pair again
    struct Unreachable {
        models::UserNotice error;
    };
    using Arm =
        std::variant<Success, Pending, AuthRequired, VersionMismatch, Unreachable, IdentityChanged>;

    // `pinMismatch` rides beside the reply because the TOFU gate aborts before any
    // body arrives: a changed certificate and a dead link would otherwise read
    // the same.
    static Arm classify(const models::PairResponse& response, bool pinMismatch = false);
};

} // namespace dish::net
