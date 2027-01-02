// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Protocol-1 PIN paths always answer HTTP 200, so classify() keys off ok/pending
// rather than the status. The one exception is 409, which marks protocol skew.

#include "Models/Models.h"
#include "Network/PairingOutcome.h"
#include "qml/UserNoticeCopy.h"

#include "InstalledCatalog.h"

#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QJsonObject>
#include <QString>

using dish::models::PairResponse;
using dish::net::PairingOutcome;

namespace {

template <typename Arm> bool holds(const PairingOutcome::Arm& o) {
    return std::holds_alternative<Arm>(o);
}

PairResponse reply200(bool ok, bool pending, const QString& key) {
    PairResponse r;
    r.httpStatus = 200;
    r.reachable = true;
    r.ok = ok;
    r.pending = pending;
    if (!key.isEmpty()) { r.sharedKey = key; }
    return r;
}

} // namespace

TEST_CASE("classify: Path-A ok + sharedKey -> Success", "[pairing]") {
    const auto o = PairingOutcome::classify(reply200(true, false, "abcd"));
    REQUIRE(holds<PairingOutcome::Success>(o));
    REQUIRE(std::get<PairingOutcome::Success>(o).sharedKeyHex == "abcd");
}

TEST_CASE("classify: Path-B pending -> Pending", "[pairing]") {
    REQUIRE(holds<PairingOutcome::Pending>(PairingOutcome::classify(reply200(false, true, ""))));
}

TEST_CASE("classify: reachable, no key, not pending -> AuthRequired", "[pairing]") {
    PairResponse r = reply200(false, false, "");
    r.error = QStringLiteral("invalid or expired PIN");
    REQUIRE(holds<PairingOutcome::AuthRequired>(PairingOutcome::classify(r)));
}

TEST_CASE("classify: 403 pairingWindowClosed and 429 rateLimited never become Pending",
          "[pairing][403][429]") {
    PairResponse closed;
    closed.httpStatus = 403;
    closed.reachable = true;
    closed.ok = false;
    closed.pending = true; // even a malformed 403 body must never start polling
    closed.error = QStringLiteral("pairingWindowClosed");
    const auto closedArm = PairingOutcome::classify(closed);
    REQUIRE(holds<PairingOutcome::AuthRequired>(closedArm));
    const auto& closedAuth = std::get<PairingOutcome::AuthRequired>(closedArm);
    CHECK(closedAuth.windowClosed);
    CHECK_FALSE(closedAuth.rateLimited);

    PairResponse limited;
    limited.httpStatus = 429;
    limited.reachable = true;
    limited.ok = false;
    limited.pending = true; // even a malformed 429 body must never start polling
    limited.error = QStringLiteral("rateLimited");
    limited.retryAfterSec = 25;
    const auto limitedArm = PairingOutcome::classify(limited);
    REQUIRE(holds<PairingOutcome::AuthRequired>(limitedArm));
    const auto& limitedAuth = std::get<PairingOutcome::AuthRequired>(limitedArm);
    CHECK(limitedAuth.rateLimited);
    CHECK(limitedAuth.pinBurned);
    CHECK_FALSE(limitedAuth.windowClosed);
    CHECK(limitedAuth.retryAfterSec == 25);
}

TEST_CASE("classify: ok=true but empty sharedKey is AuthRequired, not Success", "[pairing]") {
    // Defensive: caching an empty key would silently break every reconnect.
    REQUIRE(
        holds<PairingOutcome::AuthRequired>(PairingOutcome::classify(reply200(true, false, ""))));
}

TEST_CASE("classify: 409 -> VersionMismatch, carrying the satellite's range", "[pairing]") {
    PairResponse r;
    r.httpStatus = 409;
    r.reachable = true;
    r.supportedProtocol = 3;
    r.supportedProtocolMin = 1;
    const auto o = PairingOutcome::classify(r);
    REQUIRE(holds<PairingOutcome::VersionMismatch>(o));
    REQUIRE(std::get<PairingOutcome::VersionMismatch>(o).supported == 3);
    REQUIRE(std::get<PairingOutcome::VersionMismatch>(o).supportedMin == 1);
}

TEST_CASE("classify: a 409 whose body names no range carries zeros", "[pairing]") {
    PairResponse r;
    r.httpStatus = 409;
    r.reachable = true;
    const auto o = PairingOutcome::classify(r);
    REQUIRE(holds<PairingOutcome::VersionMismatch>(o));
    REQUIRE(std::get<PairingOutcome::VersionMismatch>(o).supported == 0);
    REQUIRE(std::get<PairingOutcome::VersionMismatch>(o).supportedMin == 0);
}

TEST_CASE("classify: unreachable surfaces a network message", "[pairing]") {
    PairResponse r;
    r.httpStatus = 0;
    r.reachable = false;
    r.error = QStringLiteral("connect timeout");
    const auto o = PairingOutcome::classify(r);
    REQUIRE(holds<PairingOutcome::Unreachable>(o));
    const auto& arm = std::get<PairingOutcome::Unreachable>(o);
    REQUIRE(arm.error.kind == dish::models::UserNoticeKind::RawDetail);
    REQUIRE(dish::qml::formatUserNotice(arm.error) == "connect timeout");
}

TEST_CASE("classify: unreachable without error falls back to default", "[pairing]") {
    PairResponse r;
    r.httpStatus = 0;
    r.reachable = false;
    const auto o = PairingOutcome::classify(r);
    REQUIRE(holds<PairingOutcome::Unreachable>(o));
    const auto& arm = std::get<PairingOutcome::Unreachable>(o);
    REQUIRE(arm.error.kind == dish::models::UserNoticeKind::ServerUnreachable);
    // Pin against the UI formatter's translate() call, so this stays green under every translator.
    REQUIRE(dish::qml::formatUserNotice(arm.error) ==
            QCoreApplication::translate("UserNoticeCopy", "Server unreachable"));
}

TEST_CASE("PairResponse::fromJson sets reachable=true on a parsed body", "[pairing]") {
    const auto r = PairResponse::fromJson(QJsonObject{{"ok", true}, {"sharedKey", "deadbeef"}});
    REQUIRE(r.ok);
    REQUIRE(r.reachable);
    REQUIRE(*r.sharedKey == "deadbeef");
}

TEST_CASE("classify: the unreachable fallback reads in the user's language", "[pairing][i18n]") {
    if (!dish::test::catalogsBuilt()) { SKIP("built without Qt LinguistTools"); }
    const dish::test::InstalledCatalog german(QStringLiteral("de_DE"));
    REQUIRE(german.loaded);
    const QString inGerman = german.lookup("UserNoticeCopy", QStringLiteral("Server unreachable"));
    REQUIRE_FALSE(inGerman.isEmpty());
    PairResponse r;
    r.httpStatus = 0;
    r.reachable = false;

    const auto o = PairingOutcome::classify(r);

    REQUIRE(
        dish::qml::formatUserNotice(std::get<PairingOutcome::Unreachable>(o).error).toStdString() ==
        inGerman.toStdString());
}
