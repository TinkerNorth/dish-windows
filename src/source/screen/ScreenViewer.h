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
    std::uint64_t roundTripUs = dish::screen::kUnknownUs;
    std::uint64_t latencyUs = dish::screen::kUnknownUs;
    std::uint64_t decodeUs = dish::screen::kUnknownUs;
    std::uint64_t bitsPerSecond = 0U;
    std::uint64_t shownPerSecond = 0U;
    std::uint64_t lastFrameUs = 0U;
    std::string codec;
    std::string captureStrategy;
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
    ViewerReading read();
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
    static ViewerPhase phaseOf(const Stream& stream) noexcept;

    ScreenMediaSocket socket_;
    ScreenVideoSink videoSink_;
    dish::thread::TrackedMutex turn_{"screen.viewer.turn"};
    dish::screen::ViewerIdentity identity_;
    std::map<std::string, VideoDecoderLadder> ladders_;
    bool closed_ = false;

    dish::thread::TrackedMutex guard_{"screen.viewer.stream"};
    std::shared_ptr<Stream> stream_;
    bool soundOn_ = false;
};

} // namespace dish::source::screen
