// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Protocol 6 control-plane tests: capabilities host.screen/host.sound, session
// hostFeatures.screen negotiation, 4-byte screenEpoch HEARTBEAT + 0x0018
// SCREEN_STATE, /api/screen* REST serialization/deserialization, and
// RememberedScreenGrantRepository persistence.

#include "FakeSatelliteRest.h"
#include "FakeWifiEffects.h"
#include "InstalledCatalog.h"
#include "ScreenSessionCoordinatorTestAccess.h"
#include "Models/Models.h"
#include "Network/ConnectionStore.h"
#include "Network/HTTPClient.h"
#include "Network/SatelliteClient.h"
#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"
#include "Network/WinsockInit.h"
#include "composer/ConnectionsComposer.h"
#include "core/screen/ScreenDecisions.h"
#include "core/screen/ScreenWire.h"
#include "repository/ConnectionStore.h"
#include "repository/RememberedScreenGrantRepository.h"
#include "source/screen/ScreenSessionCoordinator.h"

#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QTemporaryFile>
#include <QThread>

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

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
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < limitMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        if (!done()) { QThread::msleep(5); }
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

namespace dish::source::screen {} // namespace dish::source::screen

namespace {

using dish::source::screen::ScreenAudioOutput;
using dish::source::screen::ScreenSessionCoordinator;
using dish::source::screen::ScreenSessionCoordinatorTestAccess;

struct CoordinatorFixture {
    dish::net::WinsockInit winsock;
    QTemporaryFile settingsFile;
    std::unique_ptr<dish::net::ConnectionStore> store;
    dish::test::FakeWifiEffects effects;
    FakeSatelliteRest* rest = nullptr;
    HTTPClient* http = nullptr;
    std::unique_ptr<dish::net::WifiConnectionManager> wifi;
    std::unique_ptr<ScreenSessionCoordinator> coord;
    std::int64_t fakeNowMs = 100'000;

    dish::models::DiscoveredServer pcA;
    dish::models::DiscoveredServer pcB;
    QString pcAId;
    QString pcBId;
    std::vector<int> soundNotices;

    CoordinatorFixture() {
        dish::test::ensureApp();
        REQUIRE(settingsFile.open());
        store = std::make_unique<dish::net::ConnectionStore>(
            std::make_unique<QSettings>(settingsFile.fileName(), QSettings::IniFormat));

        pcA.machineId = QStringLiteral("pc-a");
        pcA.name = QStringLiteral("Desk PC");
        pcA.ip = QStringLiteral("127.0.0.1");
        pcA.udpPort = 9876;
        pcA.pairPort = 9443;
        pcA.httpPort = 9443;
        pcAId = dish::net::WifiConnection::idFor(pcA);

        pcB.machineId = QStringLiteral("pc-b");
        pcB.name = QStringLiteral("Living PC");
        pcB.ip = QStringLiteral("10.0.0.9");
        pcB.udpPort = 9876;
        pcB.pairPort = 9443;
        pcB.httpPort = 9443;
        pcBId = dish::net::WifiConnection::idFor(pcB);

        const QString keyHex(64, QLatin1Char('a'));
        store->setSharedKey(keyHex, pcAId);
        store->setSharedKey(keyHex, pcBId);
        store->screenGrants().put(pcAId, RememberedScreenGrant{pcAId, true, {}});
        store->screenGrants().put(pcBId, RememberedScreenGrant{pcBId, true, {}});

        rest = new FakeSatelliteRest;
        http = new HTTPClient(rest, nullptr);
        effects.allowLinks(true);
        wifi = std::make_unique<dish::net::WifiConnectionManager>(store.get(), http,
                                                                  effects.effects(), nullptr);
        coord = std::make_unique<ScreenSessionCoordinator>(wifi.get(), store.get(), nullptr);
        ScreenSessionCoordinatorTestAccess::setClock(*coord, [this] { return fakeNowMs; });
        QObject::connect(
            coord.get(), &ScreenSessionCoordinator::soundEndingNotice, coord.get(),
            [this](const QString&, const QString&, int kind) { soundNotices.push_back(kind); });

        rest->answer("PUT", QStringLiteral("/api/connections"),
                     CannedAnswer{200, R"({"connectionId":"c1","token":"00000001",)"
                                       R"("sessionSalt":"0102030405060708","epoch":1,)"
                                       R"("protocolVersion":6,)"
                                       R"("hostFeatures":{"screen":{"granted":true}}})"});
        rest->answer("GET", QStringLiteral("/api/server/capabilities"),
                     CannedAnswer{200, R"({"protocolVersion":6,"serverVersion":"3.0.0",)"
                                       R"("maxControllers":16,"host":{)"
                                       R"("screen":{"supported":true,"available":true},)"
                                       R"("sound":{"supported":true,"available":true}}})"});
        rest->answer("GET", QStringLiteral("/api/screen"),
                     CannedAnswer{200, R"({"epoch":1,"apps":[{"id":"desktop","kind":"desktop",)"
                                       R"("name":"Desktop","running":true},)"
                                       R"({"id":"steamBigPicture","kind":"steamBigPicture",)"
                                       R"("name":"Steam Big Picture","running":true}],)"
                                       R"("video":{"on":"none"},)"
                                       R"("audio":{"on":"none","route":"picture"}})"});
    }

