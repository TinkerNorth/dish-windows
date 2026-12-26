// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Shared decoded-video surface envelope and lock-free triple-buffered latest-
// frame mailbox connecting ScreenVideoDecoder (in dish_core, Qt Quick-free) to
// ScreenVideoItem (in the Dish executable, Qt Quick / QRhi / D3D11).
// Zero mutexes and zero heap allocations on publish() / takePending().

#pragma once

#include "core/thread/GraceEpoch.h"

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

    void setFrameReadyCallback(FrameReadyCallback callback) {
        const CallbackNode* const next = callback ? new CallbackNode{std::move(callback)} : nullptr;
        const CallbackNode* const prev = callback_.exchange(next, std::memory_order_acq_rel);
        if (prev != nullptr) {
            callbackEpoch_.waitQuiescent();
            delete prev;
        }
    }

    // Publishes the newest decoded frame. Returns true if an earlier unshown
    // frame was replaced. Lock-free and zero-allocation.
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

        Slot& target = slots_[writeIdx_];
        target.frame = std::move(frame);
        target.serial = ++writeSerial_;

        const std::uint32_t packed = (static_cast<std::uint32_t>(writeIdx_) << 1U) | 1U;
        const std::uint32_t prev = mailbox_.exchange(packed, std::memory_order_acq_rel);
        writeIdx_ = static_cast<std::size_t>((prev >> 1U) & 3U);
        const bool replaced = (prev & 1U) != 0U;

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
        if ((mailbox_.load(std::memory_order_acquire) & 1U) == 0U) { return false; }
        const std::uint32_t packed = static_cast<std::uint32_t>(readIdx_) << 1U;
        const std::uint32_t prev = mailbox_.exchange(packed, std::memory_order_acq_rel);
        readIdx_ = static_cast<std::size_t>((prev >> 1U) & 3U);
        Slot& taken = slots_[readIdx_];
        out = std::move(taken.frame);
        serialOut = taken.serial;
        return true;
    }

    // Clears the displayed picture (e.g. when the stream stops or the surface
    // detaches) and wakes the renderer to repaint solid pictureGround.
    void clear() noexcept {
        Slot& target = slots_[writeIdx_];
        target.frame = PresentedVideoFrame{};
        target.serial = ++writeSerial_;

        const std::uint32_t packed = (static_cast<std::uint32_t>(writeIdx_) << 1U) | 1U;
        const std::uint32_t prev = mailbox_.exchange(packed, std::memory_order_acq_rel);
        writeIdx_ = static_cast<std::size_t>((prev >> 1U) & 3U);

        hasFrame_.store(false, std::memory_order_release);
        lastFrameUs_.store(0U, std::memory_order_release);
        width_.store(0U, std::memory_order_release);
        height_.store(0U, std::memory_order_release);
        hdr10_.store(false, std::memory_order_release);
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

  private:
    struct Slot {
        PresentedVideoFrame frame{};
        std::uint64_t serial = 0U;
    };

    struct CallbackNode {
        FrameReadyCallback fn;
    };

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

    std::array<Slot, 3> slots_{};
    std::size_t writeIdx_ = 0U;
    std::size_t readIdx_ = 1U;
    // Initial state: mailbox owns slot 2, hasNew = 0.
    std::atomic<std::uint32_t> mailbox_{2U << 1U};
    std::uint64_t writeSerial_ = 0U;

    dish::thread::GraceEpoch<1> callbackEpoch_;
    std::atomic<const CallbackNode*> callback_{nullptr};

    std::atomic<bool> hasFrame_{false};
    std::atomic<std::uint64_t> lastFrameUs_{0U};
    std::atomic<std::uint32_t> width_{0U};
    std::atomic<std::uint32_t> height_{0U};
    std::atomic<bool> hdr10_{false};
    std::atomic<bool> sharedD3D11Allowed_{true};
    std::atomic<std::uint64_t> callbackErrors_{0U};
};

} // namespace dish::source::screen
