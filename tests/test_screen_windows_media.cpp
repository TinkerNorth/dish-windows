// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Windows-side media engine tests: ScreenMediaSocket loopback + wake,
// ScreenVideoSink mailbox overwrite semantics, what the viewer offers for the
// video decoders a PC has and an H.264 Annex-B decode smoke,
// ScreenMediaControls safe unattached lifecycle, and ScreenViewer
// bind/identity/close.

#include "HermeticNetwork.h"
#include "Network/WinsockInit.h"
#include "core/screen/AspectFit.h"
#include "core/screen/DxgiPresenterPolicy.h"
#include "core/screen/StreamClock.h"
#include "core/screen/ViewerLink.h"
#include "source/screen/ScreenAudioOutput.h"
#include "source/screen/ScreenMediaControls.h"
#include "source/screen/ScreenMediaSocket.h"
#include "source/screen/ScreenMediaViewerAdapter.h"
#include "source/screen/ScreenVideoDecoder.h"
#include "source/screen/ScreenVideoFrame.h"
#include "source/screen/ScreenVideoPresenter.h"
#include "source/screen/ScreenViewer.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <set>
#include <thread>
#include <vector>

namespace scr = dish::source::screen;

namespace {

// Minimal valid 64x64 Constrained Baseline H.264 Annex-B IDR access unit
// (SPS with max_num_reorder_frames=0 + PPS + solid-color IDR slice, 69 bytes).
constexpr std::array<std::uint8_t, 69> kH264Idr64x64{{
    0x00U, 0x00U, 0x00U, 0x01U, 0x67U, 0x42U, 0xC0U, 0x1EU, 0xDAU, 0x10U, 0x9BU, 0x01U,
    0x10U, 0x00U, 0x00U, 0x03U, 0x00U, 0x10U, 0x00U, 0x00U, 0x03U, 0x03U, 0x28U, 0xF1U,
    0x62U, 0xEAU, 0x00U, 0x00U, 0x00U, 0x01U, 0x68U, 0xCEU, 0x0FU, 0x2CU, 0x80U, 0x00U,
    0x00U, 0x01U, 0x65U, 0x88U, 0x84U, 0x0AU, 0xF1U, 0x18U, 0xA0U, 0x00U, 0x23U, 0x63U,
    0x1CU, 0x00U, 0x04U, 0x3AU, 0xA3U, 0x80U, 0x00U, 0x86U, 0x3CU, 0x9CU, 0x9CU, 0x9DU,
    0x75U, 0xD7U, 0x5DU, 0x75U, 0xD7U, 0x5DU, 0x75U, 0xD7U, 0x5EU,
}};

} // namespace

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
    CHECK(dish::test::askedForEveryAddress(a.localPort())); // the satellite is another PC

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
    auto secondCpu = std::make_shared<scr::CpuVideoFrame>();
    secondCpu->isP010 = true;
    secondCpu->isHdr10 = true;
    second.cpu = std::move(secondCpu);
    CHECK(sink.publish(second));
    CHECK(sink.lastFrameUs() == 2000ULL);
    CHECK(sink.isHdr10());
    CHECK(callbacks == 2);

    scr::PresentedVideoFrame taken{};
    std::uint64_t serial = 0U;
    REQUIRE(sink.takePending(taken, serial));
    CHECK(taken.frameNumber == 2U);
    CHECK(taken.isHdr10());
    CHECK(serial == 2U);
    CHECK_FALSE(sink.takePending(taken, serial));

    sink.clear();
    CHECK_FALSE(sink.hasFrame());
    CHECK_FALSE(sink.isHdr10());
    CHECK(sink.lastFrameUs() == 0ULL);
    REQUIRE(sink.takePending(taken, serial));
    CHECK(taken.kind == scr::PresentedVideoFrame::Kind::Empty);

    // sharedD3D11Allowed defaults true, flips atomically to false, and persists across clear().
    CHECK(sink.sharedD3D11Allowed());
    sink.setSharedD3D11Allowed(false);
    CHECK_FALSE(sink.sharedD3D11Allowed());
    sink.clear();
    CHECK_FALSE(sink.sharedD3D11Allowed());
}

