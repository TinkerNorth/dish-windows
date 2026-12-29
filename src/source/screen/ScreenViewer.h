// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Coordinates one bound Protocol 6 media UDP socket and at most one active
// screen & sound stream on it:
//   - MediaReceive thread (ThreadRole::MediaReceive, zero TrackedMutexes):
//     drains ScreenMediaSocket into LaneReceiver and sends encrypted feedback.
//   - MediaDecode thread (ThreadRole::MediaDecode): decodes Annex-B video via
//     ScreenVideoDecoder (Windows Media Foundation D3D11 -> software) into
//     ScreenVideoSink.
//   - Sound decode + WASAPI IAudioClient3 output (ThreadRole::MediaAudio).

#pragma once

#include "core/screen/LaneReceiver.h"
#include "core/screen/PlaybackBuffer.h"
#include "core/screen/ScreenTelemetry.h"
#include "core/screen/StreamClock.h"
#include "core/screen/ViewerIdentity.h"
#include "core/screen/ViewerLink.h"
#include "core/thread/TrackedMutex.h"
#include "source/screen/ScreenAudioOutput.h"
#include "source/screen/ScreenMediaSocket.h"
#include "source/screen/ScreenVideoDecoder.h"
#include "source/screen/ScreenVideoFrame.h"

#include <cstdint>
#include <map>
#include <memory>
#include <string>

namespace dish::source::screen {

enum class ViewerPhase : std::uint8_t { Opening, Streaming, Stalled, Silent, Ended };

struct ViewerReading {
    ViewerPhase phase = ViewerPhase::Opening;
    std::uint32_t activeStreamId = 0U;
    std::uint32_t endReason = 0U;
    bool cannotCapture = false;
    bool decoderRunning = false;
    bool decoderSpent = false;
    bool soundReady = false;
    bool behind = false;
    VideoDecoderBackend activeBackend = VideoDecoderBackend::MediaFoundationSoftware;
    std::uint32_t videoWidth = 0U;
    std::uint32_t videoHeight = 0U;
    std::uint64_t framesShown = 0U;
    std::uint64_t framesLost = 0U;
    std::uint64_t framesRepaired = 0U;
    std::uint64_t framesDropped = 0U;
    std::uint64_t roundTripUs = dish::screen::kUnknownUs;
    std::uint64_t latencyUs = dish::screen::kUnknownUs;
    std::uint64_t decodeUs = dish::screen::kUnknownUs;
    std::uint64_t bitsPerSecond = 0U;
    std::uint64_t shownPerSecond = 0U;
    std::uint64_t lastFrameUs = 0U;
    std::string codec;
    std::string captureStrategy;
    std::uint32_t captureUs = 0U;
    std::uint32_t encodeUs = 0U;
    std::uint32_t hostQueueUs = 0U;
    std::uint32_t pipelineUs = 0U;
    std::uint32_t jitterUs = 0U;
    std::uint16_t decode10us = 0U;
    std::int32_t lossPerMillion = dish::screen::kLossUnmeasured;
    bool hdr10Active = false;
    bool soundPlaying = false;
    std::uint32_t soundChannels = 0U;
    std::uint32_t soundWaitingFrames = 0U;
    std::uint32_t soundWantedFrames = 0U;
    std::uint32_t soundEnginePeriodFrames = 0U;
    bool soundUsedAudioClient3 = false;
    std::uint32_t soundUnderruns = 0U;
};

struct StreamDescriptorMetadata {
    dish::screen::ScreenCodec codec = dish::screen::ScreenCodec::Unknown;
    dish::screen::ScreenHdrProfile hdr = dish::screen::ScreenHdrProfile::Unknown;
    dish::screen::HostDisplayStrategy displayMode = dish::screen::HostDisplayStrategy::Unknown;
    dish::screen::HostDisplayStrategy strategyActive = dish::screen::HostDisplayStrategy::Unknown;
    dish::screen::HostSoundStrategy soundStrategyActive = dish::screen::HostSoundStrategy::Unknown;
    std::uint32_t virtualRefreshHz = 0U;
    bool softwareEncoder = false;
    std::string encoderBackend;
};

class ScreenViewer {
  public:
    static std::unique_ptr<ScreenViewer> bind();
    ~ScreenViewer();

