// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Protocol v8 Multi-Stream & Cast control plane tests aligned with live
// Satellite (`satellite/src/net/{screen_json,routes_client}.cpp`):
//   - Canonical v8 <-> legacy audio route translation
//   - Input policy display badges & CastTargetGone wire round-trip
//   - Live Satellite nested `multiStream` object, numeric streamId, ownerRole,
//     displaySourceId, displayKind, display kind, and object-or-null nativeDish
//   - Defensive 429 pinBurned / retryAfterSec classification
//   - HTTPClient v8 routes & exact JSON wire payloads (overlay, muted,
//     displaySource, audio.route, takeOver, compact {ok:true} replies)

#include "FakeSatelliteRest.h"
#include "InstalledCatalog.h"
#include "Models/Models.h"
#include "Network/HTTPClient.h"
#include "Network/PairingOutcome.h"
#include "core/model/Protocol.h"
#include "core/screen/ScreenWire.h"
#include "qml/MultiStreamMaps.h"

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

TEST_CASE("Protocol v8 constants, canonical audio route translation, and input policy badges",
          "[protocol][v8][multistream]") {
    CHECK(dish::proto::kProtocolVersion == 8);
    CHECK(dish::proto::kProtocolVersionV8 == 8);
    CHECK(dish::proto::settledSpeaksV8(8));
    CHECK_FALSE(dish::proto::settledSpeaksV8(7));

    CHECK(dish::models::legacyAudioRouteToV8(QStringLiteral("picture")) ==
          QStringLiteral("with_stream"));
    CHECK(dish::models::legacyAudioRouteToV8(QStringLiteral("device")) ==
          QStringLiteral("device_only"));
    CHECK(dish::models::legacyAudioRouteToV8(QStringLiteral("pc_only")) ==
          QStringLiteral("pc_only"));
    CHECK(dish::models::legacyAudioRouteToV8(QStringLiteral("both")) == QStringLiteral("both"));
    CHECK(dish::models::legacyAudioRouteToV8(QStringLiteral("none")) == QStringLiteral("off"));

    CHECK(dish::models::v8AudioRouteToLegacy(QStringLiteral("with_stream")) ==
          QStringLiteral("picture"));
    CHECK(dish::models::v8AudioRouteToLegacy(QStringLiteral("both")) == QStringLiteral("picture"));
    CHECK(dish::models::v8AudioRouteToLegacy(QStringLiteral("device_only")) ==
          QStringLiteral("device"));
    CHECK(dish::models::v8AudioRouteToLegacy(QStringLiteral("pc_only")) == QStringLiteral("none"));
    CHECK(dish::models::v8AudioRouteToLegacy(QStringLiteral("off")) == QStringLiteral("none"));

    CHECK(dish::qml::inputPolicyDisplayLabel(QStringLiteral("interactive")) ==
          QStringLiteral("Interactive"));
    CHECK(dish::qml::inputPolicyDisplayLabel(QStringLiteral("gamepad_only")) ==
          QStringLiteral("Gamepad only"));
    CHECK(dish::qml::inputPolicyDisplayLabel(QStringLiteral("view_only")) ==
          QStringLiteral("View only"));

    // ERR-WIRE-13: wire byte 14 is AdminStopped; CastTargetGone is client-local 255.
    CHECK(dish::screen::endReasonName(dish::screen::EndReason::AdminStopped) == "adminStopped");
    CHECK(dish::screen::endReasonFromName("adminStopped") == dish::screen::EndReason::AdminStopped);
    CHECK(dish::screen::endReasonFromWireByte(14U) == dish::screen::EndReason::AdminStopped);
    CHECK(dish::screen::endReasonName(dish::screen::EndReason::CastTargetGone) == "castTargetGone");
    CHECK(dish::screen::endReasonFromName("castTargetGone") ==
          dish::screen::EndReason::CastTargetGone);
    CHECK(static_cast<std::uint8_t>(dish::screen::EndReason::CastTargetGone) == 255U);
    CHECK(dish::screen::endReasonFromWireByte(255U) == dish::screen::EndReason::Stopped);
}

