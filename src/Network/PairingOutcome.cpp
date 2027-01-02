// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Network/PairingOutcome.h"

#include "core/reducer/RestOutcome.h"

namespace dish::net {

PairingOutcome::Arm PairingOutcome::classify(const models::PairResponse& response,
                                             bool pinMismatch) {
    reducer::PairReply r;
    r.status = response.httpStatus;
    r.bodyParsed = response.reachable;
    r.ok = response.ok;
    r.pending = response.pending;
    r.hasSharedKey = response.sharedKey.has_value() && !response.sharedKey->isEmpty();
    r.pinMismatch = pinMismatch;
    switch (reducer::classifyPair(r)) {
    case reducer::PairVerdict::Success:
        // classifyPair only says Success when hasSharedKey, which is exactly
        // this optional being engaged; value_or keeps that local rather than
        // asking a reader to carry the invariant across two files.
        return Success{response.sharedKey.value_or(QString())};
    case reducer::PairVerdict::Pending:
        return Pending{};
    case reducer::PairVerdict::AuthRequired: {
        const QString err = response.error.value_or(QString());
        const bool windowClosed =
            response.httpStatus == 403 ||
            err.compare(QLatin1String("pairingWindowClosed"), Qt::CaseInsensitive) == 0;
        const bool rateLimited =
            response.httpStatus == 429 || response.pinBurned ||
            err.compare(QLatin1String("rateLimited"), Qt::CaseInsensitive) == 0 ||
            err.compare(QLatin1String("pinBurned"), Qt::CaseInsensitive) == 0;
        return AuthRequired{rateLimited, response.retryAfterSec, windowClosed, rateLimited};
    }
    case reducer::PairVerdict::VersionMismatch:
        return VersionMismatch{response.supportedProtocol, response.supportedProtocolMin};
    case reducer::PairVerdict::IdentityChanged:
        return IdentityChanged{};
    case reducer::PairVerdict::Unreachable:
        break;
    }
    if (response.error.has_value() && !response.error->isEmpty()) {
        return Unreachable{
            models::UserNotice{models::UserNoticeKind::RawDetail, response.error->toStdString()}};
    }
    return Unreachable{models::UserNotice{models::UserNoticeKind::ServerUnreachable}};
}

} // namespace dish::net
