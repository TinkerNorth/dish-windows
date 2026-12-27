// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// SdlAudioGateway — the SDL2/WASAPI implementation of AudioDeviceGateway, and
// the OWNER of SDL_INIT_AUDIO's lifecycle.
//
// Playback handles live in a fixed lock-free atomic table so ThreadRole::Playout
// calls queuePlayback / queuedPlaybackBytes / resumePlayback with zero mutexes
// and zero allocations. Cold open/close calls never hold any TrackedMutex across
// SDL_OpenAudioDevice / SDL_CloseAudioDevice.

#pragma once

#include "core/thread/TrackedMutex.h"
#include "source/audio/AudioDeviceGateway.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>

namespace dish::source::audio {

class SdlAudioGateway : public AudioDeviceGateway {
  public:
    static constexpr std::size_t kMaxPlaybackSlots = 64;

    SdlAudioGateway();
    ~SdlAudioGateway() override;

    SdlAudioGateway(const SdlAudioGateway&) = delete;
    SdlAudioGateway& operator=(const SdlAudioGateway&) = delete;
    SdlAudioGateway(SdlAudioGateway&&) = delete;
    SdlAudioGateway& operator=(SdlAudioGateway&&) = delete;

    std::vector<std::string> captureDeviceNames() override;
    std::vector<std::string> playbackDeviceNames() override;
    int playbackDeviceChannels(const std::string& deviceName) override;
    int openCapture(const std::string& deviceName,
                    std::function<void(const std::int16_t*, std::size_t)> onSamples) override;
    void closeCapture(int handle) override;
    int openPlayback(const std::string& deviceName, int channels) override;
    bool queuePlayback(int handle, const std::int16_t* samples, std::size_t sampleCount) override;
    std::size_t queuedPlaybackBytes(int handle) override;
    void resumePlayback(int handle) override;
    void closePlayback(int handle) override;

  private:
    // The capture callback's home, heap-held so SDL's userdata pointer stays
    // valid for the device's whole life whatever the map does.
    struct CaptureHolder {
        std::function<void(const std::int16_t*, std::size_t)> onSamples;
    };

    // Initializes SDL_INIT_AUDIO lazily on first audio endpoint query or device open so startup
    // with zero USB controllers pays zero WASAPI initialization overhead.
    bool ensureAudioInitialized();

    // SDL's C callback shape (SDLCALL is plain cdecl here); a static member so
    // it can name the private holder type.
    static void captureCallback(void* userdata, std::uint8_t* stream, int len);

    // Lock-free lookup of an open playback SDL device id (0 when absent).
    std::uint32_t playbackDeviceOf(int handle) const noexcept;

    // 0 = not yet initialized, 1 = initialized and ready, -1 = init failed.
    std::atomic<int> initState_{0};
    thread::TrackedMutex initMtx_{"audio.gateway.init"};

    // Cold-only lock protecting captureDevices_ / captureHolders_ and playback slot
    // allocation in openPlayback/closePlayback. Never acquired on AudioCapture or Playout,
    // and never held across SDL_OpenAudioDevice / SDL_CloseAudioDevice.
    thread::TrackedMutex mtx_{"audio.gateway"};
    int nextCaptureHandle_ = static_cast<int>(kMaxPlaybackSlots) + 1;
    std::map<int, std::uint32_t> captureDevices_;
    std::map<int, std::unique_ptr<CaptureHolder>> captureHolders_;

    // Lock-free playback handle table: handle = slotIndex + 1 (1..kMaxPlaybackSlots).
    // Value 0 means unused; non-zero holds the active SDL_AudioDeviceID.
    std::array<std::atomic<std::uint32_t>, kMaxPlaybackSlots> playbackSlots_{};
};

} // namespace dish::source::audio
