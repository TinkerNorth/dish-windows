// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Protocol 6 control-plane tests: capabilities host.screen/host.sound, session
// hostFeatures.screen negotiation, 4-byte screenEpoch HEARTBEAT + 0x0018
// SCREEN_STATE, /api/screen* REST serialization/deserialization, and
// RememberedScreenGrantRepository persistence.

#include "FakeSatelliteRest.h"
#include "InstalledCatalog.h"
#include "Models/Models.h"
#include "Network/HTTPClient.h"
#include "Network/SatelliteClient.h"
#include "repository/ConnectionStore.h"
#include "repository/RememberedScreenGrantRepository.h"

#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QTemporaryFile>

#include <memory>
#include <optional>

using dish::models::CapabilitiesDto;
using dish::models::CastTargetsDto;
using dish::models::RememberedScreenGrant;
using dish::models::ScreenAppDto;
using dish::models::ScreenPostDto;
using dish::models::ScreenStateDto;
using dish::models::SessionResponse;
using dish::models::SessionViewDto;
using dish::net::HTTPClient;
using dish::net::SatelliteClient;
using dish::repository::ConnectionStore;
using dish::repository::RememberedScreenGrantRepository;
using dish::test::CannedAnswer;
using dish::test::FakeSatelliteRest;

namespace {

std::shared_ptr<QSettings> makeTempSettings(QTemporaryFile& tmp) {
    REQUIRE(tmp.open());
    return std::make_shared<QSettings>(tmp.fileName(), QSettings::IniFormat);
}

bool spinUntil(const std::function<bool()>& done, int limitMs = 2000) {
    const int stepMs = 5;
    for (int elapsed = 0; elapsed < limitMs; elapsed += stepMs) {
        if (done()) { return true; }
        QCoreApplication::processEvents(QEventLoop::AllEvents, stepMs);
    }
    return done();
}

} // namespace

TEST_CASE("Protocol 6 DTOs parse host.screen, host.sound, hostFeatures.screen, and /api/screen",
          "[protocol][v6][models]") {
    const QJsonObject capsObj = QJsonDocument::fromJson(R"({
        "protocolVersion": 6,
        "serverVersion": "3.0.0",
        "maxControllers": 16,
        "host": {
            "catalog": { "supported": true },
            "mouseControl": { "supported": true, "available": true },
            "keyboardControl": { "supported": false },
            "rumble": { "supported": true },
            "screen": { "supported": true, "available": false },
            "sound": { "supported": true, "available": true }
        }
    })")
                                    .object();
    const CapabilitiesDto caps = CapabilitiesDto::fromJson(capsObj);
    CHECK(caps.protocolVersion == 6);
    CHECK(caps.hasHostScreen);
    CHECK(caps.hostScreen.supported);
    REQUIRE(caps.hostScreen.available.has_value());
    CHECK_FALSE(*caps.hostScreen.available);
    CHECK(caps.hasHostSound);
    CHECK(caps.hostSound.supported);
    REQUIRE(caps.hostSound.available.has_value());
    CHECK(*caps.hostSound.available);

    const QJsonObject sessObj = QJsonDocument::fromJson(R"({
        "connectionId": "conn_1",
        "token": "01020304",
        "sessionSalt": "0011223344556677",
        "epoch": 7,
        "protocolVersion": 6,
        "hostFeatures": {
            "mouseControl": { "granted": false, "reason": "disabledByHost" },
            "screen": { "granted": true }
        }
    })")
                                    .object();
    const SessionResponse sess = SessionResponse::fromJson(sessObj);
    CHECK(sess.protocolVersion == 6);
    CHECK(sess.screenGrantPresent);
    CHECK(sess.screen.granted);
    CHECK_FALSE(sess.screen.reason.has_value());

    const SessionViewDto view = SessionViewDto::fromJson(sessObj);
    CHECK(view.screenGrantPresent);
    CHECK(view.screen.granted);

    // 2915131307 == 0xADC15FAB exceeds INT32_MAX; u32 parsing must preserve it verbatim.
    const QJsonObject stateObj = QJsonDocument::fromJson(R"({
        "epoch": 41,
        "apps": [
            { "id": "desktop", "kind": "desktop", "name": "Desktop", "running": true },
            { "id": "steamBigPicture", "kind": "steamBigPicture", "name": "Steam Big Picture", "running": true, "closing": true }
        ],
        "app": { "id": "steamBigPicture", "state": "running" },
        "video": { "on": "self" },
        "audio": { "on": "self", "route": "picture" },
        "stream": {
            "id": 2915131307,
            "port": 9880,
            "salt": "a0a1a2a3a4a5a6a7a8a9aaabacadaeaf",
            "viewerTag": "1e79070dc43a730d",
            "aead": "aes256gcm",
            "video": { "codec": "hevc", "width": 1920, "height": 1080, "fps": 60 },
            "audio": { "codec": "opus", "channels": 2, "sampleRate": 48000, "frameUs": 5000 },
            "reportEveryFrames": 4,
            "maxFrameBytes": 4194304
        },
        "ended": { "reason": "takenOver", "what": "sound", "app": "playnite", "epoch": 40 }
    })")
                                     .object();
    const ScreenStateDto state = ScreenStateDto::fromJson(stateObj);
    CHECK(state.epoch == 41U);
    REQUIRE(state.apps.size() == 2);
    CHECK(state.apps[1].closing);
    REQUIRE(state.app.has_value());
    CHECK(state.app->id == QStringLiteral("steamBigPicture"));
    REQUIRE(state.stream.has_value());
    CHECK(state.stream->id == 0xADC15FABU);
    CHECK(state.stream->port == 9880);
    CHECK(state.stream->reportEveryFrames == 4);
    REQUIRE(state.stream->video.has_value());
    CHECK(state.stream->video->codec == QStringLiteral("hevc"));
    REQUIRE(state.stream->audio.has_value());
    CHECK(state.stream->audio->frameUs == 5000);
    REQUIRE(state.ended.has_value());
    CHECK(state.ended->reason == QStringLiteral("takenOver"));
    CHECK(state.ended->what == QStringLiteral("sound"));
    CHECK(state.ended->epoch == 40U);

    // Sparse delta POST omits absent keys and preserves u32 keep > INT32_MAX.
    ScreenPostDto delta;
    delta.audio = QStringLiteral("none");
    delta.keep = 0xADC0FFEBU;
    const QJsonObject deltaJson = delta.toJson();
    CHECK_FALSE(deltaJson.contains(QStringLiteral("app")));
    CHECK_FALSE(deltaJson.contains(QStringLiteral("video")));
    CHECK(deltaJson.value(QStringLiteral("audio")).toString() == QStringLiteral("none"));
    CHECK(static_cast<std::uint32_t>(deltaJson.value(QStringLiteral("keep")).toDouble()) ==
          0xADC0FFEBU);
}

