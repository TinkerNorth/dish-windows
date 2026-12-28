// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Shared decoded-video surface envelope and lock-free triple-buffered latest-
// frame mailbox connecting ScreenVideoDecoder (in dish_core, Qt Quick-free) to
// ScreenVideoItem (in the Dish executable, Qt Quick / QRhi / D3D11).
// Zero mutexes and zero heap allocations on publish() / takePending().

#pragma once

#include "core/screen/HdrColorMath.h"
#include "core/thread/GraceEpoch.h"
#include "core/thread/Seqlock.h"
#include "core/thread/TrackedMutex.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace dish::source::screen {

// Ref-counted owner for an OS shared handle (Win32 DXGI shared NT HANDLE on
// Windows) shared between the decoder ring slot and every in-flight
// PresentedVideoFrame so the kernel handle cannot be closed or recycled while
// Qt's render thread is opening it.
struct SharedHandleOwner {
    using CloseFn = void (*)(void*) noexcept;

    void* handle = nullptr;
    CloseFn closeFn = nullptr;

    SharedHandleOwner() noexcept = default;
    SharedHandleOwner(void* rawHandle, CloseFn closer) noexcept
        : handle(rawHandle), closeFn(closer) {}
    ~SharedHandleOwner() {
        if (handle != nullptr && closeFn != nullptr) { closeFn(handle); }
    }

    SharedHandleOwner(const SharedHandleOwner&) = delete;
    SharedHandleOwner& operator=(const SharedHandleOwner&) = delete;
};

// Reference to a decoded GPU NV12 or P010 ID3D11Texture2D ring slot opened
// across devices via DXGI shared NT handle + IDXGIKeyedMutex (key 0 = decoder
// owns, key 1 = renderer owns).
struct SharedVideoSurface {
    // Ref-counted owner of the Win32 HANDLE returned by
    // IDXGIResource1::CreateSharedHandle; keeps the handle alive across ring
    // recreation or decoder teardown until every in-flight frame releases it.
    std::shared_ptr<const SharedHandleOwner> sharedHandle;
    // Monotonic identifier per created ring slot so the renderer caches its
    // OpenSharedResource1 texture + QRhiTexture wrappers instead of reopening
    // on every frame.
    std::uint64_t surfaceId = 0U;
    // Generation incremented whenever the ring is recreated (resolution/format
    // change or decoder restart) so the renderer evicts stale cached handles.
    std::uint64_t generation = 0U;
    std::uint32_t width = 0U;
    std::uint32_t height = 0U;
    bool isP010 = false;
    bool isHdr10 = false;
    bool isFullRange = false;

    void* sharedNtHandle() const noexcept {
        return sharedHandle != nullptr ? sharedHandle->handle : nullptr;
    }
};

// Tightly packed NV12 (8-bit Y + interleaved UV) or P010 (16-bit LE top-10-bit
// Y + interleaved UV) CPU frame for Media Foundation software decode, WARP, or
// non-D3D11 Qt RHI backends.
struct CpuVideoFrame {
    std::uint32_t width = 0U;
    std::uint32_t height = 0U;
    // Row stride in bytes (tightly packed: width for NV12 Y, width*2 for P010 Y,
    // same byte count for interleaved UV).
    std::uint32_t yStride = 0U;
    std::uint32_t uvStride = 0U;
    bool isP010 = false;
    bool isHdr10 = false;
    bool isFullRange = false;
    std::vector<std::uint8_t> yPlane;
    std::vector<std::uint8_t> uvPlane;
};

struct PresentedVideoFrame {
    enum class Kind : std::uint8_t {
        Empty,
        SharedD3D11,
        CpuNv12,
    };

    Kind kind = Kind::Empty;
    std::uint32_t frameNumber = 0U;
    std::uint64_t presentedUs = 0U;
    SharedVideoSurface gpu{};
    std::shared_ptr<const CpuVideoFrame> cpu;

    bool isHdr10() const noexcept {
        if (kind == Kind::SharedD3D11) { return gpu.isHdr10; }
        if (kind == Kind::CpuNv12 && cpu != nullptr) { return cpu->isHdr10; }
        return false;
    }

    bool isFullRange() const noexcept {
        if (kind == Kind::SharedD3D11) { return gpu.isFullRange; }
        if (kind == Kind::CpuNv12 && cpu != nullptr) { return cpu->isFullRange; }
        return false;
    }
};