    void connectPc(const dish::models::DiscoveredServer& srv) {
        const QString id = dish::net::WifiConnection::idFor(srv);
        wifi->connectTo(srv, dish::net::ConnectIntent::UserInitiated);
        REQUIRE(spinUntil([&] {
            const auto* c = wifi->get(id);
            return c != nullptr && c->state() == dish::net::SessionState::Live &&
                   c->screenGranted() && rest->allAnswered();
        }));
    }

    QByteArray makeSelfStreamState(std::uint32_t streamId, const QString& tagHex, bool withPic,
                                   bool withAudioSelf, const QString& audioRoute,
                                   bool includeStreamAudio) const {
        const QString picOn = withPic ? QStringLiteral("self") : QStringLiteral("none");
        const QString audOn =
            withAudioSelf ? QStringLiteral("self")
                          : (audioRoute == QLatin1String("device") ? QStringLiteral("other")
                                                                   : QStringLiteral("none"));
        const QString videoJson =
            withPic
                ? QStringLiteral(R"(,"video":{"codec":"h264","width":1280,"height":720,"fps":60})")
                : QString();
        const QString audioJson =
            includeStreamAudio
                ? QStringLiteral(
                      R"(,"audio":{"codec":"opus","channels":2,"sampleRate":48000,"frameUs":5000})")
                : QString();
        return QStringLiteral(
                   R"({"epoch":10,"apps":[{"id":"desktop","kind":"desktop","name":"Desktop","running":true}],)"
                   R"("app":{"id":"desktop","state":"running"},)"
                   R"("video":{"on":"%1"},"audio":{"on":"%2","route":"%3"},)"
                   R"("stream":{"id":%4,"port":9880,"salt":"a0a1a2a3a4a5a6a7a8a9aaabacadaeaf",)"
                   R"("viewerTag":"%5","aead":"chacha20poly1305","reportEveryFrames":4,)"
                   R"("maxFrameBytes":4194304%6%7}})")
            .arg(picOn, audOn, audioRoute)
            .arg(streamId)
            .arg(tagHex, videoJson, audioJson)
            .toUtf8();
    }
};

} // namespace

