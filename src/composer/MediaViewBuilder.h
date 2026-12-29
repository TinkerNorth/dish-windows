// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure stateless builders for MediaPipelineSupervisor: ViewerDto offer assembly,
// MediaStreamMetadata derivation, and PlayWindowView snapshot projection.

#pragma once

#include "Models/ScreenModels.h"
#include "composer/MultiStreamTypes.h"
#include "core/screen/StreamQuickSettings.h"
#include "source/screen/IScreenMediaViewerPort.h"

#include <QString>

#include <cstdint>
#include <deque>
#include <vector>

namespace dish::source::screen {
class IScreenControlTransport;
} // namespace dish::source::screen

namespace dish::composer {

class ScreenSessionRegistry;

namespace media_view {

models::ViewerDto buildViewerOfferDto(std::uint16_t port, const std::string& saltHex,
                                      const std::vector<models::ViewerVideoDto>& probedVideoCaps,
                                      const dish::screen::DisplayProbeInfo& display,
                                      bool supports444, const QString& linkKind);

source::screen::MediaStreamMetadata
buildStreamMetadata(const QString& pcId, const models::ScreenStateDto& state,
                    const source::screen::IScreenControlTransport* transport);

void enrichPlayWindowView(PlayWindowView& snap, const ScreenSessionRegistry& registry,
                          const source::screen::IScreenControlTransport* transport,
                          const QString& activeV8PcId, const QString& activeV8StreamId);

bool buildMediaOpenRequest(const QString& serverIp, const QString& keyHex,
                           const models::ScreenStreamDto& stream, bool serverWantsPic,
                           bool soundActive, source::screen::MediaOpenRequest& outReq,
                           QString& outEffectiveStrategy);

struct LiveTelemetryState {
    bool hasFirstFrame = false;
    int videoWidth = 0;
    int videoHeight = 0;
    int videoFps = 0;
    QString videoCodec;
    QString captureStrategy;
    std::uint64_t latencyUs = dish::screen::kUnknownUs;
    std::uint64_t roundTripUs = dish::screen::kUnknownUs;
    std::uint64_t decodeUs = dish::screen::kUnknownUs;
    std::uint64_t bitsPerSecond = 0U;
    bool hasLossSample = false;
    double lossPercent = 0.0;
    bool soundPlaying = false;
    int soundChannels = 0;
    int soundWaitingFrames = 0;
    int soundWantedFrames = 0;
    int soundEnginePeriodFrames = 0;
    bool soundUsedAudioClient3 = false;
    int soundUnderruns = 0;
    bool hdrActive = false;
    bool viewerStalled = false;
    bool cannotCapture = false;
    std::uint64_t lastSinkFrameUs = 0ULL;
    std::uint64_t lastFrameShownUs = 0ULL;
};

struct LossSample {
    std::int64_t atMs = 0;
    std::uint64_t shown = 0U;
    std::uint64_t lost = 0U;
};

struct PollDelta {
    bool firstFrameJustArrived = false;
    bool stateMoved = false;
    bool telemetryMoved = false;
};

PollDelta applyViewerReading(LiveTelemetryState& s, std::deque<LossSample>& lossHistory,
                             const source::screen::MediaViewerReading& reading, std::int64_t curMs,
                             std::uint64_t nowUs);

} // namespace media_view

} // namespace dish::composer