TEST_CASE("SharedHandleOwner keeps OS handles alive until both slot and in-flight frame release",
          "[screen][windows][sink]") {
    static int closeCalls = 0;
    static void* lastClosed = nullptr;
    closeCalls = 0;
    lastClosed = nullptr;

    int dummy = 42;
    void* fakeHandle = &dummy;
    auto owner = std::make_shared<scr::SharedHandleOwner>(fakeHandle, [](void* h) noexcept {
        ++closeCalls;
        lastClosed = h;
    });

    scr::PresentedVideoFrame frame{};
    frame.kind = scr::PresentedVideoFrame::Kind::SharedD3D11;
    frame.gpu.sharedHandle = owner;
    frame.gpu.surfaceId = 1U;

    // Decoder drops its ring slot owner while frame is still in flight.
    owner.reset();
    CHECK(closeCalls == 0);
    CHECK(frame.gpu.sharedNtHandle() == fakeHandle);

    // Renderer finishes with frame -> handle closes exactly once.
    frame = scr::PresentedVideoFrame{};
    CHECK(closeCalls == 1);
    CHECK(lastClosed == fakeHandle);
}

TEST_CASE("ScreenVideoPresenter preserves live textures on rebuild failure, retains keyed mutex "
          "across repaints, and clears on detach",
          "[screen][windows][presenter]") {
    struct FakeTexture {
        std::set<const FakeTexture*>* liveSet = nullptr;
        int id = 0;
        FakeTexture(std::set<const FakeTexture*>* set, int texId) : liveSet(set), id(texId) {
            liveSet->insert(this);
        }
        ~FakeTexture() { liveSet->erase(this); }
    };

    struct FakeMutex {
        std::uint64_t surfaceId = 0U;
        bool held = false;
        int acquires = 0;
        int releases = 0;
    };

    struct FakeBackend {
        using TexturePtr = std::unique_ptr<FakeTexture>;
        using TextureRaw = FakeTexture*;
        using KeyedMutexHandle = std::shared_ptr<FakeMutex>;
        struct SharedSlot {
            std::uint64_t surfaceId = 0U;
            KeyedMutexHandle keyedMutex;
            TexturePtr yTex;
            TexturePtr uvTex;
        };

        std::set<const FakeTexture*> liveTextures;
        std::vector<std::shared_ptr<FakeMutex>> allMutexes;
        TextureRaw boundY = nullptr;
        TextureRaw boundUv = nullptr;
        bool boundIsP010 = false;
        bool boundIsHdr10 = false;
        bool attached = false;
        int nextTexId = 1;
        bool d3d11Supported = true;
        bool failNextOpen = false;
        bool failNextAcquire = false;
        bool failNextCpuCreate = false;
        int unsupportedCount = 0;
        int dirtyCount = 0;

        bool boundPointersAreLive() const {
            if (!attached) { return boundY == nullptr && boundUv == nullptr; }
            return boundY != nullptr && boundUv != nullptr && liveTextures.count(boundY) == 1U &&
                   liveTextures.count(boundUv) == 1U;
        }

        bool isSharedD3D11Supported() const noexcept { return d3d11Supported; }

        bool openSharedSlot(const scr::SharedVideoSurface& surface, SharedSlot& slotOut) {
            if (failNextOpen) {
                failNextOpen = false;
                return false;
            }
            slotOut.surfaceId = surface.surfaceId;
            auto mtx = std::make_shared<FakeMutex>();
            mtx->surfaceId = surface.surfaceId;
            allMutexes.push_back(mtx);
            slotOut.keyedMutex = std::move(mtx);
            slotOut.yTex = std::make_unique<FakeTexture>(&liveTextures, nextTexId++);
            slotOut.uvTex = std::make_unique<FakeTexture>(&liveTextures, nextTexId++);
            return true;
        }

        bool acquireKeyedMutex(KeyedMutexHandle& mutex) {
            if (failNextAcquire || !mutex) {
                failNextAcquire = false;
                return false;
            }
            CHECK_FALSE(mutex->held);
            mutex->held = true;
            ++mutex->acquires;
            return true;
        }

        void releaseKeyedMutex(KeyedMutexHandle& mutex) {
            if (!mutex) { return; }
            CHECK(mutex->held);
            mutex->held = false;
            ++mutex->releases;
        }

        bool hasKeyedMutex(const KeyedMutexHandle& mutex) const noexcept {
            return mutex != nullptr;
        }

        void resetKeyedMutex(KeyedMutexHandle& mutex) const noexcept { mutex.reset(); }

        bool createCpuTextures(std::uint32_t, std::uint32_t, bool, TexturePtr& yOut,
                               TexturePtr& uvOut) {
            if (failNextCpuCreate) {
                failNextCpuCreate = false;
                return false;
            }
            yOut = std::make_unique<FakeTexture>(&liveTextures, nextTexId++);
            uvOut = std::make_unique<FakeTexture>(&liveTextures, nextTexId++);
            return true;
        }

        void bindMaterial(TextureRaw yTex, TextureRaw uvTex, bool isP010, bool isHdr10,
                          bool /*isFullRange*/, const std::shared_ptr<const scr::CpuVideoFrame>&) {
            boundY = yTex;
            boundUv = uvTex;
            boundIsP010 = isP010;
            boundIsHdr10 = isHdr10;
        }

        void setVideoAttached(bool a) { attached = a; }
        void markMaterialDirty() { ++dirtyCount; }
        void onSharedD3D11Unsupported() { ++unsupportedCount; }
    };

    int handleAnchor = 1;
    auto makeSharedFrame = [&](std::uint64_t surfaceId, std::uint64_t gen, std::uint32_t w,
                               std::uint32_t h) {
        scr::PresentedVideoFrame f{};
        f.kind = scr::PresentedVideoFrame::Kind::SharedD3D11;
        f.gpu.sharedHandle = std::make_shared<scr::SharedHandleOwner>(&handleAnchor, nullptr);
        f.gpu.surfaceId = surfaceId;
        f.gpu.generation = gen;
        f.gpu.width = w;
        f.gpu.height = h;
        return f;
    };

    auto makeCpuFrame = [](std::uint32_t w, std::uint32_t h) {
        scr::PresentedVideoFrame f{};
        f.kind = scr::PresentedVideoFrame::Kind::CpuNv12;
        auto cpu = std::make_shared<scr::CpuVideoFrame>();
        cpu->width = w;
        cpu->height = h;
        f.cpu = std::move(cpu);
        return f;
    };

    FakeBackend backend;
    {
        scr::ScreenVideoPresenter<FakeBackend> presenter(backend);

        // 1. Present shared slot 1 (gen 1): key 1 stays held across repaints!
        REQUIRE(presenter.applyFrame(makeSharedFrame(1U, 1U, 1920U, 1080U)));
        CHECK(backend.boundPointersAreLive());
        REQUIRE(backend.allMutexes.size() == 1U);
        CHECK(backend.allMutexes[0]->held);
        CHECK(backend.allMutexes[0]->acquires == 1);
        CHECK(backend.allMutexes[0]->releases == 0);

        // 2. Generation 2 rebuild fails on OpenSharedResource1: old bound textures MUST stay live,
        //    slot 1 mutex MUST stay held, and unsupported fallback is signalled!
        backend.failNextOpen = true;
        CHECK_FALSE(presenter.applyFrame(makeSharedFrame(2U, 2U, 2560U, 1440U)));
        CHECK(backend.boundPointersAreLive());
        CHECK(backend.allMutexes[0]->held);
        CHECK(backend.unsupportedCount == 1);

        // 3. Generation 2 rebuild fails on AcquireSync: old bound textures still live, no UAF,
        //    and transient acquire miss does NOT mark D3D11 unsupported!
        backend.failNextAcquire = true;
        CHECK_FALSE(presenter.applyFrame(makeSharedFrame(3U, 2U, 2560U, 1440U)));
        CHECK(backend.boundPointersAreLive());
        CHECK(backend.allMutexes[0]->held);
        CHECK(backend.unsupportedCount == 1);

        // 4. Present shared slot 4 (gen 1, same ring, P010 HDR10): acquires slot 4 THEN releases
        // slot 1!
        auto hdrFrame = makeSharedFrame(4U, 1U, 1920U, 1080U);
        hdrFrame.gpu.isP010 = true;
        hdrFrame.gpu.isHdr10 = true;
        REQUIRE(presenter.applyFrame(hdrFrame));
        CHECK(backend.boundPointersAreLive());
        CHECK(presenter.isHdr10());
        CHECK(backend.boundIsP010);
        CHECK(backend.boundIsHdr10);
        CHECK_FALSE(backend.allMutexes[0]->held);
        CHECK(backend.allMutexes[0]->releases == 1);
        CHECK(backend.allMutexes.back()->held);

        // 5. Switch to CPU frame: releases active keyed mutex & clears GPU cache cleanly.
        REQUIRE(presenter.applyFrame(makeCpuFrame(1280U, 720U)));
        CHECK(backend.boundPointersAreLive());
        CHECK_FALSE(presenter.zeroCopy());
        CHECK_FALSE(presenter.isHdr10());
        CHECK_FALSE(backend.boundIsP010);
        CHECK_FALSE(backend.boundIsHdr10);
        CHECK(presenter.cachedSharedCount() == 0U);
        for (const auto& m : backend.allMutexes) { CHECK_FALSE(m->held); }

        // 6. CPU resolution change fails texture allocation: previous CPU textures stay live!
        backend.failNextCpuCreate = true;
        CHECK_FALSE(presenter.applyFrame(makeCpuFrame(1920U, 1080U)));
        CHECK(backend.boundPointersAreLive());

        // 7. Non-D3D11 backend notifies unsupported without corrupting current frame.
        backend.d3d11Supported = false;
        CHECK_FALSE(presenter.applyFrame(makeSharedFrame(5U, 3U, 1920U, 1080U)));
        CHECK(backend.boundPointersAreLive());
        CHECK(backend.unsupportedCount == 2);

        // 8. setSink(nullptr) / clear() detaches node, nulls material, and frees all textures.
        presenter.clear();
        CHECK_FALSE(presenter.hasResourcesOrPicture());
        CHECK_FALSE(backend.attached);
        CHECK(backend.boundY == nullptr);
        CHECK(backend.boundUv == nullptr);
        CHECK(backend.liveTextures.empty());
    }
}

