// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Low-latency direct DXGI Flip-Model swapchain presenter for unobstructed Play
// windows on Windows 10/11:
//   - DXGI_SWAP_EFFECT_FLIP_DISCARD, BufferCount = 2
//   - DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT + ALLOW_TEARING
//   - IDXGISwapChain2::SetMaximumFrameLatency(1)
//   - Present(0, DXGI_PRESENT_ALLOW_TEARING) in Lowest Latency mode
//   - Hardware ID3D11VideoProcessorBlt from shared NV12/P010 decoder textures
//     (zero CPU readback, zero Qt scene-graph double queueing)
//   - HDR10 DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 when HDR10 is active
//
// Also exposes a helper to clamp Qt's own D3D11 swapchain/device maximum frame
// latency to 1 when Qt Quick renders overlays (Command Overlay / Telemetry HUD).

#pragma once

#include "source/screen/ScreenVideoFrame.h"

#include <atomic>
#include <cstdint>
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
    DirectDxgiPresenter();
    ~DirectDxgiPresenter();

    DirectDxgiPresenter(const DirectDxgiPresenter&) = delete;
    DirectDxgiPresenter& operator=(const DirectDxgiPresenter&) = delete;

    // Attaches/detaches the child DXGI presentation HWND to `parentHwnd`.
    bool attach(void* parentHwnd);
    void detach() noexcept;

    // Controls child HWND visibility (hidden whenever Qt Quick overlays are open
    // or when falling back to QRhi CPU/software decode).
    void setActive(bool active) noexcept;
    bool isActive() const noexcept { return active_.load(std::memory_order_acquire); }
    bool isTearingSupported() const noexcept {
        return tearingSupported_.load(std::memory_order_acquire);
    }

    // Updates child HWND bounds in parent client physical pixels.
    void setBounds(int x, int y, int width, int height) noexcept;
    void setFramePacing(FramePacingMode mode) noexcept {
        pacingMode_.store(mode, std::memory_order_release);
    }

    // Presents a shared D3D11 NV12/P010 video surface directly onto the flip
    // swapchain. Returns true if presented directly; returns false if the caller
    // should fall back to QRhi Nv12MaterialShader.
    bool presentSharedFrame(const source::screen::SharedVideoSurface& surface,
                            bool displayHdrActive) noexcept;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::atomic<bool> active_{false};
    std::atomic<bool> tearingSupported_{false};
    std::atomic<FramePacingMode> pacingMode_{FramePacingMode::Auto};
};

} // namespace dish::qml
