// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Native Windows Media Foundation (IMFTransform + IMFDXGIDeviceManager) video
// decoder for Protocol 6 screen streaming on Windows. Zero third-party decoder
// dependencies; mfplat.dll and d3d11.dll are loaded dynamically from System32.
//
// Runtime-probed priority ladder per codec (HEVC / H.264):
//   0. MediaFoundationD3D11 (dedicated multithread-protected ID3D11Device +
//      IMFDXGIDeviceManager, zero-copy 3-slot shared DXGI NT-handle +
//      IDXGIKeyedMutex NV12/P010 texture ring across NVIDIA/AMD/Intel/Qualcomm)
//   1. MediaFoundationSoftware (CPU NV12/P010 fallback, e.g. inbox
//      CLSID_CMSH264DecoderMFT on headless/WARP or legacy GPU drivers)

#pragma once

#include "Models/Models.h"
#include "core/screen/StreamClock.h"
#include "core/screen/ViewerLink.h"
#include "core/thread/WorkerWake.h"
#include "source/screen/ScreenVideoFrame.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace dish::source::screen {

enum class VideoDecoderBackend : std::uint8_t {
    MediaFoundationD3D11 = 0U,
    MediaFoundationSoftware = 1U,
};

inline constexpr std::uint32_t kVideoDecoderLadderSteps = 2U;

constexpr const char* videoDecoderBackendName(VideoDecoderBackend backend) noexcept {
    switch (backend) {
    case VideoDecoderBackend::MediaFoundationD3D11:
        return "mf-d3d11";
    case VideoDecoderBackend::MediaFoundationSoftware:
        return "mf-software";
    }
    return "mf-software";
}

// Persistent ladder state across stream replacements within one viewing so a
// backend that stalled or produced no picture is not retried on the next offer.
struct VideoDecoderLadder {
    std::uint32_t step = 0U;
    std::uint32_t shortRuns = 0U;
};

// The backend Media Foundation opened for each codec on this PC, nothing where
// it opened none, and whether the hardware one also takes 10-bit (Main10, P010
// surfaces).
struct OpenedVideoDecoders {
    std::optional<VideoDecoderBackend> av1;
    std::optional<VideoDecoderBackend> hevc;
    std::optional<VideoDecoderBackend> h264;
    bool av1Main10 = false;
    bool hevcMain10 = false;
};

// Runtime probe: attempts to open each decoder down the D3D11 hardware ->
// software ladder.
OpenedVideoDecoders probeVideoDecoders() noexcept;

// `viewer.video[]` for those decoders, the most efficient codec first.
std::vector<models::ViewerVideoDto> viewerVideoCapabilities(const OpenedVideoDecoders& opened);

// Output display HDR10 status queried via DXGI IDXGIOutput6::GetDesc1
// (DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020).
struct DisplayHdrCapabilities {
    bool hdrActive = false;
    int maxLuminanceNits = 0;
};

// Queries Windows HDR output state for the monitor containing `hwnd` (or the
// primary monitor when `hwnd == nullptr`). Loads dxgi.dll from System32.
DisplayHdrCapabilities probeDisplayHdr10(void* hwnd = nullptr) noexcept;

// Dedicated decode thread (ThreadRole::MediaDecode) feeding completed Annex-B
// frames from DecoderLink, driving dish::screen::DecoderLoad (M6 BEHIND, M7
// decode10us, 2 s stall recovery + ladder step-down), and publishing decoded
// frames to ScreenVideoSink.
class ScreenVideoDecoder {
  public:
    ScreenVideoDecoder(std::string codec, dish::screen::DecoderLink& link,
                       dish::screen::ViewerCounters& counters,
                       const dish::screen::StreamClock& clock, ScreenVideoSink& sink,
                       VideoDecoderLadder& ladder, bool initialHdr10 = false);
    ~ScreenVideoDecoder();

    ScreenVideoDecoder(const ScreenVideoDecoder&) = delete;
    ScreenVideoDecoder& operator=(const ScreenVideoDecoder&) = delete;