TEST_CASE("ScreenSessionCoordinator handles 404 unknownTarget and 404 unknownApp via state.error",
          "[protocol][v6][coordinator]") {
    CoordinatorFixture f;
    f.connectPc(f.pcA);

    // 1. 404 {"error":"unknownTarget"} removes stale cast target, sets local ending, and re-polls.
    ScreenSessionCoordinatorTestAccess::setCastTargets(
        *f.coord, f.pcAId,
        {dish::models::CastTargetDto{QStringLiteral("cast:dead"), QStringLiteral("cast"),
                                     QStringLiteral("Old TV"), QStringLiteral("Chromecast")},
         dish::models::CastTargetDto{QStringLiteral("cast:live"), QStringLiteral("cast"),
                                     QStringLiteral("Living TV"), QStringLiteral("Chromecast")}});
    f.rest->answer("GET", QStringLiteral("/api/screen/targets"),
                   CannedAnswer{200, R"({"searching":false,"targets":[]})"});
    f.coord->setTargetPickerOpen(f.pcAId, true);
    REQUIRE(spinUntil([&] { return f.rest->allAnswered(); }));
    // Restore cast targets so we verify removal on 404 unknownTarget.
    ScreenSessionCoordinatorTestAccess::setCastTargets(
        *f.coord, f.pcAId,
        {dish::models::CastTargetDto{QStringLiteral("cast:dead"), QStringLiteral("cast"),
                                     QStringLiteral("Old TV"), QStringLiteral("Chromecast")},
         dish::models::CastTargetDto{QStringLiteral("cast:live"), QStringLiteral("cast"),
                                     QStringLiteral("Living TV"), QStringLiteral("Chromecast")}});
    const long long targetPollsBefore = f.rest->count("GET", QStringLiteral("/api/screen/targets"));
    f.rest->hold();
    f.rest->answerOnce("POST", QStringLiteral("/api/screen"),
                       CannedAnswer{404, R"({"error":"unknownTarget"})"});
    f.coord->showOnCast(f.pcAId, QStringLiteral("cast:dead"));
    f.rest->releaseFirst("POST", QStringLiteral("/api/screen"));
    REQUIRE(spinUntil([&] {
        return f.rest->count("GET", QStringLiteral("/api/screen/targets")) > targetPollsBefore;
    }));
    const auto afterTargetErr = f.coord->snapshotFor(f.pcAId);
    CHECK(afterTargetErr.localPictureEnding == dish::screen::EndReason::CastTargetGone);
    REQUIRE(afterTargetErr.castTargets.size() == 1);
    CHECK(afterTargetErr.castTargets.front().id == QStringLiteral("cast:live"));
    f.rest->release();
    REQUIRE(spinUntil([&] { return f.rest->allAnswered(); }));
    f.coord->setTargetPickerOpen(f.pcAId, false);

    // 2. 404 {"error":"unknownApp"} sets LaunchFailed, closes empty Play window, and refreshes GET.
    const long long getsBefore = f.rest->count("GET", QStringLiteral("/api/screen"));
    f.rest->answerOnce("POST", QStringLiteral("/api/screen"),
                       CannedAnswer{404, R"({"error":"unknownApp"})"});
    f.coord->playApp(f.pcAId, QStringLiteral("goneApp"));
    CHECK(f.coord->playWindowOpen());
    REQUIRE(spinUntil([&] {
        return f.rest->count("GET", QStringLiteral("/api/screen")) > getsBefore &&
               f.rest->allAnswered();
    }));
    CHECK_FALSE(f.coord->playWindowOpen());
    CHECK(f.coord->snapshotFor(f.pcAId).localPictureEnding ==
          dish::screen::EndReason::LaunchFailed);
}