TEST_CASE("The viewer offers AV1 before HEVC before H.264, each as far as its decoder goes",
          "[screen][windows][decoder]") {
    constexpr auto kGpu = scr::VideoDecoderBackend::MediaFoundationD3D11;
    constexpr auto kCpu = scr::VideoDecoderBackend::MediaFoundationSoftware;

    const auto all = scr::viewerVideoCapabilities(
        {.av1 = kGpu, .hevc = kGpu, .h264 = kCpu, .av1Main10 = true, .hevcMain10 = false});
    REQUIRE(all.size() == 3U);
    CHECK(all[0].codec == QStringLiteral("av1"));
    CHECK(all[0].maxWidth == 7680);
    CHECK(all[0].maxFps == 240);
    CHECK(all[0].hdr10);
    CHECK(all[1].codec == QStringLiteral("hevc"));
    CHECK_FALSE(all[1].hdr10);
    CHECK(all[2].codec == QStringLiteral("h264"));
    CHECK(all[2].maxWidth == 1920);
    CHECK(all[2].maxFps == 60);

    // Ten bits need the GPU, and a codec nothing opened is not offered.
    const auto software = scr::viewerVideoCapabilities({.hevc = kCpu, .hevcMain10 = true});
    REQUIRE(software.size() == 1U);
    CHECK_FALSE(software[0].hdr10);
}

