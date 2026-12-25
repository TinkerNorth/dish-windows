// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Shared decoded-video surface envelope and thread-safe latest-frame mailbox
// connecting ScreenVideoDecoder (in dish_core, Qt Quick-free) to
// ScreenVideoItem (in the Dish executable, Qt Quick / QRhi / D3D11).

#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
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
};

// Latest-frame mailbox: the decoder overwrites any unrendered frame so latency
// never queues up, and the renderer atomically grabs the newest frame during
// QQuickItem::updatePaintNode.
class ScreenVideoSink {
  public:
    using FrameReadyCallback = std::function<void()>;

    ScreenVideoSink() = default;
    ~ScreenVideoSink() = default;
    ScreenVideoSink(const ScreenVideoSink&) = delete;
    ScreenVideoSink& operator=(const ScreenVideoSink&) = delete;

    void setFrameReadyCallback(FrameReadyCallback callback) {
        const std::lock_guard<std::mutex> lock(callbackMtx_);
        onFrameReady_ = std::move(callback);
    }

    // Publishes the newest decoded frame. Returns true if an earlier unshown
    // frame was replaced.
    bool publish(PresentedVideoFrame frame) {
        bool replaced = false;
        const std::uint64_t stampUs = frame.presentedUs;
        const bool hasPic = frame.kind != PresentedVideoFrame::Kind::Empty;
        std::uint32_t w = 0U;
        std::uint32_t h = 0U;
        if (frame.kind == PresentedVideoFrame::Kind::SharedD3D11) {
            w = frame.gpu.width;
            h = frame.gpu.height;
        } else if (frame.kind == PresentedVideoFrame::Kind::CpuNv12 && frame.cpu != nullptr) {
            w = frame.cpu->width;
            h = frame.cpu->height;
        }
        {
            const std::lock_guard<std::mutex> lock(frameMtx_);
            replaced = pending_;
            latest_ = std::move(frame);
            pending_ = true;
            ++serial_;
        }
        if (hasPic) {
            hasFrame_.store(true, std::memory_order_release);
            lastFrameUs_.store(stampUs, std::memory_order_release);
            width_.store(w, std::memory_order_release);
            height_.store(h, std::memory_order_release);
        }
        notifyFrameReady();
        return replaced;
    }

    // Takes the newest unpublished frame if one is waiting. Returns true when a
    // new frame was written into `out`.
    bool takePending(PresentedVideoFrame& out, std::uint64_t& serialOut) {
        const std::lock_guard<std::mutex> lock(frameMtx_);
        if (!pending_) { return false; }
        out = std::move(latest_);
        pending_ = false;
        serialOut = serial_;
        return true;
    }

    // Clears the displayed picture (e.g. when the stream stops or the surface
    // detaches) and wakes the renderer to repaint solid pictureGround.
    void clear() {
        {
            const std::lock_guard<std::mutex> lock(frameMtx_);
            latest_ = PresentedVideoFrame{};
            pending_ = true;
            ++serial_;
        }
        hasFrame_.store(false, std::memory_order_release);
        lastFrameUs_.store(0U, std::memory_order_release);
        width_.store(0U, std::memory_order_release);
        height_.store(0U, std::memory_order_release);
        notifyFrameReady();
    }

    bool hasFrame() const noexcept { return hasFrame_.load(std::memory_order_acquire); }
    std::uint64_t lastFrameUs() const noexcept {
        return lastFrameUs_.load(std::memory_order_acquire);
    }
    std::uint32_t videoWidth() const noexcept { return width_.load(std::memory_order_acquire); }
    std::uint32_t videoHeight() const noexcept { return height_.load(std::memory_order_acquire); }

    // Feedback from the Qt Quick renderer to ScreenVideoDecoder: flipped to
    // false when Qt RHI is not Direct3D11 or OpenSharedResource1 fails (e.g.
    // cross-adapter mismatch) so the decoder switches to CPU NV12/P010 upload.
    void setSharedD3D11Allowed(bool allowed) noexcept {
        sharedD3D11Allowed_.store(allowed, std::memory_order_release);
    }
    bool sharedD3D11Allowed() const noexcept {
        return sharedD3D11Allowed_.load(std::memory_order_acquire);
    }

  private:
    void notifyFrameReady() {
        FrameReadyCallback cb;
        {
            const std::lock_guard<std::mutex> lock(callbackMtx_);
            cb = onFrameReady_;
        }
        if (cb) { cb(); }
    }

    std::mutex frameMtx_;
    PresentedVideoFrame latest_{};
    bool pending_ = false;
    std::uint64_t serial_ = 0U;

    std::mutex callbackMtx_;
    FrameReadyCallback onFrameReady_;

    std::atomic<bool> hasFrame_{false};
    std::atomic<std::uint64_t> lastFrameUs_{0U};
    std::atomic<std::uint32_t> width_{0U};
    std::atomic<std::uint32_t> height_{0U};
    std::atomic<bool> sharedD3D11Allowed_{true};
};

} // namespace dish::source::screen
