// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Protocol v8 Multi-Stream & Cast control plane tests: DTO parsing & emission,
// v8 <-> legacy audio route translation, input policy badges, 429 pinBurned /
// retryAfterSec defensive handling, and HTTPClient v8 endpoints.

#include "FakeSatelliteRest.h"
#include "InstalledCatalog.h"
#include "Models/Models.h"
#include "Network/HTTPClient.h"
#include "Network/PairingOutcome.h"
#include "core/model/Protocol.h"
#include "core/screen/ScreenWire.h"

#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QThread>

#include <functional>
#include <optional>

namespace {

bool spinUntil(const std::function<bool()>& done, int limitMs = 2000) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < limitMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        if (!done()) { QThread::msleep(5); }
    }
    return done();
}

} // namespace

TEST_CASE("Protocol v8 constants, audio route translation, and input policy badges",
          "[protocol][v8][multistream]") {
    CHECK(dish::proto::kProtocolVersion == 8);
    CHECK(dish::proto::kProtocolVersionV8 == 8);
    CHECK(dish::proto::settledSpeaksV8(8));
    CHECK_FALSE(dish::proto::settledSpeaksV8(7));

    CHECK(dish::models::legacyAudioRouteToV8(QStringLiteral("picture")) ==
          QStringLiteral("with_video"));
    CHECK(dish::models::legacyAudioRouteToV8(QStringLiteral("device")) ==
          QStringLiteral("private_here"));
    CHECK(dish::models::legacyAudioRouteToV8(QStringLiteral("none")) == QStringLiteral("mute"));
    CHECK(dish::models::v8AudioRouteToLegacy(QStringLiteral("with_video")) ==
          QStringLiteral("picture"));
    CHECK(dish::models::v8AudioRouteToLegacy(QStringLiteral("private_here")) ==
          QStringLiteral("device"));
    CHECK(dish::models::v8AudioRouteToLegacy(QStringLiteral("mute")) == QStringLiteral("none"));

    CHECK(dish::models::inputPolicyDisplayLabel(QStringLiteral("interactive")) ==
          QStringLiteral("Interactive"));
    CHECK(dish::models::inputPolicyDisplayLabel(QStringLiteral("gamepad_only")) ==
          QStringLiteral("Gamepad only"));
    CHECK(dish::models::inputPolicyDisplayLabel(QStringLiteral("view_only")) ==
          QStringLiteral("View only"));

    // CastTargetGone wire byte & name round-trip.
    CHECK(dish::screen::endReasonName(dish::screen::EndReason::CastTargetGone) == "castTargetGone");
    CHECK(dish::screen::endReasonFromName("castTargetGone") ==
          dish::screen::EndReason::CastTargetGone);
    CHECK(dish::screen::endReasonFromWireByte(14U) == dish::screen::EndReason::CastTargetGone);
}