TEST_CASE("ScreenSessionCoordinator guards orphaned-self cleanup behind writesInFlight",
          "[protocol][v6][coordinator]") {
    CoordinatorFixture f;
    f.connectPc(f.pcA);

    // Hold both an earlier GET returning orphaned video.on=="self" (stale tag) and a user Play
    // POST.
    f.rest->hold();
    f.rest->answerOnce(
        "GET", QStringLiteral("/api/screen"),
        CannedAnswer{200, R"({"epoch":2,"apps":[],"video":{"on":"self"},)"
                          R"("audio":{"on":"self","route":"picture"},)"
                          R"("stream":{"id":55,"port":9880,)"
                          R"("salt":"a0a1a2a3a4a5a6a7a8a9aaabacadaeaf",)"
                          R"("viewerTag":"deadbeefdeadbeef","aead":"chacha20poly1305"}})"});
    f.rest->answerOnce("POST", QStringLiteral("/api/screen"),
                       CannedAnswer{200, R"({"epoch":3,"apps":[],"video":{"on":"none"},)"
                                         R"("audio":{"on":"none","route":"picture"}})"});

    // Trigger GET via epoch nudge, then user clicks Play (sets writesInFlight == 1).
    f.wifi->get(f.pcAId)->noteScreenEpochRead(0U);
    emit f.wifi->screenStateEpochChanged(f.pcAId, 2U);
    f.coord->playApp(f.pcAId, QStringLiteral("desktop"));
    CHECK(f.coord->playWindowOpen());

    const long long postsBefore = f.rest->count("POST", QStringLiteral("/api/screen"));
    const long long deliveredBefore = f.rest->delivered();
    // Deliver ONLY the stale GET while the Play POST is still in flight.
    f.rest->releaseFirst("GET", QStringLiteral("/api/screen"));
    REQUIRE(spinUntil([&] { return f.rest->delivered() > deliveredBefore; }));
    // Must NOT send orphan cleanup {"video":"none"} and must NOT close the user's Play window!
    CHECK(f.rest->count("POST", QStringLiteral("/api/screen")) == postsBefore);
    CHECK(f.coord->playWindowOpen());

    // Release remaining held reply; now with no write in flight, a subsequent orphaned GET DOES
    // clean up.
    f.rest->release();
    REQUIRE(spinUntil([&] { return f.rest->allAnswered(); }));

    const long long postsBeforeOrphan = f.rest->count("POST", QStringLiteral("/api/screen"));
    f.rest->answerOnce(
        "GET", QStringLiteral("/api/screen"),
        CannedAnswer{200, R"({"epoch":4,"apps":[],"video":{"on":"self"},)"
                          R"("audio":{"on":"self","route":"picture"},)"
                          R"("stream":{"id":56,"port":9880,)"
                          R"("salt":"a0a1a2a3a4a5a6a7a8a9aaabacadaeaf",)"
                          R"("viewerTag":"deadbeefdeadbeef","aead":"chacha20poly1305"}})"});
    f.rest->answerOnce("POST", QStringLiteral("/api/screen"),
                       CannedAnswer{200, R"({"epoch":5,"apps":[],"video":{"on":"none"},)"
                                         R"("audio":{"on":"none","route":"picture"}})"});
    emit f.wifi->screenStateEpochChanged(f.pcAId, 4U);
    REQUIRE(spinUntil([&] {
        return f.rest->count("POST", QStringLiteral("/api/screen")) > postsBeforeOrphan &&
               f.rest->allAnswered();
    }));
    const QJsonObject cleanupBody =
        QJsonDocument::fromJson(f.rest->requests().back().body).object();
    CHECK(cleanupBody.value(QStringLiteral("video")).toString() == QStringLiteral("none"));
    CHECK_FALSE(cleanupBody.contains(QStringLiteral("audio")));
}

