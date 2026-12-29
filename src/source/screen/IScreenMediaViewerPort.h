// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Cold-path control ports separating MediaPipelineSupervisor (dish_composer)
// from concrete OS/GPU/audio implementations (ScreenViewer, ScreenMediaControls,
// DisplayProbe, LinkKindProbe). The hot media threads and ScreenVideoSink*
// triple buffer remain completely untouched and zero-overhead.

#pragma once

#include "Models/ScreenModels.h"
#include "core/screen/LaneReceiver.h"
#include "core/screen/MediaCrypto.h"
#include "core/screen/ScreenTelemetry.h"
#include "core/screen/StreamQuickSettings.h"
#include "core/screen/ViewerIdentity.h"
#include "core/screen/ViewerLink.h"

#include <QString>

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace dish::source::screen {

class ScreenVideoSink;

enum class MediaStopCause : std::uint8_t {
    DeviceUnplugged,
    OpenFailed,
};

enum class MediaViewerPhase : std::uint8_t {
    Opening,
    Streaming,
    Stalled,
    Silent,
    Ended,
};

struct MediaViewerReading {
    MediaViewerPhase phase = MediaViewerPhase::Opening;
    std::uint32_t activeStreamId = 0U;
    std::uint32_t endReason = 0U;
    bool cannotCapture = false;
    bool decoderRunning = false;
    bool decoderSpent = false;
    bool soundReady = false;
    std::uint32_t videoWidth = 0U;
    std::uint32_t videoHeight = 0U;
    std::uint64_t framesShown = 0U;
    std::uint64_t framesLost = 0U;
    std::uint64_t roundTripUs = dish::screen::kUnknownUs;
    std::uint64_t latencyUs = dish::screen::kUnknownUs;
    std::uint64_t decodeUs = dish::screen::kUnknownUs;
    std::uint64_t bitsPerSecond = 0U;
    std::uint64_t shownPerSecond = 0U;
    std::uint64_t lastFrameUs = 0U;
    std::string codec;
    std::string captureStrategy;
    bool hdr10Active = false;
    bool soundPlaying = false;
    std::uint32_t soundChannels = 0U;
    std::uint32_t soundWaitingFrames = 0U;
    std::uint32_t soundWantedFrames = 0U;
    std::uint32_t soundEnginePeriodFrames = 0U;
    bool soundUsedAudioClient3 = false;
    std::uint32_t soundUnderruns = 0U;
};

struct MediaStreamMetadata {
    dish::screen::ScreenCodec codec = dish::screen::ScreenCodec::Unknown;
    dish::screen::ScreenHdrProfile hdr = dish::screen::ScreenHdrProfile::Unknown;
    dish::screen::HostDisplayStrategy displayMode = dish::screen::HostDisplayStrategy::Unknown;
    dish::screen::HostDisplayStrategy strategyActive = dish::screen::HostDisplayStrategy::Unknown;
    dish::screen::HostSoundStrategy soundStrategyActive = dish::screen::HostSoundStrategy::Unknown;
    std::uint32_t virtualRefreshHz = 0U;
    bool softwareEncoder = false;
    std::string encoderBackend;
};

struct MediaOpenRequest {
    dish::screen::StreamOffer offer{};
    std::array<std::uint8_t, dish::screen::kMediaKeyBytes> pairingKey{};
    dish::screen::StreamSalt streamSalt{};
    dish::screen::ViewerTag offeredTag{};
    std::string hostIp;
    std::uint16_t hostPort = 0U;
    std::string videoCodec;
    bool wantPicture = false;
    bool wantSoundLoop = true;
    bool soundActive = false;
    std::string captureStrategy;
};

class IScreenMediaViewerPort {
  public:
    using AudioStoppedCb = std::function<void(MediaStopCause)>;

    virtual ~IScreenMediaViewerPort() = default;

    virtual bool ensureBound() = 0;
    virtual bool isBound() const noexcept = 0;
    virtual std::uint16_t port() const noexcept = 0;
    virtual std::string saltHex() const = 0;
    virtual std::string tagHex() const = 0;
    virtual ScreenVideoSink* videoSink() const noexcept = 0;

    virtual bool open(const MediaOpenRequest& req, AudioStoppedCb onAudioStopped) = 0;
    virtual void stopStream() = 0;
    virtual void stopVideoPipelineOnly() = 0;
    virtual void close() = 0;

    virtual void setSound(bool active) = 0;
    virtual void setAudioChannels(std::uint8_t channels) = 0;
    virtual void reconfigureVideoDecoder(const std::string& codec, bool hdr10) = 0;
    virtual void updateTargetFps(std::uint32_t fps) = 0;
    virtual void setStreamMetadata(const MediaStreamMetadata& meta) = 0;

    virtual MediaViewerReading read() const = 0;
    virtual dish::screen::ScreenTelemetrySnapshot telemetrySnapshot() const = 0;
    virtual std::string activeAudioEndpointName() const = 0;
    virtual std::uint32_t activeAudioEndpointChannels() const = 0;

    // Platform probes (cold path only; deterministic fakes override in unit tests).
    virtual std::vector<models::ViewerVideoDto> probeVideoCapabilities() = 0;
    virtual dish::screen::DisplayProbeInfo probeTargetDisplay(void* hwnd) const = 0;
    virtual bool supportsYuv444() const = 0;
    virtual QString probeLinkKind(const QString& targetIp) const = 0;
};

class ISystemMediaControlsPort {
  public:
    virtual ~ISystemMediaControlsPort() = default;

    virtual void attachWindow(void* hwnd, std::function<void()> onPlay,
                              std::function<void()> onPause) = 0;
    virtual void detach() = 0;
    virtual void setState(bool active, bool playing, const std::wstring& title) = 0;
};

class IDisplayWakePort {
  public:
    virtual ~IDisplayWakePort() = default;
    virtual void setDisplayAwake(bool awake) = 0;
};

} // namespace dish::source::screen