// Lock-free triple-buffered latest-frame mailbox: the single producer
// (MediaDecode while streaming, or GUI after decoder teardown) overwrites any
// unrendered slot outside of any lock, and the single consumer (Qt render
// thread in updatePaintNode) atomically claims the newest slot with a single
// exchange. Callback registration uses GraceEpoch<1> so notifyFrameReady() is
// completely lock-free and zero-allocation.
class ScreenVideoSink {
  public:
    using FrameReadyCallback = std::function<void()>;

    ScreenVideoSink() = default;
    ~ScreenVideoSink() { setFrameReadyCallback({}); }

    ScreenVideoSink(const ScreenVideoSink&) = delete;
    ScreenVideoSink& operator=(const ScreenVideoSink&) = delete;

    // Cold path (GUI thread on ScreenVideoItem attach/detach).
    void setFrameReadyCallback(FrameReadyCallback callback) {
        const CallbackNode* const next = callback ? new CallbackNode{std::move(callback)} : nullptr;
        const CallbackNode* prev = nullptr;
        {
            const std::lock_guard<dish::thread::TrackedMutex> lock(callbackWriteMtx_);
            prev = callback_.exchange(next, std::memory_order_acq_rel);
        }
        if (prev != nullptr) {
            callbackEpoch_.waitQuiescent();
            delete prev;
        }
    }

    // Publishes the newest decoded frame. Returns true if an earlier unshown
    // frame was replaced. Lock-free and zero-allocation; clears the recycled
    // slot immediately outside any lock so pooled CpuVideoFrames return to
    // use_count == 1 right away.
    bool publish(PresentedVideoFrame frame) noexcept {
        const std::uint64_t stampUs = frame.presentedUs;
        const bool hasPic = frame.kind != PresentedVideoFrame::Kind::Empty;
        const bool hdr = frame.isHdr10();
        std::uint32_t w = 0U;
        std::uint32_t h = 0U;
        if (frame.kind == PresentedVideoFrame::Kind::SharedD3D11) {
            w = frame.gpu.width;
            h = frame.gpu.height;
        } else if (frame.kind == PresentedVideoFrame::Kind::CpuNv12 && frame.cpu != nullptr) {
            w = frame.cpu->width;
            h = frame.cpu->height;
        }

        const bool replaced = publishSlot(std::move(frame));
        if (hasPic) {
            hasFrame_.store(true, std::memory_order_release);
            lastFrameUs_.store(stampUs, std::memory_order_release);
            width_.store(w, std::memory_order_release);
            height_.store(h, std::memory_order_release);
            hdr10_.store(hdr, std::memory_order_release);
        }
        notifyFrameReady();
        return replaced;
    }

    // Takes the newest unpublished frame if one is waiting. Returns true when a
    // new frame was written into `out`. Lock-free and zero-allocation.
    bool takePending(PresentedVideoFrame& out, std::uint64_t& serialOut) noexcept {
        if ((sharedSlot_.load(std::memory_order_acquire) & kPendingBit) == 0U) { return false; }
        const std::uint8_t prev =
            sharedSlot_.exchange(static_cast<std::uint8_t>(readIdx_), std::memory_order_acq_rel);
        readIdx_ = static_cast<std::size_t>(prev & kIndexMask);
        if ((prev & kPendingBit) == 0U) { return false; }
        Slot& taken = slots_[readIdx_];
        out = std::move(taken.frame);
        serialOut = taken.serial;
        return true;
    }

    // Wait-free pending check paired with ScreenVideoWakeGate's Dekker barrier.
    bool hasPending() const noexcept {
        return (sharedSlot_.load(std::memory_order_seq_cst) & kPendingBit) != 0U;
    }

    // Clears the displayed picture (e.g. when the stream stops or the surface
    // detaches) and wakes the renderer to repaint solid pictureGround.
    void clear() noexcept {
        static_cast<void>(publishSlot(PresentedVideoFrame{}));
        hasFrame_.store(false, std::memory_order_release);
        lastFrameUs_.store(0U, std::memory_order_release);
        width_.store(0U, std::memory_order_release);
        height_.store(0U, std::memory_order_release);
        hdr10_.store(false, std::memory_order_release);
        setHdrMetadata(dish::screen::Hdr10MasteringMetadata{});
        notifyFrameReady();
    }

    bool hasFrame() const noexcept { return hasFrame_.load(std::memory_order_acquire); }
    std::uint64_t lastFrameUs() const noexcept {
        return lastFrameUs_.load(std::memory_order_acquire);
    }
    std::uint32_t videoWidth() const noexcept { return width_.load(std::memory_order_acquire); }
    std::uint32_t videoHeight() const noexcept { return height_.load(std::memory_order_acquire); }
    bool isHdr10() const noexcept { return hdr10_.load(std::memory_order_acquire); }