TEST_CASE("ScreenSessionCoordinator supports video-only stream gaining sound, END restarted, "
          "switch-PC, quit flush, and transient timers",
          "[protocol][v6][coordinator]") {
    CoordinatorFixture f;
    f.connectPc(f.pcA);
    f.connectPc(f.pcB);
    REQUIRE(ScreenSessionCoordinatorTestAccess::ensureViewer(*f.coord));
    const QString tag = ScreenSessionCoordinatorTestAccess::viewerTagHex(*f.coord);

    // 1. Open a video-only stream (audio on another device, stream.audio omitted).
    f.rest->answerOnce(
        "POST", QStringLiteral("/api/screen"),
        CannedAnswer{200, f.makeSelfStreamState(101U, tag, /*withPic=*/true,
                                                /*withAudioSelf=*/false, QStringLiteral("device"),
                                                /*includeStreamAudio=*/false)});
    f.coord->playApp(f.pcAId, QStringLiteral("desktop"));
    REQUIRE(spinUntil([&] { return f.rest->allAnswered(); }));
    REQUIRE(ScreenSessionCoordinatorTestAccess::activeStreamId(*f.coord) == 101U);
    CHECK(ScreenSessionCoordinatorTestAccess::activeHasPicture(*f.coord));
    CHECK_FALSE(ScreenSessionCoordinatorTestAccess::activeHasSound(*f.coord));
    CHECK(ScreenSessionCoordinatorTestAccess::viewerSoundReady(*f.coord));

    // 2. Host returns sound to the SAME stream.id (101): sound becomes active without stream reset.
    f.rest->answerOnce(
        "GET", QStringLiteral("/api/screen"),
        CannedAnswer{200, f.makeSelfStreamState(101U, tag, /*withPic=*/true,
                                                /*withAudioSelf=*/true, QStringLiteral("picture"),
                                                /*includeStreamAudio=*/true)});
    emit f.wifi->screenStateEpochChanged(f.pcAId, 11U);
    REQUIRE(spinUntil([&] { return f.rest->allAnswered(); }));
    CHECK(ScreenSessionCoordinatorTestAccess::activeStreamId(*f.coord) == 101U);
    CHECK(ScreenSessionCoordinatorTestAccess::activeHasSound(*f.coord));

    // 3. OpenFailed audio stop posts {"audio":"none"} and shows CouldNotPlaySound without SMTC
    // pause.
    const long long postsBeforeAudioFail = f.rest->count("POST", QStringLiteral("/api/screen"));
    f.rest->answerOnce(
        "POST", QStringLiteral("/api/screen"),
        CannedAnswer{200, f.makeSelfStreamState(101U, tag, /*withPic=*/true,
                                                /*withAudioSelf=*/false, QStringLiteral("none"),
                                                /*includeStreamAudio=*/false)});
    ScreenSessionCoordinatorTestAccess::triggerAudioSystemStopped(
        *f.coord, f.pcAId, 101U, ScreenAudioOutput::StopCause::OpenFailed);
    REQUIRE(spinUntil([&] {
        return f.rest->count("POST", QStringLiteral("/api/screen")) > postsBeforeAudioFail &&
               f.rest->allAnswered();
    }));
    CHECK(f.coord->playWindowSnapshot().soundFailedTransient);
    CHECK(ScreenSessionCoordinatorTestAccess::smtcPausedPcId(*f.coord).isEmpty());

    // 4. END restarted stops ended stream, keeps Play window open, ignores stale old stream.id,
    //    retries via bounded backoff, and adopts the new stream.id when it arrives.
    const long long getsBeforeRestart = f.rest->count("GET", QStringLiteral("/api/screen"));
    // First GET returns the OLD stream.id (101) — must NOT fail or close Play window!
    f.rest->answerOnce(
        "GET", QStringLiteral("/api/screen"),
        CannedAnswer{200, f.makeSelfStreamState(101U, tag, /*withPic=*/true,
                                                /*withAudioSelf=*/true, QStringLiteral("picture"),
                                                /*includeStreamAudio=*/true)});
    ScreenSessionCoordinatorTestAccess::simulateRestartedEnd(*f.coord, f.pcAId, 101U);
    CHECK(ScreenSessionCoordinatorTestAccess::activeStreamId(*f.coord) == 0U);
    CHECK(f.coord->playWindowOpen());
    CHECK(ScreenSessionCoordinatorTestAccess::awaitingRestartPcId(*f.coord) == f.pcAId);
    REQUIRE(spinUntil([&] {
        return f.rest->count("GET", QStringLiteral("/api/screen")) == getsBeforeRestart + 1 &&
               f.rest->allAnswered();
    }));
    CHECK(f.coord->playWindowOpen());
    CHECK(ScreenSessionCoordinatorTestAccess::activeStreamId(*f.coord) == 0U);

    // Bounded backoff retry fires after 250 ms and receives replacement stream.id 102.
    f.rest->answerOnce(
        "GET", QStringLiteral("/api/screen"),
        CannedAnswer{200, f.makeSelfStreamState(102U, tag, /*withPic=*/true,
                                                /*withAudioSelf=*/true, QStringLiteral("picture"),
                                                /*includeStreamAudio=*/true)});
    f.fakeNowMs += 250;
    ScreenSessionCoordinatorTestAccess::fireTransientTimeout(*f.coord);
    REQUIRE(spinUntil([&] {
        return f.rest->count("GET", QStringLiteral("/api/screen")) == getsBeforeRestart + 2 &&
               f.rest->allAnswered();
    }));
    CHECK(ScreenSessionCoordinatorTestAccess::activeStreamId(*f.coord) == 102U);
    CHECK(ScreenSessionCoordinatorTestAccess::awaitingRestartPcId(*f.coord).isEmpty());
    CHECK(f.coord->playWindowOpen());

    // 5. Switching from PC A (video with attached sound) to PC B sends {"video":"none"} to PC A,
    //    NEVER {"audio":"none"}.
    const std::size_t reqsBeforeSwitch = f.rest->requests().size();
    f.rest->answer("POST", QStringLiteral("/api/screen"),
                   CannedAnswer{200, R"({"epoch":20,"apps":[],"video":{"on":"none"},)"
                                     R"("audio":{"on":"none","route":"picture"}})"});
    f.coord->playApp(f.pcBId, QStringLiteral("desktop"));
    REQUIRE(spinUntil([&] { return f.rest->allAnswered(); }));
    bool foundPcAStopVideo = false;
    for (std::size_t i = reqsBeforeSwitch; i < f.rest->requests().size(); ++i) {
        const auto& req = f.rest->requests()[i];
        if (req.verb == "POST" && req.path == QStringLiteral("/api/screen") &&
            req.host == f.pcA.ip) {
            const QJsonObject body = QJsonDocument::fromJson(req.body).object();
            CHECK(body.value(QStringLiteral("video")).toString() == QStringLiteral("none"));
            CHECK_FALSE(body.contains(QStringLiteral("audio")));
            foundPcAStopVideo = true;
        }
    }
    CHECK(foundPcAStopVideo);

    // 6. Close-app 10 s timeout fires via transientTimer_ even when picture is NOT here
    // (Cast/idle),
    //    and localPictureEnding expires after 10 min via transientTimer_ while idle.
    f.rest->answerOnce("DELETE", QStringLiteral("/api/screen/apps/steamBigPicture"),
                       CannedAnswer{200, R"({"epoch":21,"apps":[{"id":"steamBigPicture",)"
                                         R"("kind":"steamBigPicture","name":"Steam Big Picture",)"
                                         R"("running":true,"closing":true}],)"
                                         R"("video":{"on":"cast","name":"TV"},)"
                                         R"("audio":{"on":"none","route":"picture"}})"});
    f.coord->closeApp(f.pcAId, QStringLiteral("steamBigPicture"));
    REQUIRE(spinUntil([&] { return f.rest->allAnswered(); }));
    CHECK(f.coord->snapshotFor(f.pcAId).closingApp);
    CHECK(ScreenSessionCoordinatorTestAccess::transientTimerActive(*f.coord));

    f.fakeNowMs += dish::screen::kCloseAppStillRunningTimeoutMs;
    ScreenSessionCoordinatorTestAccess::fireTransientTimeout(*f.coord);
    CHECK_FALSE(f.coord->snapshotFor(f.pcAId).closingApp);

    // Local ending from 404 unknownApp clears after 10 min via transientTimer_ while idle.
    f.rest->answerOnce("POST", QStringLiteral("/api/screen"),
                       CannedAnswer{404, R"({"error":"unknownApp"})"});
    f.coord->playApp(f.pcAId, QStringLiteral("missingApp"));
    REQUIRE(spinUntil([&] {
        return f.coord->snapshotFor(f.pcAId).localPictureEnding ==
                   dish::screen::EndReason::LaunchFailed &&
               f.rest->allAnswered();
    }));
    CHECK(ScreenSessionCoordinatorTestAccess::transientTimerActive(*f.coord));

    f.fakeNowMs += (10LL * 60LL * 1000LL);
    ScreenSessionCoordinatorTestAccess::fireTransientTimeout(*f.coord);
    CHECK_FALSE(f.coord->snapshotFor(f.pcAId).localPictureEnding.has_value());
}

