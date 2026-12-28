// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Native Windows WASAPI IAudioClient3 event-driven low-latency shared-mode
// audio output for Protocol 6 screen sound. Pulls PCM directly from the
// lock-free PlaybackBuffer on a dedicated MMCSS "Pro Audio" thread with zero
// heap allocations in the audio loop, falls back to IAudioClient::Initialize
// when IAudioClient3 is unavailable, and monitors IMMNotificationClient so
// headphone unplug / default render device loss stops local playback and
// triggers POST /api/screen {"audio":"none"} (never auto-returning sound to TV).

#pragma once

#include "core/screen/PlaybackBuffer.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <thread>

namespace dish::source::screen {

class ScreenAudioOutput {
  public:
    enum class StopCause : std::uint8_t {
        EndpointLost,
        OpenFailed,
    };

    enum class EndpointLossPolicy : std::uint8_t {
        // Stops and notifies host (`audio: "none"`) only when removable headphones/headset
        // disappear; automatically recovers transient HDMI/DisplayPort/format invalidations.
        StopOnRemovableLoss,
        // Always reopens the active default render endpoint across device/HDMI switches.
        AlwaysRecover,
    };

    static constexpr bool shouldStopOnEndpointLoss(EndpointLossPolicy policy,
                                                   bool endpointSwitchedOrRemoved,
                                                   bool wasHeadphoneOrHeadset) noexcept {
        if (policy == EndpointLossPolicy::AlwaysRecover) { return false; }
        return endpointSwitchedOrRemoved && wasHeadphoneOrHeadset;
    }

    // Invoked when the active render endpoint is removed, disabled, the default
    // render device changes (e.g. headphones unplugged), or no render stream
    // can be opened. The caller must post {"audio":"none"} rather than
    // returning sound to another device.
    using SystemStoppedCallback = std::function<void(StopCause)>;

    ScreenAudioOutput(dish::screen::PlaybackBuffer& buffer, SystemStoppedCallback onSystemStopped,
                      EndpointLossPolicy lossPolicy = EndpointLossPolicy::StopOnRemovableLoss);
    ~ScreenAudioOutput();

    ScreenAudioOutput(const ScreenAudioOutput&) = delete;
    ScreenAudioOutput& operator=(const ScreenAudioOutput&) = delete;

    // Starts the audio render thread (paused until setPlaying(true)).
    bool start();
    void stop();

    // Enables or pauses active WASAPI playout without tearing down the thread.
    void setPlaying(bool playing) noexcept;
    bool isPlaying() const noexcept { return playing_.load(std::memory_order_acquire); }

    // Actual engine period obtained from WASAPI (0 if not started).
    std::uint32_t enginePeriodFrames() const noexcept {
        return enginePeriodFrames_.load(std::memory_order_acquire);
    }
    bool usedAudioClient3() const noexcept {
        return usedAudioClient3_.load(std::memory_order_acquire);
    }

  private:
    struct Impl;

    void run() noexcept;
    void runLoop();
    void notifySystemStopped(StopCause cause) noexcept;

    dish::screen::PlaybackBuffer& buffer_;
    SystemStoppedCallback onSystemStopped_;
    EndpointLossPolicy lossPolicy_ = EndpointLossPolicy::StopOnRemovableLoss;
    std::unique_ptr<Impl> impl_;

    std::atomic<bool> stopping_{false};
    std::atomic<bool> playing_{false};
    std::atomic<bool> systemStopFired_{false};
    std::atomic<std::uint32_t> enginePeriodFrames_{0U};
    std::atomic<bool> usedAudioClient3_{false};
    std::thread thread_;
};

} // namespace dish::source::screen