TEST_CASE(
    "Protocol v8 ScreenStateDto parses capacity, streams, roster, displays, and CastTargetDto",
    "[protocol][v8][models]") {
    const QJsonObject stateObj = QJsonDocument::fromJson(R"({
        "epoch": 12,
        "multiStream": true,
        "myRole": "admin",
        "myStreamId": "st-1",
        "myInputPolicy": "interactive",
        "capacity": {
            "activeStreams": 2,
            "maxStreams": 4,
            "supportsVirtualDisplays": true
        },
        "displays": [
            { "id": "disp-0", "label": "Primary Monitor", "width": 2560, "height": 1440, "refreshHz": 144, "hdr10": true, "primary": true, "isVirtual": false }
        ],
        "streams": [
            { "streamId": "st-1", "deviceId": "dev-a", "deviceName": "Laptop", "role": "admin", "displayId": "disp-0", "inputPolicy": "interactive", "audioRoute": "with_video", "isSelf": true },
            { "streamId": "st-2", "deviceId": "dev-b", "deviceName": "Living Room TV", "role": "guest", "displayId": "vdisp-1", "isVirtualDisplay": true, "inputPolicy": "gamepad_only", "audioRoute": "private_here", "isSelf": false }
        ],
        "roster": [
            { "deviceId": "dev-a", "deviceName": "Laptop", "role": "admin", "streamId": "st-1", "inputPolicy": "interactive", "inputPaused": false, "isSelf": true, "controllersBound": 1 },
            { "deviceId": "dev-b", "deviceName": "Living Room TV", "role": "guest", "streamId": "st-2", "inputPolicy": "gamepad_only", "inputPaused": true, "isSelf": false, "controllersBound": 2 }
        ],
        "video": { "on": "self" },
        "audio": { "on": "self", "route": "picture" }
    })")
                                     .object();

    const auto st = dish::models::ScreenStateDto::fromJson(stateObj);
    CHECK(st.multiStream);
    CHECK(st.myRole == QStringLiteral("admin"));
    CHECK(st.myStreamId == QStringLiteral("st-1"));
    REQUIRE(st.capacity.has_value());
    CHECK(st.capacity->activeStreams == 2);
    CHECK(st.capacity->maxStreams == 4);
    CHECK(st.capacity->supportsVirtualDisplays);
    REQUIRE(st.displays.size() == 1);
    CHECK(st.displays[0].hdr10);
    REQUIRE(st.streams.size() == 2);
    CHECK(st.streams[1].isVirtualDisplay);
    CHECK(st.streams[1].inputPolicy == QStringLiteral("gamepad_only"));
    REQUIRE(st.roster.size() == 2);
    CHECK(st.roster[1].inputPaused);
    CHECK(st.roster[1].controllersBound == 2);

    const QJsonObject targetsObj = QJsonDocument::fromJson(R"({
        "searching": false,
        "targets": [
            { "id": "dish:tv1", "kind": "dish_tv", "name": "Living Room TV", "model": "Android TV", "ip": "192.168.1.90", "nativeDish": true, "capabilityTier": "ultra" },
            { "id": "cast:tv1", "kind": "chromecast", "name": "Living Room TV", "model": "Chromecast", "ip": "192.168.1.90", "nativeDish": false }
        ]
    })")
                                       .object();
    const auto targets = dish::models::CastTargetsDto::fromJson(targetsObj);
    REQUIRE(targets.targets.size() == 2);
    CHECK(targets.targets[0].nativeDish);
    CHECK(targets.targets[0].capabilityTier == QStringLiteral("ultra"));
    CHECK(targets.targets[0].ip == QStringLiteral("192.168.1.90"));
}

TEST_CASE("Defensive 429 pinBurned / retryAfterSec parsing classifies PairingOutcome cleanly",
          "[pairing][v8]") {
    const auto burnedObj =
        QJsonDocument::fromJson(
            R"({"pinBurned":true,"retryAfterSec":30,"error":"Too many attempts"})")
            .object();
    auto burnedResp = dish::models::PairResponse::fromJson(burnedObj);
    burnedResp.httpStatus = 429;
    burnedResp.reachable = true;
    const auto burnedArm = dish::net::PairingOutcome::classify(burnedResp);
    REQUIRE(std::holds_alternative<dish::net::PairingOutcome::AuthRequired>(burnedArm));
    const auto& burnedAuth = std::get<dish::net::PairingOutcome::AuthRequired>(burnedArm);
    CHECK(burnedAuth.pinBurned);
    CHECK(burnedAuth.retryAfterSec == 30);

    const auto plainObj = QJsonDocument::fromJson(R"({"retryAfterSec":15})").object();
    auto plainResp = dish::models::PairResponse::fromJson(plainObj);
    plainResp.httpStatus = 429;
    plainResp.reachable = true;
    const auto plainArm = dish::net::PairingOutcome::classify(plainResp);
    REQUIRE(std::holds_alternative<dish::net::PairingOutcome::AuthRequired>(plainArm));
    const auto& plainAuth = std::get<dish::net::PairingOutcome::AuthRequired>(plainArm);
    CHECK(plainAuth.pinBurned);
    CHECK(plainAuth.retryAfterSec == 15);
}