    // Cached fast probes: true only when Windows Media Foundation can open and
    // configure the corresponding hardware/software decoder MFT on this PC.
    static bool supportsHevc() noexcept;
    static bool supportsHevcMain10() noexcept;
    static bool supportsAv1() noexcept;
    static bool supportsAv1Main10() noexcept;
    static bool supportsYuv444() noexcept;

    void start(void* laneContext, void (*laneHasNews)(void* laneContext));
    void stop();
    void wake() noexcept {
        if (wake_ != nullptr) { wake_->notify(); }
    }

    // Lock-free out-of-band HDR10 mode hint (e.g. Moonlight 0x010E HDR_MODE
    // packet). Immediately updates decoder HDR10/SDR tagging so mid-stream
    // HDR10 -> SDR transitions revert cleanly without waiting for reconnect.
    // Pure Media Foundation 100 ns frame duration derived from negotiated FPS
    // (DESK-EDGE-18: e.g. 166667 @ 60 Hz, 250000 @ 40 Hz, 208333 @ 48 Hz).
    static constexpr std::int64_t frameDuration100ns(std::uint32_t fps) noexcept {
        const std::uint32_t clamped = fps < 24U ? 24U : (fps > 360U ? 360U : fps);
        return (10'000'000LL + static_cast<std::int64_t>(clamped / 2U)) /
               static_cast<std::int64_t>(clamped);
    }

    void setTargetFps(std::uint32_t fps) noexcept {
        if (fps > 0U) { targetFps_.store(fps, std::memory_order_release); }
    }
    std::uint32_t targetFps() const noexcept { return targetFps_.load(std::memory_order_acquire); }

    void setHostHdr10(bool hdr10) noexcept {
        hostHdr10Override_.store(hdr10 ? 1 : 0, std::memory_order_release);
        wake();
    }

    VideoDecoderBackend activeBackend() const noexcept {
        return activeBackend_.load(std::memory_order_acquire);
    }

  private:
    struct CodecSession;

    enum class Ending : std::uint8_t { Failed, Stopped, DeviceRemoved };

    void run() noexcept;
    bool openStep(std::uint32_t step);
    void closeSession() noexcept;
    void feedReadyFrames() noexcept;
    void drainDecodedFrames() noexcept;
    void discardAllReady() noexcept;
    void endRun(Ending ending) noexcept;
    void stepDown() noexcept;
    void scheduleRestartPause() noexcept;
    void raiseLife() noexcept;
    void publishKeyframeReadiness() noexcept;
    bool publishLoadState() noexcept;
    bool isSpent() const noexcept { return ladder_.step >= kVideoDecoderLadderSteps; }
    bool hasWork() const noexcept;
    std::uint32_t sleepMs() const noexcept;

    std::string codec_;
    bool initialHdr10_ = false;
    dish::screen::DecoderLink& link_;
    dish::screen::ViewerCounters& counters_;
    const dish::screen::StreamClock& clock_;
    ScreenVideoSink& sink_;
    VideoDecoderLadder& ladder_;

    std::unique_ptr<CodecSession> session_;
    std::shared_ptr<dish::thread::WorkerWake> wake_;
    std::atomic<bool> stopping_{false};
    std::atomic<int> hostHdr10Override_{-1}; // -1 = follow frame tags, 0 = SDR, 1 = HDR10
    std::atomic<std::uint32_t> targetFps_{60U};
    std::atomic<VideoDecoderBackend> activeBackend_{VideoDecoderBackend::MediaFoundationSoftware};

    void* laneContext_ = nullptr;
    void (*laneHasNews_)(void*) = nullptr;

    bool running_ = false;
    std::uint32_t life_ = 0U;
    bool isOwed_ = false;
    std::uint64_t startedUs_ = 0U;
    std::uint64_t startAtUs_ = 0U;
    std::uint64_t pauseUs_ = 0U;
    std::uint32_t tdrRecoveryAttempts_ = 0U;

    std::thread thread_;
};

} // namespace dish::source::screen