TEST_CASE("Protocol v8 ScreenStateDto and CastTargetDto parse live Satellite wire JSON",
          "[protocol][v8][models]") {
    // Exact shape emitted by satellite/src/net/screen_json.cpp:screenStateJson().
    const QJsonObject stateObj = QJsonDocument::fromJson(R"({
        "epoch": 12,
        "protocolVersion": 8,
        "video": { "on": "self" },
        "audio": { "on": "self", "route": "picture" },
        "stream": { "id": 7, "port": 9877, "salt": "00112233445566778899aabbccddeeff" },
        "multiStream": {
            "maxStreams": 4,
            "maxCastLanes": 2,
            "maxVirtualDisplays": 2,
            "activeVirtualDisplays": 1,
            "panicMutedGuests": true,
            "displays": [
                { "id": "disp-0", "kind": "physical", "label": "Primary Monitor", "width": 2560, "height": 1440, "refreshHz": 144, "hdr10": true, "primary": true, "attachCount": 1 },
                { "id": "vdisp-1", "kind": "virtual", "label": "Virtual 1", "width": 1920, "height": 1080, "refreshHz": 60, "hdr10": false, "primary": false, "attachCount": 1 }
            ],
            "streams": [
                { "streamId": 7, "transport": "dish_udp", "state": "active", "ownerRole": "admin", "deviceId": "dev-a", "deviceName": "Laptop", "displaySourceId": "disp-0", "displayKind": "physical", "hasVideo": true, "hasAudio": true, "inputPolicy": "interactive", "audioRoute": "with_stream" },
                { "streamId": 8, "transport": "dish_udp", "state": "active", "ownerRole": "guest", "deviceId": "dev-b", "deviceName": "Living Room TV", "displaySourceId": "vdisp-1", "displayKind": "virtual", "hasVideo": true, "hasAudio": true, "inputPolicy": "gamepad_only", "audioRoute": "device_only" }
            ]
        }
    })")
                                     .object();

    const auto st = dish::models::ScreenStateDto::fromJson(stateObj);
    CHECK(st.multiStream);
    CHECK(st.myRole == QStringLiteral("admin"));
    CHECK(st.myStreamId == QStringLiteral("7"));
    CHECK(st.myInputPolicy == QStringLiteral("interactive"));
    REQUIRE(st.capacity.has_value());
    CHECK(st.capacity->activeStreams == 2);
    CHECK(st.capacity->maxStreams == 4);
    CHECK(st.capacity->maxCastLanes == 2);
    CHECK(st.capacity->maxVirtualDisplays == 2);
    CHECK(st.capacity->activeVirtualDisplays == 1);
    CHECK(st.capacity->supportsVirtualDisplays);
    CHECK(st.capacity->supportsSimultaneousCast);
    CHECK(st.capacity->panicMutedGuests);

    REQUIRE(st.displays.size() == 2);
    CHECK(st.displays[0].hdr10);
    CHECK_FALSE(st.displays[0].isVirtual);
    CHECK(st.displays[1].isVirtual);
    CHECK(st.displays[1].attachCount == 1);

    REQUIRE(st.streams.size() == 2);
    CHECK(st.streams[0].streamId == QStringLiteral("7"));
    CHECK(st.streams[0].numericId == 7U);
    CHECK(st.streams[0].role == QStringLiteral("admin"));
    CHECK(st.streams[0].isSelf);
    CHECK(st.streams[1].streamId == QStringLiteral("8"));
    CHECK(st.streams[1].numericId == 8U);
    CHECK(st.streams[1].role == QStringLiteral("guest"));
    CHECK(st.streams[1].displayId == QStringLiteral("vdisp-1"));
    CHECK(st.streams[1].isVirtualDisplay);
    CHECK(st.streams[1].inputPolicy == QStringLiteral("gamepad_only"));

    // Synthesized roster carries panicMutedGuests onto non-admin guests.
    REQUIRE(st.roster.size() == 2);
    CHECK_FALSE(st.roster[0].inputPaused);
    CHECK(st.roster[1].inputPaused);
    CHECK(st.roster[1].streamId == QStringLiteral("8"));

    // Exact shape emitted by satellite/src/net/screen_json.cpp:castDeviceJson().
    const QJsonObject targetsObj = QJsonDocument::fromJson(R"({
        "searching": false,
        "targets": [
            { "id": "cast:tv1", "kind": "cast", "name": "Living Room TV", "model": "Chromecast with Google TV", "capabilityTier": "ultra", "nativeDish": { "deviceId": "tv-dev-1", "name": "Living Room TV", "online": true, "platform": "android_tv" } },
            { "id": "cast:tv2", "kind": "cast", "name": "Bedroom TV", "model": "Chromecast", "capabilityTier": "cast-os", "nativeDish": null }
        ]
    })")
                                       .object();
    const auto targets = dish::models::CastTargetsDto::fromJson(targetsObj);
    REQUIRE(targets.targets.size() == 2);
    CHECK(targets.targets[0].nativeDish);
    CHECK(targets.targets[0].deviceId == QStringLiteral("tv-dev-1"));
    CHECK(targets.targets[0].nativeDishName == QStringLiteral("Living Room TV"));
    CHECK(targets.targets[0].nativeDishOnline);
    CHECK(targets.targets[0].nativeDishPlatform == QStringLiteral("android_tv"));
    CHECK(targets.targets[0].capabilityTier == QStringLiteral("ultra"));
    CHECK_FALSE(targets.targets[1].nativeDish);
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

