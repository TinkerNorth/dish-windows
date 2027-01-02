// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Narrow contract tests for ScreenMediaViewerAdapter, WinSystemMediaControlsAdapter,
// and ScreenViewer (WIN-18). Runs over loopback UDP with injected link probe;
// ScreenStackHarness and AppModel tests stay on FakeMediaViewerPort / FakeSystemMediaControlsPort.

#include "source/screen/ScreenMediaViewerAdapter.h"

#include "InstalledCatalog.h"
#include "Network/WinsockInit.h"
#include "core/util/Hex.h"
#include "core/screen/ViewerIdentity.h"

#include <catch2/catch_test_macros.hpp>

#include <QUdpSocket>

#include <array>
#include <cstdint>
#include <string>

using dish::source::screen::MediaOpenRequest;
using dish::source::screen::MediaStopCause;
using dish::source::screen::MediaStreamMetadata;
using dish::source::screen::MediaViewerPhase;
using dish::source::screen::ScreenMediaViewerAdapter;
using dish::source::screen::WinSystemMediaControlsAdapter;

TEST_CASE("ScreenMediaViewerAdapter: unbound defaults and custom link probe behave cleanly",
          "[screen][adapter][contract]") {
    QString probedIp;
    ScreenMediaViewerAdapter adapter([&probedIp](const QString& ip) {
        probedIp = ip;
        return QStringLiteral("ethernet");
    });

    CHECK_FALSE(adapter.isBound());
    CHECK(adapter.port() == 0U);
    CHECK(adapter.saltHex().empty());
    CHECK(adapter.tagHex().empty());
    CHECK(adapter.videoSink() == nullptr);
    CHECK(adapter.activeAudioEndpointName().empty());
    CHECK(adapter.activeAudioEndpointChannels() == 0U);
    CHECK(adapter.read().activeStreamId == 0U);
    CHECK(adapter.telemetrySnapshot().codec == dish::screen::ScreenCodec::Unknown);

    // Pre-bind mutators are safe no-ops.
    adapter.setSound(true);
    adapter.setAudioChannels(2U);
    adapter.reconfigureVideoDecoder("h264", false);
    adapter.updateTargetFps(60U);
    adapter.setStreamMetadata(MediaStreamMetadata{});
    adapter.stopVideoPipelineOnly();
    adapter.stopStream();
    adapter.close();

    // Link probe delegates to injected callback; null callback falls back to wifi.
    CHECK(adapter.probeLinkKind(QStringLiteral("10.0.0.5")) == QStringLiteral("ethernet"));
    CHECK(probedIp == QStringLiteral("10.0.0.5"));

    const ScreenMediaViewerAdapter fallbackProbe(nullptr);
    CHECK(fallbackProbe.probeLinkKind(QStringLiteral("10.0.0.5")) == QStringLiteral("wifi"));

    // Hardware capability probes return structured values without crashing.
    const auto caps = adapter.probeVideoCapabilities();
    CHECK_FALSE(caps.empty());
    (void)adapter.probeTargetDisplay(nullptr);
    (void)adapter.supportsYuv444();
}

TEST_CASE("ScreenMediaViewerAdapter: binds loopback UDP, validates viewer tag, and manages stream "
          "lifecycle",
          "[screen][adapter][contract]") {
    dish::test::ensureApp();
    const dish::net::WinsockInit winsock;
    ScreenMediaViewerAdapter adapter([](const QString&) { return QStringLiteral("ethernet"); });

    REQUIRE(adapter.ensureBound());
    CHECK(adapter.isBound());
    const std::uint16_t boundPort = adapter.port();
    CHECK(boundPort != 0U);
    CHECK(adapter.saltHex().size() == dish::screen::kMediaSaltBytes * 2U);
    CHECK(adapter.tagHex().size() == dish::screen::kViewerTagBytes * 2U);
    CHECK(adapter.videoSink() != nullptr);

    // Idempotent second ensureBound keeps the exact same socket & identity.
    const std::string tagHex = adapter.tagHex();
    const std::string saltHex = adapter.saltHex();
    REQUIRE(adapter.ensureBound());
    CHECK(adapter.port() == boundPort);
    CHECK(adapter.tagHex() == tagHex);
    CHECK(adapter.saltHex() == saltHex);

    // Bind a local loopback UDP peer so HermeticNetwork allows packets to it.
    QUdpSocket loopbackHost;
    REQUIRE(loopbackHost.bind(QHostAddress::LocalHost, 0));

    MediaOpenRequest req{};
    req.offer.streamId = 77U;
    req.offer.maxFrameBytes = 1024U * 1024U;
    req.offer.reportEveryFrames = 4U;
    req.pairingKey.fill(0x42U);
    req.streamSalt.fill(0x11U);
    req.hostIp = "127.0.0.1";
    req.hostPort = loopbackHost.localPort();
    req.videoCodec = "h264";
    req.wantPicture = true;
    req.wantSoundLoop = false;
    req.soundActive = false;
    req.captureStrategy = "virtual";

    // Wrong viewerTag is rejected without opening a stream.
    req.offeredTag.fill(0xFFU);
    CHECK_FALSE(adapter.open(req, [](MediaStopCause) {}));
    CHECK(adapter.read().activeStreamId == 0U);

    // Matching viewerTag opens the stream cleanly and reflects metadata & controls.
    const auto parsedTag = dish::util::fromHex(tagHex);
    REQUIRE(parsedTag.has_value());
    REQUIRE(parsedTag->size() == dish::screen::kViewerTagBytes);
    std::copy_n(parsedTag->begin(), dish::screen::kViewerTagBytes, req.offeredTag.begin());
    REQUIRE(adapter.open(req, [](MediaStopCause) {}));

    MediaStreamMetadata meta{};
    meta.codec = dish::screen::ScreenCodec::H264;
    meta.hdr = dish::screen::ScreenHdrProfile::Sdr;
    meta.displayMode = dish::screen::HostDisplayStrategy::VirtualCapture;
    meta.strategyActive = dish::screen::HostDisplayStrategy::VirtualCapture;
    meta.soundStrategyActive = dish::screen::HostSoundStrategy::Unknown;
    meta.virtualRefreshHz = 60U;
    meta.softwareEncoder = false;
    meta.encoderBackend = "nvenc";
    adapter.setStreamMetadata(meta);
    adapter.updateTargetFps(60U);
    adapter.setAudioChannels(2U);
    adapter.setSound(false);

    const auto reading = adapter.read();
    CHECK(reading.activeStreamId == 77U);
    CHECK(reading.phase == MediaViewerPhase::Opening);

    const auto tele = adapter.telemetrySnapshot();
    CHECK(tele.codec == dish::screen::ScreenCodec::H264);
    CHECK(tele.virtualRefreshHz == 60U);

    // Video-only stop keeps stream alive; reconfigureVideoDecoder runs safely; stopStream clears.
    adapter.stopVideoPipelineOnly();
    adapter.reconfigureVideoDecoder("h264", false);
    adapter.stopStream();
    CHECK(adapter.read().activeStreamId == 0U);

    // Closing tears down the socket cleanly; a closed viewer rejects future opens.
    adapter.close();
    CHECK_FALSE(adapter.open(req, [](MediaStopCause) {}));
}

TEST_CASE("WinSystemMediaControlsAdapter: null-hwnd attach, setState, and detach are safe",
          "[screen][smtc][contract]") {
    WinSystemMediaControlsAdapter smtc;
    smtc.attachWindow(nullptr, [] {}, [] {});
    smtc.setState(false, false, L"");
    smtc.setState(true, true, L"Desk PC");
    smtc.detach();
    SUCCEED();
}