    // Feedback from the Qt Quick renderer to ScreenVideoDecoder: flipped to
    // false when Qt RHI is not Direct3D11 or OpenSharedResource1 fails (e.g.
    // cross-adapter mismatch) so the decoder switches to CPU NV12/P010 upload.
    void setSharedD3D11Allowed(bool allowed) noexcept {
        sharedD3D11Allowed_.store(allowed, std::memory_order_release);
    }
    bool sharedD3D11Allowed() const noexcept {
        return sharedD3D11Allowed_.load(std::memory_order_acquire);
    }
    std::uint64_t callbackErrors() const noexcept {
        return callbackErrors_.load(std::memory_order_relaxed);
    }

    // Lock-free hardware cursor overlay snapshot published from MediaReceive /
    // ScreenViewer (Protocol 6/7 0x07 CURSOR + CURSOR_FLAG_STANDARD_SHAPE).
    struct CursorOverlaySnapshot {
        bool visible = false;
        std::int16_t x = 0;
        std::int16_t y = 0;
        std::uint16_t shapeGen = 0U;
        bool isStandardShape = false;
        std::uint8_t standardShapeId = 0U;
        std::uint8_t hotspotX = 0U;
        std::uint8_t hotspotY = 0U;
    };

    void updateCursor(const CursorOverlaySnapshot& cursor) noexcept {
        cursorSeq_.beginWrite();
        cursorWords_.store(cursor);
        cursorSeq_.endWrite();
        notifyFrameReady();
    }

    bool tryReadCursorSnapshot(CursorOverlaySnapshot& out, std::uint32_t& epochOut) const noexcept {
        CursorOverlaySnapshot snap{};
        std::uint32_t gen = 0U;
        for (int attempt = 0; attempt < 8; ++attempt) {
            if (cursorSeq_.readWithGeneration([&] { snap = cursorWords_.load(); }, gen)) {
                out = snap;
                epochOut = gen;
                return true;
            }
        }
        return false;
    }

    CursorOverlaySnapshot cursorSnapshot() const noexcept {
        CursorOverlaySnapshot snap{};
        std::uint32_t unusedEpoch = 0U;
        if (tryReadCursorSnapshot(snap, unusedEpoch)) { return snap; }
        return {};
    }

    std::uint32_t cursorEpoch() const noexcept { return cursorSeq_.generation(); }

    // Lock-free HDR10 static mastering metadata mailbox (from Moonlight 0x010E
    // HDR_MODE or Satellite stream descriptor) consumed by DirectDxgiPresenter
    // for IDXGISwapChain4::SetHDRMetaData without locks or heap allocations.
    void setHdrMetadata(const dish::screen::Hdr10MasteringMetadata& meta) noexcept {
        hdrMetaSeq_.beginWrite();
        hdrMetaWords_.store(meta);
        hdrMetaSeq_.endWrite();
    }

    bool tryReadHdrMetadata(dish::screen::Hdr10MasteringMetadata& out,
                            std::uint64_t& epochOut) const noexcept {
        dish::screen::Hdr10MasteringMetadata snap{};
        std::uint32_t gen = 0U;
        for (int attempt = 0; attempt < 8; ++attempt) {
            if (hdrMetaSeq_.readWithGeneration([&] { snap = hdrMetaWords_.load(); }, gen)) {
                out = snap;
                epochOut = static_cast<std::uint64_t>(gen);
                return true;
            }
        }
        return false;
    }

    dish::screen::Hdr10MasteringMetadata hdrMetadata() const noexcept {
        dish::screen::Hdr10MasteringMetadata snap{};
        std::uint64_t unusedEpoch = 0ULL;
        if (tryReadHdrMetadata(snap, unusedEpoch)) { return snap; }
        return {};
    }

    std::uint32_t hdrMetadataEpoch() const noexcept { return hdrMetaSeq_.generation(); }

  private:
    static constexpr std::uint8_t kIndexMask = 0x03U;
    static constexpr std::uint8_t kPendingBit = 0x80U;

    struct Slot {
        PresentedVideoFrame frame{};
        std::uint64_t serial = 0U;
    };

    struct CallbackNode {
        FrameReadyCallback fn;
    };

