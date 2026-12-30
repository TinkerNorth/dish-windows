// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/ScreenMediaViewerAdapter.h"

#include "source/screen/DisplayProbe.h"
#include "source/screen/ScreenMediaSocket.h"
#include "source/screen/ScreenVideoDecoder.h"

#include <QLoggingCategory>

#include <utility>

namespace dish::source::screen {

namespace {

Q_LOGGING_CATEGORY(lcViewerAdapter, "dish.screen.viewer.adapter")

MediaViewerPhase toPortPhase(ViewerPhase p) noexcept {
    switch (p) {
    case ViewerPhase::Opening:
        return MediaViewerPhase::Opening;
    case ViewerPhase::Streaming:
        return MediaViewerPhase::Streaming;
    case ViewerPhase::Stalled:
        return MediaViewerPhase::Stalled;
    case ViewerPhase::Silent:
        return MediaViewerPhase::Silent;
    case ViewerPhase::Ended:
        return MediaViewerPhase::Ended;
    }
    return MediaViewerPhase::Opening;
}

MediaStopCause toPortStopCause(ScreenAudioOutput::StopCause c) noexcept {
    return c == ScreenAudioOutput::StopCause::OpenFailed ? MediaStopCause::OpenFailed
                                                         : MediaStopCause::DeviceUnplugged;
}

} // namespace

ScreenMediaViewerAdapter::ScreenMediaViewerAdapter(source::net::LinkKindProbeFn linkProbe)
    : linkProbe_(std::move(linkProbe)) {}

ScreenMediaViewerAdapter::~ScreenMediaViewerAdapter() { close(); }

bool ScreenMediaViewerAdapter::ensureBound() {
    if (viewer_ != nullptr) { return true; }
    viewer_ = ScreenViewer::bind();
    if (viewer_ == nullptr) {
        qCWarning(lcViewerAdapter) << "failed to bind ScreenViewer UDP socket";
        return false;
    }
    return true;
}

std::uint16_t ScreenMediaViewerAdapter::port() const noexcept {
    return viewer_ != nullptr ? viewer_->port() : 0U;
}

std::string ScreenMediaViewerAdapter::saltHex() const {
    return viewer_ != nullptr ? viewer_->saltHex() : std::string{};
}

std::string ScreenMediaViewerAdapter::tagHex() const {
    return viewer_ != nullptr ? viewer_->tagHex() : std::string{};
}

ScreenVideoSink* ScreenMediaViewerAdapter::videoSink() const noexcept {
    return viewer_ != nullptr ? &viewer_->videoSink() : nullptr;
}

bool ScreenMediaViewerAdapter::open(const MediaOpenRequest& req, AudioStoppedCb onAudioStopped) {
    if (!ensureBound()) { return false; }
    const MediaEndpoint host = ScreenMediaSocket::parseIpv4(req.hostIp.c_str(), req.hostPort);
    return viewer_->open(
        req.offer, req.pairingKey, req.streamSalt, req.offeredTag, host, req.videoCodec,
        req.wantPicture, req.wantSoundLoop, req.soundActive,
        [cb = std::move(onAudioStopped)](ScreenAudioOutput::StopCause cause) {
            if (cb) { cb(toPortStopCause(cause)); }
        },
        req.captureStrategy);
}

void ScreenMediaViewerAdapter::stopStream() {
    if (viewer_ != nullptr) { viewer_->stopStream(); }
}

void ScreenMediaViewerAdapter::stopVideoPipelineOnly() {
    if (viewer_ != nullptr) { viewer_->stopVideoPipelineOnly(); }
}

void ScreenMediaViewerAdapter::close() {
    if (viewer_ != nullptr) { viewer_->close(); }
}

void ScreenMediaViewerAdapter::setSound(bool active) {
    if (viewer_ != nullptr) { viewer_->setSound(active); }
}

void ScreenMediaViewerAdapter::setAudioChannels(std::uint8_t channels) {
    if (viewer_ != nullptr) { viewer_->setAudioChannels(channels); }
}

void ScreenMediaViewerAdapter::reconfigureVideoDecoder(const std::string& codec, bool hdr10) {
    if (viewer_ != nullptr) { viewer_->reconfigureVideoDecoder(codec, hdr10); }
}

void ScreenMediaViewerAdapter::updateTargetFps(std::uint32_t fps) {
    if (viewer_ != nullptr) { viewer_->updateTargetFps(fps); }
}

void ScreenMediaViewerAdapter::setStreamMetadata(const MediaStreamMetadata& meta) {
    if (viewer_ == nullptr) { return; }
    StreamDescriptorMetadata dst{};
    dst.codec = meta.codec;
    dst.hdr = meta.hdr;
    dst.displayMode = meta.displayMode;
    dst.strategyActive = meta.strategyActive;
    dst.soundStrategyActive = meta.soundStrategyActive;
    dst.virtualRefreshHz = meta.virtualRefreshHz;
    dst.softwareEncoder = meta.softwareEncoder;
    dst.encoderBackend = meta.encoderBackend;
    viewer_->setStreamMetadata(dst);
}

MediaViewerReading ScreenMediaViewerAdapter::read() const {
    MediaViewerReading out{};
    if (viewer_ == nullptr) { return out; }
    const ViewerReading r = viewer_->read();
    out.phase = toPortPhase(r.phase);
    out.activeStreamId = r.activeStreamId;
    out.endReason = r.endReason;
    out.cannotCapture = r.cannotCapture;
    out.decoderRunning = r.decoderRunning;
    out.decoderSpent = r.decoderSpent;
    out.soundReady = r.soundReady;
    out.videoWidth = r.videoWidth;
    out.videoHeight = r.videoHeight;
    out.framesShown = r.framesShown;
    out.framesLost = r.framesLost;
    out.roundTripUs = r.roundTripUs;
    out.latencyUs = r.latencyUs;
    out.decodeUs = r.decodeUs;
    out.bitsPerSecond = r.bitsPerSecond;
    out.shownPerSecond = r.shownPerSecond;
    out.lastFrameUs = r.lastFrameUs;
    out.codec = r.codec;
    out.captureStrategy = r.captureStrategy;
    out.hdr10Active = r.hdr10Active;
    out.soundPlaying = r.soundPlaying;
    out.soundChannels = r.soundChannels;
    out.soundWaitingFrames = r.soundWaitingFrames;
    out.soundWantedFrames = r.soundWantedFrames;
    out.soundEnginePeriodFrames = r.soundEnginePeriodFrames;
    out.soundUsedAudioClient3 = r.soundUsedAudioClient3;
    out.soundUnderruns = r.soundUnderruns;
    return out;
}

dish::screen::ScreenTelemetrySnapshot ScreenMediaViewerAdapter::telemetrySnapshot() const {
    if (viewer_ != nullptr) { return viewer_->telemetrySnapshot(); }
    return {};
}

std::string ScreenMediaViewerAdapter::activeAudioEndpointName() const {
    return viewer_ != nullptr ? viewer_->activeAudioEndpointName() : std::string{};
}

std::uint32_t ScreenMediaViewerAdapter::activeAudioEndpointChannels() const {
    return viewer_ != nullptr ? viewer_->activeAudioEndpointChannels() : 0U;
}

std::vector<models::ViewerVideoDto> ScreenMediaViewerAdapter::probeVideoCapabilities() {
    return viewerVideoCapabilities(probeVideoDecoders());
}

dish::screen::DisplayProbeInfo ScreenMediaViewerAdapter::probeTargetDisplay(void* hwnd) const {
    return source::screen::probeTargetDisplay(hwnd);
}

bool ScreenMediaViewerAdapter::supportsYuv444() const {
    return ScreenVideoDecoder::supportsYuv444();
}

QString ScreenMediaViewerAdapter::probeLinkKind(const QString& targetIp) const {
    return linkProbe_ ? linkProbe_(targetIp) : QStringLiteral("wifi");
}

void WinSystemMediaControlsAdapter::attachWindow(void* hwnd, std::function<void()> onPlay,
                                                 std::function<void()> onPause) {
    if (hwnd == nullptr) {
        smtc_.detach();
        return;
    }
    smtc_.attachWindow(hwnd, std::move(onPlay), std::move(onPause));
}

void WinSystemMediaControlsAdapter::detach() { smtc_.detach(); }

void WinSystemMediaControlsAdapter::setState(bool active, bool playing, const std::wstring& title) {
    smtc_.setState(active, playing, title);
}

} // namespace dish::source::screen