TEST_CASE("The decoder probe reports what the decoder itself opens, and the viewer offers it",
          "[screen][windows][decoder]") {
    const scr::OpenedVideoDecoders opened = scr::probeVideoDecoders();
    CHECK(opened.h264.has_value()); // Windows carries one of its own
    CHECK(opened.hevc.has_value() == scr::ScreenVideoDecoder::supportsHevc());
    CHECK(opened.av1.has_value() == scr::ScreenVideoDecoder::supportsAv1());
    CHECK(opened.hevcMain10 == scr::ScreenVideoDecoder::supportsHevcMain10());
    CHECK(opened.av1Main10 == scr::ScreenVideoDecoder::supportsAv1Main10());

    const auto offered = scr::ScreenMediaViewerAdapter().probeVideoCapabilities();
    CHECK(offered.size() == scr::viewerVideoCapabilities(opened).size());
}

TEST_CASE("The display HDR probe answers on any adapter, headless ones too",
          "[screen][windows][hdr]") {
    const scr::DisplayHdrCapabilities display = scr::probeDisplayHdr10(nullptr);
    CHECK((display.hdrActive || display.maxLuminanceNits == 0));
}

TEST_CASE("ScreenVideoDecoder decodes an H.264 Annex-B IDR frame via Media Foundation",
          "[screen][windows][decoder]") {
    dish::screen::DecoderLink link;
    dish::screen::ViewerCounters counters;
    const dish::screen::StreamClock clock;
    scr::ScreenVideoSink sink;
    scr::VideoDecoderLadder ladder;

    std::atomic<int> frameNotifications{0};
    sink.setFrameReadyCallback([&] { frameNotifications.fetch_add(1, std::memory_order_relaxed); });

    scr::ScreenVideoDecoder decoder("h264", link, counters, clock, sink, ladder);
    decoder.start(nullptr, nullptr);

    const auto openDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!counters.decoderRunning.load(std::memory_order_acquire) &&
           !counters.decoderSpent.load(std::memory_order_acquire) &&
           std::chrono::steady_clock::now() < openDeadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    REQUIRE(counters.decoderRunning.load(std::memory_order_acquire));

    const std::uint32_t life = link.life.load(std::memory_order_acquire);
    for (std::uint32_t frameNum = 1U; frameNum <= 2U; ++frameNum) {
        dish::screen::ReadyFrame ready{};
        ready.slot = static_cast<std::uint8_t>(frameNum - 1U);
        ready.life = life;
        ready.frame = frameNum;
        ready.bytes = kH264Idr64x64.data();
        ready.len = static_cast<std::uint32_t>(kH264Idr64x64.size());
        REQUIRE(link.ready.tryPush(ready));
        decoder.wake();
    }

    const auto decodeDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!sink.hasFrame() && std::chrono::steady_clock::now() < decodeDeadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    REQUIRE(sink.hasFrame());
    CHECK(sink.videoWidth() == 64U);
    CHECK(sink.videoHeight() == 64U);
    CHECK(frameNotifications.load(std::memory_order_relaxed) >= 1);

    scr::PresentedVideoFrame presented{};
    std::uint64_t serial = 0U;
    REQUIRE(sink.takePending(presented, serial));
    if (presented.kind == scr::PresentedVideoFrame::Kind::CpuNv12) {
        REQUIRE(presented.cpu != nullptr);
        CHECK(presented.cpu->width == 64U);
        CHECK(presented.cpu->height == 64U);
        CHECK_FALSE(presented.cpu->isP010);
        CHECK(presented.cpu->yPlane.size() == std::size_t{64U} * 64U);
        CHECK(presented.cpu->uvPlane.size() == std::size_t{64U} * 32U);
    } else {
        CHECK(presented.kind == scr::PresentedVideoFrame::Kind::SharedD3D11);
        CHECK(presented.gpu.width == 64U);
        CHECK(presented.gpu.height == 64U);
    }

    dish::screen::DecodedFrame decoded{};
    CHECK(link.decoded.tryPop(decoded));
    CHECK(decoded.frame >= 1U);

    decoder.stop();
    CHECK_FALSE(sink.hasFrame());
}