    ScreenViewer(const ScreenViewer&) = delete;
    ScreenViewer& operator=(const ScreenViewer&) = delete;

    std::uint16_t port() const noexcept { return socket_.localPort(); }
    const dish::screen::ViewerSalt& salt() const noexcept { return identity_.salt(); }
    dish::screen::ViewerTag tag() const noexcept { return identity_.tag(); }
    std::string saltHex() const { return identity_.saltHex(); }
    std::string tagHex() const { return identity_.tagHex(); }
    ScreenVideoSink& videoSink() noexcept { return videoSink_; }

    // Replaces any existing stream on this socket and opens the offered one.
    // Returns false (leaving any earlier stream untouched) if the viewer is
    // closed or the offer does not match this viewer's ViewerIdentity.
    bool open(const dish::screen::StreamOffer& offer,
              const std::array<std::uint8_t, dish::screen::kMediaKeyBytes>& pairingKey,
              const dish::screen::StreamSalt& streamSalt, const dish::screen::ViewerTag& offeredTag,
              MediaEndpoint host, const std::string& videoCodec, bool wantPicture, bool wantSound,
              bool initialSoundOn = false,
              ScreenAudioOutput::SystemStoppedCallback onAudioSystemStopped = {},
              const std::string& captureStrategy = {});

    void setSound(bool on);
    void setAudioChannels(std::uint8_t channels) noexcept;
    void updateTargetFps(std::uint32_t fps);
    void setStreamMetadata(const StreamDescriptorMetadata& meta) noexcept;
    std::string activeAudioEndpointName() const;
    std::uint32_t activeAudioEndpointChannels() const noexcept;
    // Stops ONLY the video decoder and clears the video sink while keeping the
    // media UDP socket, LaneReceiver, ViewerIdentity, and SoundDecodeLoop alive
    // (Leave-keeps-Sound-Alone on unchanged stream.id).
    void stopVideoPipelineOnly();
    // Recreates the video decoder in place on the active stream (e.g. Fast Path 3
    // codec/HDR switch or resuming picture onto an active Sound-Alone stream).
    bool reconfigureVideoDecoder(const std::string& videoCodec, bool hdr10);
    ViewerReading read();
    // Lock-free telemetry snapshot combining live wire/decoder atomics with
    // cached stream/host metadata. Zero mutexes on the hot path.
    dish::screen::ScreenTelemetrySnapshot telemetrySnapshot() const;
    // Stops the active stream while keeping the UDP socket and ViewerIdentity
    // alive for subsequent streams in this session.
    void stopStream();
    void close();

  private:
    struct Stream;

    static constexpr std::uint64_t kStalledAfterUs = 1'000'000ULL;
    static constexpr std::uint64_t kSilentAfterUs = 5'000'000ULL;

    ScreenViewer() = default;

    std::shared_ptr<Stream> current();
    std::shared_ptr<Stream>
    makeStream(const dish::screen::StreamOffer& offer, const dish::screen::StreamKeys& keys,
               MediaEndpoint host, const std::string& videoCodec, bool wantPicture, bool wantSound,
               ScreenAudioOutput::SystemStoppedCallback onAudioSystemStopped,
               const std::string& captureStrategy);
    void replaceWith(std::shared_ptr<Stream> next);
    ViewerPhase phaseOf(const Stream& stream) const noexcept;

    ScreenMediaSocket socket_;
    ScreenVideoSink videoSink_;
    dish::screen::ScreenTelemetryMailbox telemetryMeta_;
    dish::screen::ViewerCounters liveCounters_;
    std::atomic<bool> streamActive_{false};
    dish::thread::TrackedMutex turn_{"screen.viewer.turn"};
    dish::screen::ViewerIdentity identity_;
    std::map<std::string, VideoDecoderLadder> ladders_;
    bool closed_ = false;

    mutable dish::thread::TrackedMutex guard_{"screen.viewer.stream"};
    std::shared_ptr<Stream> stream_;
    bool soundOn_ = false;
};

} // namespace dish::source::screen
