// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Low-latency direct DXGI Flip-Model swapchain presenter for unobstructed Play
// windows on Windows 10/11:
//   - Dedicated MMCSS "Games" present thread owning all D3D11/DXGI resources
//     (woken directly by ScreenVideoSink::publish() via WorkerWake, bypassing
//     Qt's VSync/render/GUI threads completely)
//   - DXGI_SWAP_EFFECT_FLIP_DISCARD, BufferCount = 2
//   - DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT + ALLOW_TEARING
//   - IDXGISwapChain2::SetMaximumFrameLatency(1)
//   - Present(0, DXGI_PRESENT_ALLOW_TEARING) in Auto / Lowest Latency mode
//   - Hardware ID3D11VideoProcessorBlt from shared NV12/P010 decoder textures
//     with cached per-backbuffer output views (zero per-frame COM allocs) and
//     explicit ID3D11VideoContext1 HDR10/SDR color-space configuration
//   - Automatic device-lost recovery and zero-occlusion fallback to QRhi on
//     CpuNv12 / software decode frames
//
// Zero raw mutexes or condition variables; coordinates strictly with atomics
// and dish::thread::WorkerWake.

#pragma once

#include "source/screen/ScreenVideoFrame.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>

class QQuickWindow;

namespace dish::qml {

enum class FramePacingMode : std::uint8_t {
    Auto = 0U,
    LowestLatency = 1U,
    Balanced = 2U,
    Smooth = 3U,
};

// Configures Qt's underlying D3D11 device (IDXGIDevice1::SetMaximumFrameLatency(1))
// and swapchain latency hints on the Play window so overlay rendering also stays
// at 1 frame of presentation queue depth. Safe no-op on non-D3D11 backends.
bool configureQtD3D11LowLatency(QQuickWindow* window) noexcept;

class DirectDxgiPresenter {
  public:
    using MetadataCallback =
        std::function<void(bool hasFrame, int width, int height, bool zeroCopy, bool hdr10)>;
    using FallbackCallback = std::function<void()>;
    using CursorChangedCallback = std::function<void()>;

    DirectDxgiPresenter();
    ~DirectDxgiPresenter();

    DirectDxgiPresenter(const DirectDxgiPresenter&) = delete;
    DirectDxgiPresenter& operator=(const DirectDxgiPresenter&) = delete;

    // Cold path (set once before attach): callbacks posted when video metadata
    // changes, when a non-shared/failing frame falls back to QRhi, or when
    // hardware cursor metadata changes on ScreenVideoSink while Direct DXGI owns
    // presentation.
    void setCallbacks(MetadataCallback onMetadata, FallbackCallback onFallback,
                      CursorChangedCallback onCursorChanged = {});

    // Mirrors the active remote hardware cursor onto the Direct DXGI child HWND.
    void setCursorShape(bool visible, int standardShapeId) noexcept;

    // Cold path (GUI thread): binds the ScreenVideoSink consumed by the
    // dedicated present thread while direct presentation is active.
    void setSink(source::screen::ScreenVideoSink* sink) noexcept;

    // Attaches/detaches the child DXGI presentation HWND to `parentHwnd` and
    // starts/stops the dedicated MMCSS present thread.
    bool attach(void* parentHwnd);
    void detach();

    // Enables or pauses direct presentation on the dedicated present thread.
    // Pausing synchronously hides the child HWND and waits for any in-progress
    // sink consumer tick to exit so QRhi can safely resume consuming the sink.
    void setActive(bool active) noexcept;
    bool isActive() const noexcept { return active_.load(std::memory_order_acquire); }
    bool isTearingSupported() const noexcept {
        return tearingSupported_.load(std::memory_order_acquire);
    }

    // Updates child HWND bounds in parent client physical pixels.
    void setBounds(int x, int y, int width, int height) noexcept;
    void setDisplayHdrActive(bool active) noexcept {
        displayHdrActive_.store(active, std::memory_order_release);
    }
    void setFramePacing(FramePacingMode mode) noexcept {
        pacingMode_.store(mode, std::memory_order_release);
    }
    void setDisplayRefreshHz(double refreshHz) noexcept {
        displayRefreshHz_.store(refreshHz > 0.0 ? refreshHz : 60.0, std::memory_order_release);
    }

    // Hot path (MediaDecode thread via ScreenVideoSink::publish): wakes the
    // dedicated present thread directly with zero locks and zero allocations.
    void notifyFrameAvailable() noexcept;

    // Consumes a fallback frame (e.g. CpuNv12) handed off by the present thread
    // before disengaging so QRhi renders it without losing a single frame.
    bool takeFallbackFrame(source::screen::PresentedVideoFrame& out,
                           std::uint64_t& serialOut) noexcept;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::atomic<bool> active_{false};
    std::atomic<bool> tearingSupported_{false};
    std::atomic<bool> displayHdrActive_{false};
    std::atomic<FramePacingMode> pacingMode_{FramePacingMode::Auto};
    std::atomic<double> displayRefreshHz_{60.0};
};

} // namespace dish::qml