TEST_CASE("ScreenVideoDecoder falls back to CPU NV12 when sink disables SharedD3D11",
          "[screen][windows][decoder]") {
    dish::screen::DecoderLink link;
    dish::screen::ViewerCounters counters;
    const dish::screen::StreamClock clock;
    scr::ScreenVideoSink sink;
    sink.setSharedD3D11Allowed(false);
    scr::VideoDecoderLadder ladder;

    scr::ScreenVideoDecoder decoder("h264", link, counters, clock, sink, ladder);
    decoder.start(nullptr, nullptr);

    const auto openDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!counters.decoderRunning.load(std::memory_order_acquire) &&
           !counters.decoderSpent.load(std::memory_order_acquire) &&
           std::chrono::steady_clock::now() < openDeadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    REQUIRE(counters.decoderRunning.load(std::memory_order_acquire));

    const std::uint32_t life = link.life.load(std::memory_order_acquire);
    for (std::uint32_t frameNum = 1U; frameNum <= 2U; ++frameNum) {
        dish::screen::ReadyFrame ready{};
        ready.slot = static_cast<std::uint8_t>(frameNum - 1U);
        ready.life = life;
        ready.frame = frameNum;
        ready.bytes = kH264Idr64x64.data();
        ready.len = static_cast<std::uint32_t>(kH264Idr64x64.size());
        REQUIRE(link.ready.tryPush(ready));
        decoder.wake();
    }

    const auto decodeDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!sink.hasFrame() && std::chrono::steady_clock::now() < decodeDeadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    REQUIRE(sink.hasFrame());

    scr::PresentedVideoFrame presented{};
    std::uint64_t serial = 0U;
    REQUIRE(sink.takePending(presented, serial));
    CHECK(presented.kind == scr::PresentedVideoFrame::Kind::CpuNv12);
    REQUIRE(presented.cpu != nullptr);
    CHECK(presented.cpu->width == 64U);
    CHECK(presented.cpu->height == 64U);

    decoder.stop();
}