TEST_CASE("SatelliteClient encodes 4-byte screenEpoch HEARTBEAT and parses 0x0018 SCREEN_STATE",
          "[protocol][v6][udp]") {
    const auto encoded = SatelliteClient::encodeScreenHeartbeatPayload(0x01020304U);
    CHECK(encoded[0] == 0x01U);
    CHECK(encoded[1] == 0x02U);
    CHECK(encoded[2] == 0x03U);
    CHECK(encoded[3] == 0x04U);

    const auto parsed = SatelliteClient::parseScreenStateMessage(encoded.data(), encoded.size());
    REQUIRE(parsed.has_value());
    CHECK(parsed->epoch == 0x01020304U);

    CHECK_FALSE(SatelliteClient::parseScreenStateMessage(encoded.data(), 3U).has_value());
    CHECK_FALSE(SatelliteClient::parseScreenStateMessage(nullptr, 4U).has_value());
}

TEST_CASE("RememberedScreenGrantRepository persists grants and follows ConnectionStore lifecycle",
          "[protocol][v6][repo]") {
    QTemporaryFile tmp;
    auto settings = makeTempSettings(tmp);
    ConnectionStore store(settings);

    RememberedScreenGrant grant;
    grant.id = QStringLiteral("wifi:192.168.1.50:9876");
    grant.granted = true;
    grant.apps.append(ScreenAppDto{QStringLiteral("desktop"), QStringLiteral("desktop"),
                                   QStringLiteral("Desktop"), true, false});
    store.screenGrants().put(grant.id, grant);

    const auto read = store.screenGrants().get(grant.id);
    REQUIRE(read.has_value());
    CHECK(*read == grant);

    // Move across id migration.
    store.screenGrants().move(grant.id, QStringLiteral("mid:abc"));
    CHECK_FALSE(store.screenGrants().get(grant.id).has_value());
    const auto moved = store.screenGrants().get(QStringLiteral("mid:abc"));
    REQUIRE(moved.has_value());
    CHECK(moved->id == QStringLiteral("mid:abc"));
    CHECK(moved->granted);
    CHECK(moved->apps.size() == 1);

    // Forgetting satellite removes its remembered screen grant too.
    store.forgetSatellite(QStringLiteral("mid:abc"));
    CHECK_FALSE(store.screenGrants().get(QStringLiteral("mid:abc")).has_value());
}