TEST_CASE("HTTPClient routes Protocol v8 streams, displays, input-policy, panic-mute, and overlay",
          "[protocol][v8][http]") {
    dish::test::ensureApp();
    auto* fake = new dish::test::FakeSatelliteRest;
    dish::net::HTTPClient http(fake, nullptr);

    fake->answer(
        "GET", QStringLiteral("/api/screen/displays"),
        dish::test::CannedAnswer{
            200,
            R"({"displays":[{"id":"d0","label":"Main","virtual":false,"width":2560,"height":1440}]})"});
    fake->answer(
        "POST", QStringLiteral("/api/screen/streams"),
        dish::test::CannedAnswer{
            200,
            R"({"streamId":"st-9","epoch":22,"video":{"on":"self"},"audio":{"on":"self","route":"picture"}})"});
    fake->answer("POST", QStringLiteral("/api/screen/streams/st-9/input-policy"),
                 dish::test::CannedAnswer{200, R"({"epoch":22,"myInputPolicy":"gamepad_only"})"});
    fake->answer("POST", QStringLiteral("/api/screen/roster/panic-mute"),
                 dish::test::CannedAnswer{200, R"({"epoch":22})"});
    fake->answer(
        "DELETE", QStringLiteral("/api/screen/streams/st-9"),
        dish::test::CannedAnswer{
            200, R"({"epoch":23,"video":{"on":"none"},"audio":{"on":"none","route":"picture"}})"});
    fake->answer("POST", QStringLiteral("/api/screen/overlay"),
                 dish::test::CannedAnswer{200, R"({"ok":true})"});

    std::optional<dish::models::ScreenDisplaysDto> displays;
    http.getScreenDisplays(QStringLiteral("192.168.1.50"), 9443, QStringLiteral("dev-1"),
                           QStringLiteral("proof"),
                           [&](const dish::models::ScreenDisplaysDto& d) { displays = d; });
    REQUIRE(spinUntil([&] { return displays.has_value(); }));
    REQUIRE(displays->displays.size() == 1);
    CHECK(displays->displays[0].id == QStringLiteral("d0"));

    std::optional<dish::models::ScreenStreamResponseDto> created;
    dish::models::ScreenStreamCreateDto createReq;
    createReq.mode = QStringLiteral("virtual");
    createReq.audioRoute = QStringLiteral("with_video");
    http.postScreenStream(QStringLiteral("192.168.1.50"), 9443, QStringLiteral("dev-1"),
                          QStringLiteral("proof"), QStringLiteral("en-US"), createReq,
                          [&](const dish::models::ScreenStreamResponseDto& r) { created = r; });
    REQUIRE(spinUntil([&] { return created.has_value(); }));
    CHECK(created->streamId == QStringLiteral("st-9"));

    std::optional<dish::models::ScreenStateDto> policyState;
    http.postScreenStreamInputPolicy(
        QStringLiteral("192.168.1.50"), 9443, QStringLiteral("st-9"),
        QStringLiteral("gamepad_only"), QStringLiteral("dev-1"), QStringLiteral("proof"),
        QStringLiteral("en-US"), [&](const dish::models::ScreenStateDto& s) { policyState = s; });
    REQUIRE(spinUntil([&] { return policyState.has_value(); }));
    CHECK(policyState->myInputPolicy == QStringLiteral("gamepad_only"));

    std::optional<dish::models::ScreenStateDto> panicState;
    http.postScreenRosterPanicMute(QStringLiteral("192.168.1.50"), 9443, true,
                                   QStringLiteral("dev-1"), QStringLiteral("proof"),
                                   QStringLiteral("en-US"),
                                   [&](const dish::models::ScreenStateDto& s) { panicState = s; });
    REQUIRE(spinUntil([&] { return panicState.has_value(); }));
    CHECK(panicState->reachable);

    bool overlayOk = false;
    dish::models::ScreenOverlayPostDto ov;
    ov.mode = QStringLiteral("pinned");
    http.postScreenOverlay(QStringLiteral("192.168.1.50"), 9443, ov, QStringLiteral("dev-1"),
                           QStringLiteral("proof"),
                           [&](int status, bool reachable, const QString&) {
                               overlayOk = (status == 200 && reachable);
                           });
    REQUIRE(spinUntil([&] { return overlayOk; }));

    std::optional<dish::models::ScreenStateDto> deleted;
    http.deleteScreenStream(QStringLiteral("192.168.1.50"), 9443, QStringLiteral("st-9"),
                            QStringLiteral("dev-1"), QStringLiteral("proof"),
                            QStringLiteral("en-US"),
                            [&](const dish::models::ScreenStateDto& s) { deleted = s; });
    REQUIRE(spinUntil([&] { return deleted.has_value(); }));
    CHECK(deleted->epoch == 23U);
}
