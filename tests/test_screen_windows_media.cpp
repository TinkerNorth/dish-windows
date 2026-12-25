// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Windows-side media engine tests: ScreenMediaSocket loopback + wake,
// ScreenVideoSink mailbox overwrite semantics, runtime FFmpeg LGPL video
// decoder capability probe (H.264 & HEVC), ScreenMediaControls safe unattached
// lifecycle, and ScreenViewer bind/identity/close.

#include "Network/WinsockInit.h"
#include "core/screen/AspectFit.h"
#include "source/screen/ScreenMediaControls.h"
#include "source/screen/ScreenMediaSocket.h"
#include "source/screen/ScreenVideoDecoder.h"
#include "source/screen/ScreenVideoFrame.h"
#include "source/screen/ScreenViewer.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>

namespace scr = dish::source::screen;

TEST_CASE(
    "ScreenMediaSocket binds an ephemeral port, sends/receives on loopback, and wakes WSAPoll",
    "[screen][windows][socket]") {
    const dish::net::WinsockInit winsock;

    scr::ScreenMediaSocket a;
    scr::ScreenMediaSocket b;
    REQUIRE(a.open());
    REQUIRE(b.open());
    REQUIRE(a.localPort() != 0U);
    REQUIRE(b.localPort() != 0U);
    REQUIRE(a.localPort() != b.localPort());

    const auto dst = scr::ScreenMediaSocket::parseIpv4("127.0.0.1", b.localPort());
    REQUIRE(dst.valid());

    // Best-effort qWave attachment on loopback must never crash or fail socket operations.
    a.attachHostQos(dst);

    const std::array<std::uint8_t, 8> payload{0x10, 0x20, 0x30, 0x40, 0x55, 0x66, 0x77, 0x88};
    REQUIRE(a.sendTo(dst, payload.data(), payload.size()));

    // Wait briefly for loopback delivery.
    scr::DatagramBatch batch;
    std::size_t got = 0U;
    for (int i = 0; i < 20 && got == 0U; ++i) {
        static_cast<void>(b.wait(10'000ULL));
        got = b.receiveBatch(batch);
    }
    REQUIRE(got == 1U);
    REQUIRE(batch.length(0U) == payload.size());
    REQUIRE(std::equal(payload.begin(), payload.end(), batch.bytes(0U)));
    REQUIRE(batch.sender(0U).portHostOrder == a.localPort());

    // Wake interrupts an indefinite wait immediately.
    std::atomic<bool> woke{false};
    std::thread waiter([&] { woke.store(b.wait(500'000ULL), std::memory_order_release); });
    std::this_thread::sleep_for(std::chrono::milliseconds(15));
    b.wake();
    waiter.join();
    CHECK(woke.load(std::memory_order_acquire));

    a.detachHostQos();
    a.close();
    b.close();
    CHECK_FALSE(a.isOpen());
    CHECK_FALSE(b.isOpen());
}

TEST_CASE("ScreenVideoSink keeps only the newest frame and notifies on publish and clear",
          "[screen][windows][sink]") {
    scr::ScreenVideoSink sink;
    int callbacks = 0;
    sink.setFrameReadyCallback([&] { ++callbacks; });

    scr::PresentedVideoFrame first{};
    first.kind = scr::PresentedVideoFrame::Kind::CpuNv12;
    first.frameNumber = 1U;
    first.presentedUs = 1000ULL;
    first.cpu = std::make_shared<scr::CpuVideoFrame>();
    CHECK_FALSE(sink.publish(first));
    CHECK(sink.hasFrame());
    CHECK(sink.lastFrameUs() == 1000ULL);
    CHECK(callbacks == 1);

    scr::PresentedVideoFrame second{};
    second.kind = scr::PresentedVideoFrame::Kind::CpuNv12;
    second.frameNumber = 2U;
    second.presentedUs = 2000ULL;
    second.cpu = std::make_shared<scr::CpuVideoFrame>();
    CHECK(sink.publish(second));
    CHECK(sink.lastFrameUs() == 2000ULL);
    CHECK(callbacks == 2);

    scr::PresentedVideoFrame taken{};
    std::uint64_t serial = 0U;
    REQUIRE(sink.takePending(taken, serial));
    CHECK(taken.frameNumber == 2U);
    CHECK(serial == 2U);
    CHECK_FALSE(sink.takePending(taken, serial));

    sink.clear();
    CHECK_FALSE(sink.hasFrame());
    CHECK(sink.lastFrameUs() == 0ULL);
    REQUIRE(sink.takePending(taken, serial));
    CHECK(taken.kind == scr::PresentedVideoFrame::Kind::Empty);
}

TEST_CASE("probeViewerVideoCapabilities opens real LGPL FFmpeg HEVC and H.264 decoders",
          "[screen][windows][decoder]") {
    const auto caps = scr::probeViewerVideoCapabilities();
    REQUIRE_FALSE(caps.empty());
    bool foundHevc = false;
    bool foundH264 = false;
    for (const auto& cap : caps) {
        CHECK(cap.maxWidth >= 1920);
        CHECK(cap.maxHeight >= 1080);
        CHECK(cap.maxFps >= 60);
        if (cap.codec == QStringLiteral("hevc")) { foundHevc = true; }
        if (cap.codec == QStringLiteral("h264")) { foundH264 = true; }
    }
    CHECK(foundHevc);
    CHECK(foundH264);
    // HEVC must be preferred before H.264 when both open.
    CHECK(caps.front().codec == QStringLiteral("hevc"));
}

TEST_CASE("ScreenMediaControls is safe when unattached or passed a null window handle",
          "[screen][windows][smtc]") {
    scr::ScreenMediaControls smtc;
    CHECK_FALSE(smtc.isAttached());
    CHECK_FALSE(smtc.attachWindow(nullptr, {}, {}));
    smtc.setState(true, true);
    smtc.setState(false, false);
    smtc.detach();
    CHECK_FALSE(smtc.isAttached());
}

TEST_CASE("ScreenViewer binds a socket, exposes non-zero port and ViewerTag, and closes cleanly",
          "[screen][windows][viewer]") {
    const dish::net::WinsockInit winsock;
    auto viewer = scr::ScreenViewer::bind();
    REQUIRE(viewer != nullptr);
    CHECK(viewer->port() != 0U);
    CHECK(viewer->tag().size() == dish::screen::kViewerTagBytes);
    CHECK(viewer->tagHex().size() == dish::screen::kViewerTagBytes * 2U);

    const scr::ViewerReading idle = viewer->read();
    CHECK(idle.phase == scr::ViewerPhase::Opening);
    CHECK(idle.framesShown == 0U);

    viewer->setSound(true);
    viewer->setSound(false);
    viewer->close();
}

TEST_CASE("computeAspectFit centers letterboxed and pillarboxed video frames accurately",
          "[screen][aspect]") {
    // 16:9 inside 16:10 -> letterboxed vertically.
    const auto letter = dish::screen::computeAspectFit(1920.0, 1200.0, 1920, 1080);
    CHECK(letter.x == Catch::Approx(0.0));
    CHECK(letter.y == Catch::Approx(60.0));
    CHECK(letter.width == Catch::Approx(1920.0));
    CHECK(letter.height == Catch::Approx(1080.0));

    // 4:3 inside 16:9 -> pillarboxed horizontally.
    const auto pillar = dish::screen::computeAspectFit(1920.0, 1080.0, 1440, 1080);
    CHECK(pillar.x == Catch::Approx(240.0));
    CHECK(pillar.y == Catch::Approx(0.0));
    CHECK(pillar.width == Catch::Approx(1440.0));
    CHECK(pillar.height == Catch::Approx(1080.0));

    // Invalid dimensions return empty rect.
    const auto empty = dish::screen::computeAspectFit(1920.0, 1080.0, 0, 1080);
    CHECK(empty.width == 0.0);
    CHECK(empty.height == 0.0);
}