TEST_CASE("ScreenSessionCoordinator::shutdownForQuit sends video:none and flushes before callback",
          "[protocol][v6][coordinator]") {
    // Case 1: Active picture with attached sound -> sends {"video":"none"} and invokes onDone once
    // reply lands.
    {
        CoordinatorFixture f;
        f.connectPc(f.pcA);
        REQUIRE(ScreenSessionCoordinatorTestAccess::ensureViewer(*f.coord));
        const QString tag = ScreenSessionCoordinatorTestAccess::viewerTagHex(*f.coord);

        f.rest->answerOnce("POST", QStringLiteral("/api/screen"),
                           CannedAnswer{200, f.makeSelfStreamState(201U, tag, /*withPic=*/true,
                                                                   /*withAudioSelf=*/true,
                                                                   QStringLiteral("picture"),
                                                                   /*includeStreamAudio=*/true)});
        f.coord->playApp(f.pcAId, QStringLiteral("desktop"));
        REQUIRE(spinUntil([&] { return f.rest->allAnswered(); }));
        REQUIRE(ScreenSessionCoordinatorTestAccess::activeStreamId(*f.coord) == 201U);

        f.rest->hold();
        f.rest->answerOnce("POST", QStringLiteral("/api/screen"),
                           CannedAnswer{200, R"({"epoch":30,"apps":[],"video":{"on":"none"},)"
                                             R"("audio":{"on":"none","route":"picture"}})"});
        bool done = false;
        f.coord->shutdownForQuit([&] { done = true; });
        CHECK_FALSE(done);

        const QJsonObject stopBody =
            QJsonDocument::fromJson(f.rest->requests().back().body).object();
        CHECK(stopBody.value(QStringLiteral("video")).toString() == QStringLiteral("none"));
        CHECK_FALSE(stopBody.contains(QStringLiteral("audio")));

        f.rest->release();
        REQUIRE(spinUntil([&] { return done; }));
    }

    // Case 2: Unanswered stop POST still completes via bounded quit-flush timeout.
    {
        CoordinatorFixture f;
        f.connectPc(f.pcA);
        REQUIRE(ScreenSessionCoordinatorTestAccess::ensureViewer(*f.coord));
        const QString tag = ScreenSessionCoordinatorTestAccess::viewerTagHex(*f.coord);

        f.rest->answerOnce("POST", QStringLiteral("/api/screen"),
                           CannedAnswer{200, f.makeSelfStreamState(202U, tag, /*withPic=*/false,
                                                                   /*withAudioSelf=*/true,
                                                                   QStringLiteral("device"),
                                                                   /*includeStreamAudio=*/true)});
        f.coord->setSoundHere(f.pcAId, true);
        REQUIRE(spinUntil([&] { return f.rest->allAnswered(); }));
        REQUIRE(ScreenSessionCoordinatorTestAccess::activeStreamId(*f.coord) == 202U);

        f.rest->hold();
        bool done = false;
        f.coord->shutdownForQuit([&] { done = true; });
        CHECK_FALSE(done);

        const QJsonObject stopBody =
            QJsonDocument::fromJson(f.rest->requests().back().body).object();
        CHECK_FALSE(stopBody.contains(QStringLiteral("video")));
        CHECK(stopBody.value(QStringLiteral("audio")).toString() == QStringLiteral("none"));

        REQUIRE(spinUntil([&] { return done; }, 1000));
    }
}

