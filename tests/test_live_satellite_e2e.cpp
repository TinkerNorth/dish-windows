// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Opt-in real-Satellite loopback E2E harness (ERR-UX-13). Driven by
// scripts/e2e_local.ps1 against a fresh synthetic-source Satellite instance.
// When DISH_E2E_SATELLITE_HOST is unset (default CI / developer ctest), every
// test case cleanly returns without touching the network or any local process.

#include "Models/Models.h"
#include "Network/HTTPClient.h"
#include "core/util/Hex.h"
#include "core/model/Protocol.h"
#include "core/screen/ViewerIdentity.h"
#include "core/wire/SessionCrypto.h"

#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QString>
#include <QThread>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace {

struct LiveE2EConfig {
    QString host;
    int port = 9443;
    QString pin;
    QString deviceId;
};

std::optional<LiveE2EConfig> readConfig() {
    const QString host = qEnvironmentVariable("DISH_E2E_SATELLITE_HOST");
    if (host.isEmpty()) { return std::nullopt; }
    const QString portStr = qEnvironmentVariable("DISH_E2E_SATELLITE_PORT");
    const QString pin = qEnvironmentVariable("DISH_E2E_SATELLITE_PIN");
    const QString dev = qEnvironmentVariable("DISH_E2E_DEVICE_ID");
    LiveE2EConfig cfg;
    cfg.host = host;
    bool portOk = false;
    const int parsedPort = portStr.toInt(&portOk);
    cfg.port = (portOk && parsedPort > 0 && parsedPort <= 65535) ? parsedPort : 9443;
    cfg.pin = pin;
    cfg.deviceId = dev.isEmpty() ? QStringLiteral("dish-win-e2e-harness") : dev;
    return cfg;
}

bool spinUntil(const std::function<bool()>& done, int limitMs = 5000) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < limitMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        if (!done()) { QThread::msleep(5); }
    }
    return done();
}

} // namespace