    bool publishSlot(PresentedVideoFrame frame) noexcept {
        Slot& slot = slots_[writeIdx_];
        slot.frame = std::move(frame);
        slot.serial = nextSerial_.fetch_add(1U, std::memory_order_relaxed) + 1U;
        const std::uint8_t prev = sharedSlot_.exchange(
            static_cast<std::uint8_t>(writeIdx_ | kPendingBit), std::memory_order_seq_cst);
        writeIdx_ = static_cast<std::size_t>(prev & kIndexMask);
        // Drop any recycled handle/CPU frame immediately on the producer outside
        // any lock so pooled CpuVideoFrames return to use_count == 1 right away.
        slots_[writeIdx_].frame = PresentedVideoFrame{};
        return (prev & kPendingBit) != 0U;
    }

    void notifyFrameReady() noexcept {
        const dish::thread::GraceGuard<dish::thread::GraceEpoch<1>> guard(callbackEpoch_, 0U);
        const CallbackNode* const node = callback_.load(std::memory_order_acquire);
        if (node != nullptr && node->fn) {
            try {
                node->fn();
            } catch (...) {
                // Notification callbacks must never throw across MediaDecode.
                callbackErrors_.fetch_add(1U, std::memory_order_relaxed);
            }
        }
    }

    // Disjoint triple-buffer indices: {writeIdx_, sharedSlot_ & 3, readIdx_} == {0, 1, 2}.
    std::array<Slot, 3> slots_{};
    std::size_t writeIdx_ = 0U;
    std::size_t readIdx_ = 2U;
    std::atomic<std::uint8_t> sharedSlot_{1U};
    std::atomic<std::uint64_t> nextSerial_{0U};

    dish::thread::TrackedMutex callbackWriteMtx_{"screen.sink.callback"};
    dish::thread::GraceEpoch<1> callbackEpoch_;
    std::atomic<const CallbackNode*> callback_{nullptr};

    std::atomic<bool> hasFrame_{false};
    std::atomic<std::uint64_t> lastFrameUs_{0U};
    std::atomic<std::uint32_t> width_{0U};
    std::atomic<std::uint32_t> height_{0U};
    std::atomic<bool> hdr10_{false};
    std::atomic<bool> sharedD3D11Allowed_{true};
    std::atomic<std::uint64_t> callbackErrors_{0U};
    dish::thread::Seqlock cursorSeq_;
    dish::thread::AtomicWords<CursorOverlaySnapshot> cursorWords_;
    dish::thread::Seqlock hdrMetaSeq_;
    dish::thread::AtomicWords<dish::screen::Hdr10MasteringMetadata> hdrMetaWords_;
};

// Lock-free Dekker wake gate between MediaDecode (producer) and Qt's vsync
// render loop (consumer). While idle, `armed_` is true so the first decoded
// frame triggers a single cross-thread GUI wake. Once streaming, Qt's
// frameSwapped loop polls `ScreenVideoSink::hasPending()` on every vsync and
// keeps `armed_` false so MediaDecode performs zero QMetaObject::invokeMethod /
// postEvent mutex acquisitions or QMetaCallEvent allocations in steady state.
// After `kIdleFramesBeforeDisarm` consecutive vsyncs without a new frame (or
// when hidden/detached), the consumer re-arms with a seq_cst Dekker check so
// no concurrently published frame can be stranded.
class ScreenVideoWakeGate {
  public:
    static constexpr int kIdleFramesBeforeDisarm = 8;

    bool consumeWakeOnProduce() noexcept {
        std::atomic_thread_fence(std::memory_order_seq_cst);
        return armed_.exchange(false, std::memory_order_seq_cst);
    }

    template <typename HasPendingFn>
    bool onVsyncTick(bool streamingVisible, HasPendingFn&& hasPending) noexcept {
        if (!streamingVisible) {
            idleTicks_ = 0;
            armed_.store(true, std::memory_order_seq_cst);
            return false;
        }
        if (hasPending()) {
            idleTicks_ = 0;
            return true;
        }
        if (++idleTicks_ < kIdleFramesBeforeDisarm) { return true; }
        idleTicks_ = 0;
        armed_.store(true, std::memory_order_seq_cst);
        return hasPending() && armed_.exchange(false, std::memory_order_seq_cst);
    }

    void resetArmed(bool armed = true) noexcept {
        idleTicks_ = 0;
        armed_.store(armed, std::memory_order_seq_cst);
    }

    bool isArmed() const noexcept { return armed_.load(std::memory_order_seq_cst); }

  private:
    std::atomic<bool> armed_{true};
    int idleTicks_ = 0;
};

} // namespace dish::source::screen