TEST_CASE("HTTPClient emits exact live Satellite Protocol v8 payloads for all v8 endpoints",
          "[protocol][v8][http]") {
    dish::test::ensureApp();
    auto* fake = new dish::test::FakeSatelliteRest;
    dish::net::HTTPClient http(fake, nullptr);

    fake->answer(
        "GET", QStringLiteral("/api/screen/displays"),
        dish::test::CannedAnswer{
            200,
            R"({"epoch":5,"maxVirtualDisplays":2,"activeVirtualDisplays":0,"canCreateVirtualDisplay":true,"canStartSeparateScreen":true,"separateScreenReason":"","virtualDisplayDriver":{"installed":true,"version":"2.1.0","bundledVersion":"2.1.0","versionState":"current"},"displays":[{"id":"d0","kind":"physical","label":"Main","width":2560,"height":1440,"refreshHz":144,"hdr10":true,"primary":true,"attachCount":1}]})"});
    fake->answer(
        "GET", QStringLiteral("/api/screen/streams"),
        dish::test::CannedAnswer{
            200,
            R"({"epoch":5,"maxStreams":4,"activeViewerCount":3,"panicMutedGuests":false,"callerRole":"admin","streams":[{"streamId":9,"transport":"dish_udp","state":"active","ownerRole":"admin","deviceId":"dev-1","deviceName":"Laptop","displaySourceId":"vdisp-1","displayKind":"virtual","hasVideo":true,"hasAudio":true,"inputPolicy":"interactive","audioRoute":"with_stream"}]})"});
    fake->answer(
        "POST", QStringLiteral("/api/screen/streams"),
        dish::test::CannedAnswer{
            201,
            R"({"ok":true,"stream":{"streamId":9,"transport":"dish_udp","ownerRole":"admin","displaySourceId":"vdisp-1","displayKind":"virtual","inputPolicy":"interactive","audioRoute":"with_stream"},"port":9877,"salt":"00112233445566778899aabbccddeeff","viewerTag":"01020304"})"});
    fake->answer(
        "PATCH", QStringLiteral("/api/screen/streams/9"),
        dish::test::CannedAnswer{
            200,
            R"({"ok":true,"fastPath":1,"audioChannels":6,"capturedChannels":6,"stream":{"streamId":9,"audioRoute":"device_only"}})"});
    fake->answer(
        "POST", QStringLiteral("/api/screen/streams/9/input-policy"),
        dish::test::CannedAnswer{200, R"({"ok":true,"streamId":9,"inputPolicy":"gamepad_only"})"});
    fake->answer("POST", QStringLiteral("/api/screen/roster/panic-mute"),
                 dish::test::CannedAnswer{200, R"({"ok":true,"panicMutedGuests":false})"});
    fake->answer("DELETE", QStringLiteral("/api/screen/streams/9"),
                 dish::test::CannedAnswer{200, R"({"ok":true,"streamId":9})"});
    fake->answer("POST", QStringLiteral("/api/screen/overlay"),
                 dish::test::CannedAnswer{200, R"({"ok":true,"overlay":"pinned"})"});

    // 1. GET /api/screen/displays
    std::optional<dish::models::ScreenDisplaysDto> displays;
    http.getScreenDisplays(QStringLiteral("192.168.1.50"), 9443, QStringLiteral("dev-1"),
                           QStringLiteral("proof"),
                           [&](const dish::models::ScreenDisplaysDto& d) { displays = d; });
    REQUIRE(spinUntil([&] { return displays.has_value(); }));
    CHECK(displays->supportsVirtualDisplays);
    CHECK(displays->maxVirtualDisplays == 2);
    CHECK(displays->canCreateVirtualDisplay);
    REQUIRE(displays->virtualDisplayDriver.has_value());
    CHECK(displays->virtualDisplayDriver->versionState == QStringLiteral("current"));
    CHECK(displays->virtualDisplayDriver->version == QStringLiteral("2.1.0"));
    REQUIRE(displays->displays.size() == 1);
    CHECK(displays->displays[0].id == QStringLiteral("d0"));
    CHECK_FALSE(displays->displays[0].isVirtual);

    // 1b. GET /api/screen/streams (ERR-WIRE-09 sole client roster endpoint)
    std::optional<dish::models::ScreenStreamsListDto> streamsList;
    http.getScreenStreams(QStringLiteral("192.168.1.50"), 9443, QStringLiteral("dev-1"),
                          QStringLiteral("proof"),
                          [&](const dish::models::ScreenStreamsListDto& s) { streamsList = s; });
    REQUIRE(spinUntil([&] { return streamsList.has_value(); }));
    CHECK(streamsList->reachable);
    CHECK_FALSE(streamsList->panicMutedGuests);
    CHECK(streamsList->activeViewerCount == 3);
    CHECK(streamsList->callerRole == QStringLiteral("admin"));
    REQUIRE(streamsList->streams.size() == 1);
    CHECK(streamsList->streams[0].streamId == QStringLiteral("9"));
    CHECK(streamsList->streams[0].role == QStringLiteral("admin"));

    // 2. POST /api/screen/streams (nested displaySource + audio.route + takeOver)
    std::optional<dish::models::ScreenStreamResponseDto> created;
    dish::models::ScreenStreamCreateDto createReq;
    createReq.mode = QStringLiteral("virtual");
    createReq.audioRoute = QStringLiteral("with_stream");
    createReq.inputPolicy = QStringLiteral("interactive");
    http.postScreenStream(QStringLiteral("192.168.1.50"), 9443, QStringLiteral("dev-1"),
                          QStringLiteral("proof"), QStringLiteral("en-US"), createReq,
                          [&](const dish::models::ScreenStreamResponseDto& r) { created = r; });
    REQUIRE(spinUntil([&] { return created.has_value(); }));
    CHECK(created->httpStatus == 201);
    CHECK(created->streamId == QStringLiteral("9"));
    REQUIRE(created->stream.has_value());
    CHECK(created->stream->id == 9U);
    CHECK(created->stream->port == 9877);
    {
        const auto& req = fake->requests().back();
        const auto sent = QJsonDocument::fromJson(req.body).object();
        CHECK(sent.value(QLatin1String("displaySource"))
                  .toObject()
                  .value(QLatin1String("mode"))
                  .toString() == QStringLiteral("create_virtual"));
        CHECK(sent.value(QLatin1String("audio"))
                  .toObject()
                  .value(QLatin1String("route"))
                  .toString() == QStringLiteral("with_stream"));
        CHECK(sent.value(QLatin1String("inputPolicy")).toString() == QStringLiteral("interactive"));
    }

    // 3. PATCH /api/screen/streams/9 (canonical v8 audio.route "pc_only" & audio.source
    // "app_process")
    std::optional<dish::models::ScreenStreamResponseDto> patched;
    dish::models::ScreenStreamPatchDto patchReq;
    patchReq.audioRoute = QStringLiteral("pc_only");
    patchReq.audioSource = QStringLiteral("app_process");
    http.patchScreenStream(QStringLiteral("192.168.1.50"), 9443, QStringLiteral("9"),
                           QStringLiteral("dev-1"), QStringLiteral("proof"),
                           QStringLiteral("en-US"), patchReq,
                           [&](const dish::models::ScreenStreamResponseDto& r) { patched = r; });
    REQUIRE(spinUntil([&] { return patched.has_value(); }));
    CHECK(patched->fastPath == 1);
    CHECK(patched->audioChannels == 6);
    CHECK(patched->capturedChannels == 6);
    {
        const auto& req = fake->requests().back();
        const auto sent = QJsonDocument::fromJson(req.body).object();
        const auto audioObj = sent.value(QLatin1String("audio")).toObject();
        CHECK(audioObj.value(QLatin1String("route")).toString() == QStringLiteral("pc_only"));
        CHECK(audioObj.value(QLatin1String("source")).toString() == QStringLiteral("app_process"));
    }

    // 4. POST /api/screen/streams/9/input-policy
    std::optional<dish::models::ScreenStateDto> policyState;
    http.postScreenStreamInputPolicy(
        QStringLiteral("192.168.1.50"), 9443, QStringLiteral("9"), QStringLiteral("gamepad_only"),
        QStringLiteral("dev-1"), QStringLiteral("proof"), QStringLiteral("en-US"),
        [&](const dish::models::ScreenStateDto& s) { policyState = s; });
    REQUIRE(spinUntil([&] { return policyState.has_value(); }));
    CHECK(policyState->reachable);
    CHECK(policyState->httpStatus == 200);

    // 5. POST /api/screen/roster/panic-mute (MUST send `"muted": false`, never `"paused"`)
    std::optional<dish::models::ScreenStateDto> panicState;
    http.postScreenRosterPanicMute(QStringLiteral("192.168.1.50"), 9443, false,
                                   QStringLiteral("dev-1"), QStringLiteral("proof"),
                                   QStringLiteral("en-US"),
                                   [&](const dish::models::ScreenStateDto& s) { panicState = s; });
    REQUIRE(spinUntil([&] { return panicState.has_value(); }));
    CHECK(panicState->reachable);
    {
        const auto& req = fake->requests().back();
        const auto sent = QJsonDocument::fromJson(req.body).object();
        REQUIRE(sent.contains(QLatin1String("muted")));
        CHECK_FALSE(sent.value(QLatin1String("muted")).toBool(true));
        CHECK_FALSE(sent.contains(QLatin1String("paused")));
    }

    // 6. POST /api/screen/overlay (MUST send `"overlay": "pinned"`, never `"mode"`)
    bool overlayOk = false;
    dish::models::ScreenOverlayPostDto ov;
    ov.mode = QStringLiteral("pinned");
    http.postScreenOverlay(QStringLiteral("192.168.1.50"), 9443, ov, QStringLiteral("dev-1"),
                           QStringLiteral("proof"),
                           [&](int status, bool reachable, const QString&) {
                               overlayOk = (status == 200 && reachable);
                           });
    REQUIRE(spinUntil([&] { return overlayOk; }));
    {
        const auto& req = fake->requests().back();
        const auto sent = QJsonDocument::fromJson(req.body).object();
        CHECK(sent.value(QLatin1String("overlay")).toString() == QStringLiteral("pinned"));
        CHECK_FALSE(sent.contains(QLatin1String("mode")));
    }

    // 7. DELETE /api/screen/streams/9
    std::optional<dish::models::ScreenStateDto> deleted;
    http.deleteScreenStream(QStringLiteral("192.168.1.50"), 9443, QStringLiteral("9"),
                            QStringLiteral("dev-1"), QStringLiteral("proof"),
                            QStringLiteral("en-US"),
                            [&](const dish::models::ScreenStateDto& s) { deleted = s; });
    REQUIRE(spinUntil([&] { return deleted.has_value(); }));
    CHECK(deleted->reachable);
    CHECK(deleted->httpStatus == 200);
}