TEST_CASE("Live Satellite Protocol v8 E2E lifecycle (opt-in)", "[e2e][live]") {
    const auto cfg = readConfig();
    if (!cfg.has_value()) {
        SKIP("DISH_E2E_SATELLITE_HOST is unset; run via scripts/e2e_local.ps1");
    }

    int argc = 1;
    char appName[] = "DishLiveSatelliteE2ETests";
    char* argv[] = {appName, nullptr};
    QCoreApplication app(argc, argv);

    dish::net::HTTPClient client;
    client.setPinVerifier([](const QString&, const QByteArray&, bool& mismatch) {
        mismatch = false;
        return true;
    });

    // 1. Pair using the provided PIN (when paired fresh against synthetic Satellite).
    QString proofHex;
    if (!cfg->pin.isEmpty()) {
        std::optional<dish::models::PairResponse> pairResp;
        client.pair(cfg->host, cfg->port, cfg->deviceId, QStringLiteral("Dish Windows E2E"),
                    cfg->pin, QString{}, dish::proto::kProtocolVersion,
                    [&](const dish::models::PairResponse& r, bool) { pairResp = r; });
        REQUIRE(spinUntil([&] { return pairResp.has_value(); }));
        REQUIRE(pairResp->ok);
        REQUIRE(pairResp->sharedKey.has_value());
        std::array<std::uint8_t, dish::wire::kCryptoKeySize> key{};
        const auto rawKey = dish::util::fromHex(pairResp->sharedKey->toStdString());
        REQUIRE(rawKey.has_value());
        REQUIRE(rawKey->size() == key.size());
        std::copy(rawKey->begin(), rawKey->end(), key.begin());
        proofHex = QString::fromStdString(
            dish::wire::computeHmacProof(key.data(), cfg->deviceId.toStdString()));
    }

    // 2. Establish Protocol v8 session requesting screen grant.
    std::optional<dish::models::SessionResponse> sessResp;
    client.putSession(cfg->host, cfg->port, cfg->deviceId, QStringLiteral("Dish Windows E2E"),
                      proofHex, {}, false, true, dish::proto::kProtocolVersion,
                      [&](const dish::models::SessionResponse& r, bool) { sessResp = r; });
    REQUIRE(spinUntil([&] { return sessResp.has_value(); }));
    REQUIRE(sessResp->reachable);

    // 3. Query GET /api/screen, GET /api/screen/displays, GET /api/screen/streams.
    std::optional<dish::models::ScreenStateDto> stateBefore;
    client.getScreen(cfg->host, cfg->port, cfg->deviceId, proofHex, QStringLiteral("en-US"),
                     [&](const dish::models::ScreenStateDto& s) { stateBefore = s; });
    REQUIRE(spinUntil([&] { return stateBefore.has_value(); }));
    REQUIRE(stateBefore->reachable);

    std::optional<dish::models::ScreenDisplaysDto> displays;
    client.getScreenDisplays(cfg->host, cfg->port, cfg->deviceId, proofHex,
                             [&](const dish::models::ScreenDisplaysDto& d) { displays = d; });
    REQUIRE(spinUntil([&] { return displays.has_value(); }));
    REQUIRE(displays->reachable);

    std::optional<dish::models::ScreenStreamsListDto> streamsBefore;
    client.getScreenStreams(
        cfg->host, cfg->port, cfg->deviceId, proofHex,
        [&](const dish::models::ScreenStreamsListDto& s) { streamsBefore = s; });
    REQUIRE(spinUntil([&] { return streamsBefore.has_value(); }));
    REQUIRE(streamsBefore->reachable);

    // 4. Create v8 stream (POST /api/screen/streams -> HTTP 201).
    dish::screen::ViewerIdentity viewerId;
    dish::models::ViewerDto viewer;
    viewer.port = 19880;
    viewer.salt = QString::fromStdString(viewerId.saltHex());
    viewer.aead = {QStringLiteral("chacha20poly1305")};
    viewer.link = QStringLiteral("ethernet");
    viewer.liveAudioSwitch = true;
    viewer.audio.codecs = {QStringLiteral("opus")};
    viewer.audio.maxChannels = 8;
    viewer.audio.preferredChannels = 2;

    dish::models::ScreenStreamCreateDto createReq;
    createReq.mode = QStringLiteral("attach");
    createReq.audioRoute = QStringLiteral("with_stream");
    createReq.inputPolicy = QStringLiteral("interactive");
    createReq.viewer = viewer;

    std::optional<dish::models::ScreenStreamResponseDto> created;
    client.postScreenStream(cfg->host, cfg->port, cfg->deviceId, proofHex, QStringLiteral("en-US"),
                            createReq,
                            [&](const dish::models::ScreenStreamResponseDto& r) { created = r; });
    REQUIRE(spinUntil([&] { return created.has_value(); }));
    REQUIRE(created->httpStatus == 201);
    REQUIRE_FALSE(created->streamId.isEmpty());

    // 5. Live audio channel transitions 2.0 -> 5.1 -> 7.1 -> 2.0 + canonical v8 audio
    //    routes ("pc_only" -> "with_stream") and sources ("app_process" -> "system_default").
    for (const int ch : {6, 8, 2}) {
        dish::models::ScreenStreamPatchDto patch;
        dish::models::ScreenQuickSettingsPostDto qs;
        qs.audioChannels = ch;
        patch.quickSettings = qs;
        patch.audioRoute = (ch == 6) ? QStringLiteral("pc_only") : QStringLiteral("with_stream");
        patch.audioSource =
            (ch == 6) ? QStringLiteral("app_process") : QStringLiteral("system_default");
        std::optional<dish::models::ScreenStreamResponseDto> patched;
        client.patchScreenStream(
            cfg->host, cfg->port, created->streamId, cfg->deviceId, proofHex,
            QStringLiteral("en-US"), patch,
            [&](const dish::models::ScreenStreamResponseDto& r) { patched = r; });
        REQUIRE(spinUntil([&] { return patched.has_value(); }));
        REQUIRE(patched->reachable);
        REQUIRE(patched->httpStatus == 200);
    }

    // 6. Non-destructive leave (DELETE /api/screen/streams/:id?stopApp=false).
    std::optional<dish::models::ScreenStateDto> deleted;
    client.deleteScreenStream(
        cfg->host, cfg->port, created->streamId, cfg->deviceId, proofHex, QStringLiteral("en-US"),
        [&](const dish::models::ScreenStateDto& s) { deleted = s; }, false);
    REQUIRE(spinUntil([&] { return deleted.has_value(); }));
    REQUIRE(deleted->reachable);
}