TEST_CASE("WifiConnection identityChanged propagates through ConnectionsComposer to ConnectionRow",
          "[protocol][v6][identity]") {
    dish::composer::SessionSnapshot snap;
    snap.id = "mid:pc1";
    snap.presence = dish::reducer::SessionPresence::Idle;
    snap.name = "Desk PC";
    snap.ip = "10.0.0.5";
    snap.udpPort = 9876;
    snap.identityChanged = true;

    const auto rows = dish::composer::buildConnectionSummaries({snap}, {}, {"mid:pc1"}, {}, {});
    REQUIRE(rows.size() == 1U);
    CHECK(rows.front().identityChanged);

    // Distinct-until-changed detects toggling identityChanged.
    dish::composer::SessionSnapshot clean = snap;
    clean.identityChanged = false;
    CHECK(snap != clean);
}

TEST_CASE("Leave stream keeps Sound Alone alive on same ViewerIdentity and setSoundWithScreen "
          "posts picture",
          "[protocol][v6][leave][sound]") {
    CoordinatorFixture f;
    f.connectPc(f.pcA);
    REQUIRE(ScreenSessionCoordinatorTestAccess::ensureViewer(*f.coord));
    const QString tagBefore = ScreenSessionCoordinatorTestAccess::viewerTagHex(*f.coord);

    // Active picture + Sound here (route = device).
    f.rest->answerOnce(
        "POST", QStringLiteral("/api/screen"),
        CannedAnswer{200, f.makeSelfStreamState(301U, tagBefore, /*withPic=*/true,
                                                /*withAudioSelf=*/true, QStringLiteral("device"),
                                                /*includeStreamAudio=*/true)});
    f.coord->playApp(f.pcAId, QStringLiteral("desktop"));
    REQUIRE(spinUntil([&] { return f.rest->allAnswered(); }));
    REQUIRE(ScreenSessionCoordinatorTestAccess::activeHasPicture(*f.coord));
    REQUIRE(ScreenSessionCoordinatorTestAccess::activeHasSound(*f.coord));

    // Close Play window (Leave stream): video becomes "none", audio stays alive on SAME viewerTag!
    f.rest->answerOnce(
        "POST", QStringLiteral("/api/screen"),
        CannedAnswer{200, f.makeSelfStreamState(301U, tagBefore, /*withPic=*/false,
                                                /*withAudioSelf=*/true, QStringLiteral("device"),
                                                /*includeStreamAudio=*/true)});
    f.coord->closePlayWindow();
    REQUIRE(spinUntil([&] { return f.rest->allAnswered(); }));
    CHECK_FALSE(f.coord->playWindowOpen());
    CHECK(ScreenSessionCoordinatorTestAccess::activeHasSound(*f.coord));
    CHECK(ScreenSessionCoordinatorTestAccess::viewerTagHex(*f.coord) == tagBefore);

    // setSoundWithScreen posts route = "picture" (never "follow").
    f.rest->answerOnce(
        "POST", QStringLiteral("/api/screen"),
        CannedAnswer{200, f.makeSelfStreamState(302U, tagBefore, /*withPic=*/false,
                                                /*withAudioSelf=*/false, QStringLiteral("picture"),
                                                /*includeStreamAudio=*/false)});
    f.coord->setSoundWithScreen(f.pcAId);
    REQUIRE(spinUntil([&] { return f.rest->allAnswered(); }));
    const QJsonObject routeBody = QJsonDocument::fromJson(f.rest->requests().back().body).object();
    CHECK(routeBody.value(QStringLiteral("audio")).toString() == QStringLiteral("picture"));
}