TEST_CASE("HTTPClient routes PUT hostFeatures.screen and /api/screen* endpoints",
          "[protocol][v6][http]") {
    dish::test::ensureApp();
    auto* fake = new FakeSatelliteRest;
    HTTPClient http(fake, nullptr);

    fake->answer("PUT", QStringLiteral("/api/connections"),
                 CannedAnswer{200, R"({"connectionId":"c1","epoch":1,"protocolVersion":6})"});
    fake->answer(
        "GET", QStringLiteral("/api/screen"),
        CannedAnswer{
            200,
            R"({"epoch":5,"apps":[],"video":{"on":"none"},"audio":{"on":"none","route":"picture"}})"});
    fake->answer(
        "POST", QStringLiteral("/api/screen"),
        CannedAnswer{
            200,
            R"({"epoch":6,"apps":[],"video":{"on":"none"},"audio":{"on":"none","route":"picture"}})"});
    fake->answer(
        "DELETE", QStringLiteral("/api/screen/apps/steamBigPicture"),
        CannedAnswer{
            200,
            R"({"epoch":7,"apps":[],"video":{"on":"none"},"audio":{"on":"none","route":"picture"}})"});
    fake->answer(
        "GET", QStringLiteral("/api/screen/targets"),
        CannedAnswer{
            200,
            R"({"searching":true,"targets":[{"id":"cast:8f3a","kind":"cast","name":"Living room TV","model":"Chromecast"}]})"});

    bool done = false;
    http.putSession(QStringLiteral("192.168.1.50"), 9443, QStringLiteral("dev-1"),
                    QStringLiteral("WinPC"), QStringLiteral("proof"), {}, false,
                    /*requestScreen=*/true, 6, [&](const SessionResponse&, bool) { done = true; });
    REQUIRE(spinUntil([&] { return done; }));
    const QJsonObject putBody = QJsonDocument::fromJson(fake->requests().back().body).object();
    CHECK(putBody.value(QStringLiteral("hostFeatures"))
              .toObject()
              .value(QStringLiteral("screen"))
              .toBool());

    std::optional<ScreenStateDto> gotScreen;
    http.getScreen(QStringLiteral("192.168.1.50"), 9443, QStringLiteral("dev-1"),
                   QStringLiteral("proof"), QStringLiteral("en-US"),
                   [&](const ScreenStateDto& s) { gotScreen = s; });
    REQUIRE(spinUntil([&] { return gotScreen.has_value(); }));
    CHECK(gotScreen->epoch == 5U);

    std::optional<ScreenStateDto> posted;
    ScreenPostDto delta;
    delta.video = QStringLiteral("none");
    http.postScreen(QStringLiteral("192.168.1.50"), 9443, QStringLiteral("dev-1"),
                    QStringLiteral("proof"), QStringLiteral("en-US"), delta,
                    [&](const ScreenStateDto& s) { posted = s; });
    REQUIRE(spinUntil([&] { return posted.has_value(); }));
    CHECK(posted->epoch == 6U);

    std::optional<ScreenStateDto> closed;
    http.deleteScreenApp(QStringLiteral("192.168.1.50"), 9443, QStringLiteral("steamBigPicture"),
                         QStringLiteral("dev-1"), QStringLiteral("proof"), QStringLiteral("en-US"),
                         [&](const ScreenStateDto& s) { closed = s; });
    REQUIRE(spinUntil([&] { return closed.has_value(); }));
    CHECK(closed->epoch == 7U);

    std::optional<CastTargetsDto> targets;
    http.getScreenTargets(QStringLiteral("192.168.1.50"), 9443, QStringLiteral("dev-1"),
                          QStringLiteral("proof"), [&](const CastTargetsDto& t) { targets = t; });
    REQUIRE(spinUntil([&] { return targets.has_value(); }));
    CHECK(targets->searching);
    REQUIRE(targets->targets.size() == 1);
    CHECK(targets->targets.front().id == QStringLiteral("cast:8f3a"));
}
