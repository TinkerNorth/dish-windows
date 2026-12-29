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

#include "core/screen/AudioRenderFeeder.h"
#include "core/screen/PlaybackBuffer.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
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

    // Bounded escalating backoff for transient HDMI/DP/AVR display-mode switches
    // (total 3,550 ms before reporting OpenFailed).
    static constexpr std::array<std::uint32_t, 7> kReopenBackoffMs{
        50U, 100U, 200U, 400U, 800U, 1000U, 1000U,
    };

    static constexpr bool shouldStopOnEndpointLoss(EndpointLossPolicy policy,
                                                   bool endpointSwitchedOrRemoved,
                                                   bool wasHeadphoneOrHeadset) noexcept {
        if (policy == EndpointLossPolicy::AlwaysRecover) { return false; }
        return endpointSwitchedOrRemoved && wasHeadphoneOrHeadset;
    }

    // D-91 race resolver when AUDCLNT_E_DEVICE_INVALIDATED arrives ahead of
    // IMMNotificationClient: checks the prior endpoint's state and whether the
    // default console endpoint changed before ever permitting a reopen.
    static constexpr bool isHeadphoneUnplugRace(bool wasHeadphone, bool priorStillActive,
                                                bool defaultChangedToOther) noexcept {
        return wasHeadphone && (!priorStillActive || defaultChangedToOther);
    }

    // Name-based fallback heuristic when EndpointFormFactor reports Unknown or LineLevel.
    static bool friendlyNameIndicatesHeadphone(std::wstring_view name) noexcept;

    // Pure mix-format classifier (exposed for deterministic unit tests).
    static dish::screen::MixFormatInfo
    classifyMixFormat(std::uint16_t formatTag, std::uint16_t bitsPerSample,
                      std::uint32_t sampleRate, std::uint16_t channels, bool extensibleFloat,
                      bool extensiblePcm) noexcept;

    // DESK-EDGE-10: Enforces a >= 4-5 ms shared-mode IAudioClient3 engine period
    // floor (240 frames @ 48 kHz, aligned up to fundamentalPeriod and bounded to
    // [minPeriod, maxPeriod]) so sub-2ms drivers do not underrun on live switches.
    static constexpr std::uint32_t clampWasapiSharedPeriod(std::uint32_t minPeriod,
                                                           std::uint32_t fundamental,
                                                           std::uint32_t maxPeriod,
                                                           std::uint32_t sampleRate) noexcept {
        if (minPeriod == 0U) { return 0U; }
        const std::uint32_t safeRate = sampleRate > 0U ? sampleRate : 48000U;
        const std::uint32_t targetFloor = (safeRate * 5U + 999U) / 1000U; // 5 ms (240 @ 48 kHz)
        std::uint32_t chosen = minPeriod;
        if (chosen < targetFloor) {
            if (fundamental > 0U) {
                const std::uint32_t steps = (targetFloor + fundamental - 1U) / fundamental;
                chosen = std::max(minPeriod, steps * fundamental);
            } else {
                chosen = targetFloor;
            }
        }
        if (maxPeriod > 0U && chosen > maxPeriod) {
            if (fundamental > 0U) {
                chosen = std::max(minPeriod, (maxPeriod / fundamental) * fundamental);
            } else {
                chosen = std::max(minPeriod, maxPeriod);
            }
        }
        return chosen;
    }

    // DESK-EDGE-10: Maps WAVEFORMATEXTENSIBLE::dwChannelMask into an honest
    // speaker channel count (5.1 BACK / 5.1 SIDE -> 6, 7.1 -> 8, QUAD -> 4).
    static constexpr std::uint16_t effectiveChannelsFromMask(std::uint16_t rawChannels,
                                                             std::uint32_t channelMask) noexcept {
        if (channelMask == 0U) { return rawChannels; }
        constexpr std::uint32_t kMaskQuad = 0x33U;
        constexpr std::uint32_t kMask51Back = 0x3FU;
        constexpr std::uint32_t kMask51Surround = 0x60FU;
        constexpr std::uint32_t kMask71Surround = 0x63FU;
        constexpr std::uint32_t kMask71Wide = 0xFFU;
        if (channelMask == kMask71Surround || channelMask == kMask71Wide) {
            return rawChannels >= 8U ? static_cast<std::uint16_t>(8U) : rawChannels;
        }
        if (channelMask == kMask51Back || channelMask == kMask51Surround) {
            return rawChannels >= 6U ? static_cast<std::uint16_t>(6U) : rawChannels;
        }
        if (channelMask == kMaskQuad) {
            return rawChannels >= 4U ? static_cast<std::uint16_t>(4U) : rawChannels;
        }
        return rawChannels;
    }

    // Active render endpoint metadata for PlayAudioStreamDrawer (D-110).
    std::string activeEndpointFriendlyName() const;
    std::uint32_t activeEndpointChannels() const noexcept {
        return activeEndpointChannels_.load(std::memory_order_acquire);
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
    std::atomic<std::uint32_t> activeEndpointChannels_{0U};
    std::thread thread_;
};

} // namespace dish::source::screen