TEST_CASE("ScreenVideoDecoder exhausts its ladder cleanly on an unsupported codec",
          "[screen][windows][decoder]") {
    dish::screen::DecoderLink link;
    dish::screen::ViewerCounters counters;
    const dish::screen::StreamClock clock;
    scr::ScreenVideoSink sink;
    scr::VideoDecoderLadder ladder;

    scr::ScreenVideoDecoder decoder("unsupported-codec", link, counters, clock, sink, ladder);
    decoder.start(nullptr, nullptr);

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!counters.decoderSpent.load(std::memory_order_acquire) &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(counters.decoderSpent.load(std::memory_order_acquire));
    CHECK_FALSE(counters.decoderRunning.load(std::memory_order_acquire));
    CHECK(ladder.step >= scr::kVideoDecoderLadderSteps);

    decoder.stop();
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

TEST_CASE("ScreenAudioOutput::shouldStopOnEndpointLoss recovers HDMI switches and stops only "
          "removable headphones on Satellite",
          "[screen][windows][audio]") {
    using Policy = scr::ScreenAudioOutput::EndpointLossPolicy;

    // Satellite policy: removable headphones/headset unplug stops sound (D-91 privacy safety).
    CHECK(
        scr::ScreenAudioOutput::shouldStopOnEndpointLoss(Policy::StopOnRemovableLoss, true, true));

    // Satellite policy: HDMI/DisplayPort/speakers switch or transient format invalidation recovers.
    CHECK_FALSE(
        scr::ScreenAudioOutput::shouldStopOnEndpointLoss(Policy::StopOnRemovableLoss, true, false));
    CHECK_FALSE(
        scr::ScreenAudioOutput::shouldStopOnEndpointLoss(Policy::StopOnRemovableLoss, false, true));
    CHECK_FALSE(scr::ScreenAudioOutput::shouldStopOnEndpointLoss(Policy::StopOnRemovableLoss, false,
                                                                 false));

    // Moonlight policy: always recovers automatically across endpoint switches.
    CHECK_FALSE(
        scr::ScreenAudioOutput::shouldStopOnEndpointLoss(Policy::AlwaysRecover, true, true));
    CHECK_FALSE(
        scr::ScreenAudioOutput::shouldStopOnEndpointLoss(Policy::AlwaysRecover, true, false));
}

TEST_CASE("DESK-EDGE-18 ScreenVideoDecoder frameDuration100ns and DxgiPresenterPolicy",
          "[screen][windows][dxgi][pts]") {
    CHECK(scr::ScreenVideoDecoder::frameDuration100ns(60U) == 166'667LL);
    CHECK(scr::ScreenVideoDecoder::frameDuration100ns(40U) == 250'000LL);
    CHECK(scr::ScreenVideoDecoder::frameDuration100ns(45U) == 222'222LL);
    CHECK(scr::ScreenVideoDecoder::frameDuration100ns(48U) == 208'333LL);
    CHECK(scr::ScreenVideoDecoder::frameDuration100ns(120U) == 83'333LL);

    // Dynamic DXGI wait timeout >= 34 ms on 59.94/60 Hz and never < 34 ms on 240 Hz.
    CHECK(dish::screen::frameWaitTimeoutMs(60.0) >= 34U);
    CHECK(dish::screen::frameWaitTimeoutMs(40.0) >= 50U);
    CHECK(dish::screen::frameWaitTimeoutMs(240.0) >= 34U);

    // VRR-only tearing gate and HDR stream metadata preservation during SDR tone-map.
    CHECK(dish::screen::allowTearingFor("lowest_latency", true));
    CHECK_FALSE(dish::screen::allowTearingFor("lowest_latency", false));
    CHECK_FALSE(dish::screen::allowTearingFor("balanced", true));
    CHECK(dish::screen::shouldPreserveHdrStreamMetadata(true, false));

    // B12: Early timer wakeup before kBackoffMs returns remaining backoff > 0 so timer re-arms.
    dish::screen::FallbackRecoveryBudget budget;
    budget.recordFailure(1000);
    CHECK(budget.shouldAutoRetry());
    CHECK_FALSE(budget.canRetry(1492));
    CHECK(budget.remainingBackoffMs(1492) == 8);
    CHECK(budget.canRetry(1500));
    CHECK(budget.remainingBackoffMs(1500) == 0);
}
