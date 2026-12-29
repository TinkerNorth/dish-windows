// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/MediaPipelineSupervisor.h"

#include "Network/MoonlightManager.h"
#include "Network/MoonlightSession.h"
#include "composer/MediaViewBuilder.h"
#include "composer/ScreenSessionRegistry.h"
#include "source/screen/IScreenControlTransport.h"
#include "source/screen/ScreenVideoFrame.h"

#include <QLoggingCategory>
#include <QMetaObject>
#include <QPointer>

#include <atomic>
#include <utility>

namespace dish::composer {

namespace {

Q_LOGGING_CATEGORY(lcMediaSupervisor, "dish.screen.media")

constexpr std::int64_t kSilentRegetCooldownMs = 3'000LL;
constexpr std::int64_t kTelemetryEmitIntervalMs = 500LL;

} // namespace

MediaPipelineSupervisor::MediaPipelineSupervisor(
    source::screen::IScreenControlTransport* transport,
    std::unique_ptr<source::screen::IScreenMediaViewerPort> viewer,
    std::unique_ptr<source::screen::ISystemMediaControlsPort> smtc,
    source::screen::IDisplayWakePort* displayWake, net::MoonlightManager* moonlight,
    ports::IClock* clock, ports::ITimerScheduler* scheduler, QObject* parent)
    : QObject(parent), transport_(transport), viewer_(std::move(viewer)), smtc_(std::move(smtc)),
      displayWake_(displayWake), moonlight_(moonlight), clock_(clock), scheduler_(scheduler) {}

MediaPipelineSupervisor::~MediaPipelineSupervisor() { closeForQuit(); }

std::int64_t MediaPipelineSupervisor::nowMs() const noexcept {
    return clock_ != nullptr ? clock_->nowMs() : 0;
}

std::uint64_t MediaPipelineSupervisor::steadyNowUs() const noexcept {
    return clock_ != nullptr ? clock_->steadyNowUs() : 0ULL;
}

source::screen::ScreenVideoSink* MediaPipelineSupervisor::videoSink() const noexcept {
    return viewer_ != nullptr ? viewer_->videoSink() : nullptr;
}

bool MediaPipelineSupervisor::isViewerBound() const noexcept {
    return viewer_ != nullptr && viewer_->isBound();
}

QString MediaPipelineSupervisor::viewerTagHex() const {
    return viewer_ != nullptr && viewer_->isBound() ? QString::fromStdString(viewer_->tagHex())
                                                    : QString();
}

bool MediaPipelineSupervisor::viewerSoundReady() const {
    return viewer_ != nullptr && viewer_->isBound() && viewer_->read().soundReady;
}

dish::screen::DisplayProbeInfo MediaPipelineSupervisor::probeTargetDisplay() const {
    if (viewer_ != nullptr) { return viewer_->probeTargetDisplay(targetPlayHwnd_); }
    return {};
}

bool MediaPipelineSupervisor::ensureViewer() {
    if (viewer_ == nullptr) { return false; }
    const bool wasBound = viewer_->isBound();
    if (!viewer_->ensureBound()) { return false; }
    if (!wasBound) { emit videoSinkChanged(); }
    return true;
}

void MediaPipelineSupervisor::attachSmtcWindow(void* hwnd) {
    if (smtc_ == nullptr) { return; }
    if (hwnd == nullptr) {
        smtc_->detach();
        return;
    }
    QPointer<MediaPipelineSupervisor> self(this);
    smtc_->attachWindow(
        hwnd,
        [self] {
            if (self == nullptr) { return; }
            QMetaObject::invokeMethod(
                self,
                [self] {
                    if (self != nullptr && !self->shuttingDown_) { emit self->smtcPlayRequested(); }
                },
                Qt::QueuedConnection);
        },
        [self] {
            if (self == nullptr) { return; }
            QMetaObject::invokeMethod(
                self,
                [self] {
                    if (self != nullptr && !self->shuttingDown_) {
                        emit self->smtcPauseRequested();
                    }
                },
                Qt::QueuedConnection);
        });
    updateSmtcState();
}

void MediaPipelineSupervisor::setSmtcTitle(const QString& title) {
    const QString cleaned =
        title.trimmed().isEmpty() ? QStringLiteral("PC sound") : title.trimmed();
    if (smtcTitle_ == cleaned) { return; }
    smtcTitle_ = cleaned;
    updateSmtcState();
}

std::optional<models::ViewerDto> MediaPipelineSupervisor::buildViewerDto(const QString& pcId) {
    if (!ensureViewer()) { return std::nullopt; }
    if (!videoCapsProbed_) {
        probedVideoCaps_ = viewer_->probeVideoCapabilities();
        videoCapsProbed_ = true;
    }
    const QString targetIp =
        (transport_ != nullptr && !pcId.isEmpty()) ? transport_->serverIpFor(pcId) : QString();
    return media_view::buildViewerOfferDto(viewer_->port(), viewer_->saltHex(), probedVideoCaps_,
                                           viewer_->probeTargetDisplay(targetPlayHwnd_),
                                           viewer_->supportsYuv444(),
                                           viewer_->probeLinkKind(targetIp));
}

bool MediaPipelineSupervisor::openOrUpdateFromOffer(const QString& pcId,
                                                    const models::ScreenStreamDto& stream,
                                                    bool serverWantsPic, bool serverWantsSound,
                                                    const models::ScreenStateDto* optionalState) {
    if (!ensureViewer() || stream.id == 0U) { return false; }

    if (activeViewerPcId_ == pcId && activeStreamId_ == stream.id) {
        if (optionalState != nullptr) { publishViewerMetadata(pcId, *optionalState); }
        viewer_->setSound(serverWantsSound && !userLocalSoundMuted_);
        if (stream.audio.has_value() && stream.audio->channels > 0) {
            viewer_->setAudioChannels(static_cast<std::uint8_t>(
                dish::screen::clampAudioChannelCount(stream.audio->channels)));
        }
        const bool wasPicture = activeHasPicture_;
        activeHasPicture_ = serverWantsPic;
        activeHasSound_ = serverWantsSound;
        if (serverWantsPic && stream.video.has_value()) {
            const bool nextHdr = stream.video->isHdr10();
            const QString nextCodec = stream.video->codec;
            const bool codecChanged =
                !wasPicture || (!nextCodec.isEmpty() && nextCodec != telemetry_.videoCodec) ||
                (nextHdr != telemetry_.hdrActive);
            telemetry_.hdrActive = nextHdr;
            if (!nextCodec.isEmpty()) { telemetry_.videoCodec = nextCodec; }
            if (codecChanged && !telemetry_.videoCodec.isEmpty()) {
                viewer_->reconfigureVideoDecoder(telemetry_.videoCodec.toStdString(),
                                                 telemetry_.hdrActive);
            }
            if (stream.video->fps > 0 && stream.video->fps != telemetry_.videoFps) {
                telemetry_.videoFps = stream.video->fps;
                viewer_->updateTargetFps(static_cast<std::uint32_t>(stream.video->fps));
            }
        } else if (!serverWantsPic && wasPicture) {
            viewer_->stopVideoPipelineOnly();
        }
        if (serverWantsPic) {
            playWindowOpen_ = true;
            playWindowPcId_ = pcId;
            smtcPausedPcId_.clear();
        } else if (playWindowPcId_ == pcId) {
            playWindowOpen_ = false;
            playWindowPcId_.clear();
        }
        return true;
    }

    if (transport_ == nullptr) { return false; }
    const QString serverIp = transport_->serverIpFor(pcId);
    const auto keyHex = transport_->sharedKeyHexFor(pcId);
    if (serverIp.isEmpty() || !keyHex.has_value()) { return false; }

    source::screen::MediaOpenRequest req;
    QString effectiveStrategy;
    if (!media_view::buildMediaOpenRequest(serverIp, *keyHex, stream, serverWantsPic,
                                           serverWantsSound && !userLocalSoundMuted_, req,
                                           effectiveStrategy)) {
        qCWarning(lcMediaSupervisor) << "malformed screen stream offer from" << pcId;
        return false;
    }

    QPointer<MediaPipelineSupervisor> self(this);
    const std::uint32_t openedStreamId = stream.id;
    const bool opened =
        viewer_->open(req, [self, pcId, openedStreamId](source::screen::MediaStopCause cause) {
            if (self == nullptr) { return; }
            QMetaObject::invokeMethod(
                self,
                [self, pcId, openedStreamId, cause] {
                    if (self != nullptr && !self->shuttingDown_) {
                        emit self->audioSystemStopped(pcId, openedStreamId, cause);
                    }
                },
                Qt::QueuedConnection);
        });
    if (!opened) {
        qCWarning(lcMediaSupervisor) << "viewer open failed for" << pcId << "stream" << stream.id;
        return false;
    }

    activeViewerPcId_ = pcId;
    activeStreamId_ = stream.id;
    activeHasPicture_ = serverWantsPic;
    activeHasSound_ = serverWantsSound;
    telemetry_ = {};
    telemetry_.lastFrameShownUs = steadyNowUs();
    telemetry_.videoWidth = stream.video.has_value() ? stream.video->width : 0;
    telemetry_.videoHeight = stream.video.has_value() ? stream.video->height : 0;
    telemetry_.videoFps = stream.video.has_value() ? stream.video->fps : 0;
    telemetry_.videoCodec = stream.video.has_value() ? stream.video->codec : QString();
    telemetry_.captureStrategy = std::move(effectiveStrategy);
    telemetry_.hdrActive = req.offer.hdr10;
    lossHistory_.clear();
    lastTelemetryEmitMs_ = 0;
    lastSilentRegetMs_ = 0;
    if (serverWantsSound) { mutedLocally_ = false; }
    if (optionalState != nullptr) { publishViewerMetadata(pcId, *optionalState); }

    if (serverWantsPic) {
        playWindowOpen_ = true;
        playWindowPcId_ = pcId;
        smtcPausedPcId_.clear();
    } else if (playWindowPcId_ == pcId) {
        playWindowOpen_ = false;
        playWindowPcId_.clear();
    }
    startViewerPoll();
    return true;
}

void MediaPipelineSupervisor::stopActiveViewer(bool closePlayWin) {
    if (viewer_ != nullptr) { viewer_->stopStream(); }
    stopViewerPoll();
    activeViewerPcId_.clear();
    activeStreamId_ = 0U;
    activeHasPicture_ = false;
    activeHasSound_ = false;
    telemetry_ = {};
    lossHistory_.clear();
    lastTelemetryEmitMs_ = 0;
    mutedLocally_ = false;
    userLocalSoundMuted_ = false;
    if (closePlayWin) {
        playWindowOpen_ = false;
        playWindowPcId_.clear();
    }
}

void MediaPipelineSupervisor::stopVideoPipelineOnly() {
    if (viewer_ != nullptr) { viewer_->stopVideoPipelineOnly(); }
    activeHasPicture_ = false;
    telemetry_.hasFirstFrame = false;
    telemetry_.videoWidth = 0;
    telemetry_.videoHeight = 0;
}

void MediaPipelineSupervisor::closeForQuit() {
    if (shuttingDown_) { return; }
    shuttingDown_ = true;
    stopViewerPoll();
    setMoonlightActive(false);
    if (viewer_ != nullptr) { viewer_->close(); }
    activeViewerPcId_.clear();
    activeStreamId_ = 0U;
    activeHasPicture_ = false;
    activeHasSound_ = false;
    playWindowOpen_ = false;
    playWindowPcId_.clear();
    smtcPausedPcId_.clear();
    if (smtc_ != nullptr) { smtc_->detach(); }
    if (displayAwakeHeld_) {
        displayAwakeHeld_ = false;
        if (displayWake_ != nullptr) { displayWake_->setDisplayAwake(false); }
    }
}

void MediaPipelineSupervisor::openPlayWindowFor(const QString& pcId) {
    smtcPausedPcId_.clear();
    playWindowOpen_ = true;
    playWindowPcId_ = pcId;
    telemetry_.hasFirstFrame = false;
    telemetry_.viewerStalled = false;
    telemetry_.cannotCapture = false;
}

void MediaPipelineSupervisor::clearPlayWindow(const QString& pcId) {
    if (pcId.isEmpty() || playWindowPcId_ == pcId) {
        playWindowOpen_ = false;
        playWindowPcId_.clear();
    }
}

void MediaPipelineSupervisor::setPlayWindowState(bool visible, bool minimized) {
    if (playWindowVisible_ == visible && playWindowMinimized_ == minimized) { return; }
    playWindowVisible_ = visible;
    playWindowMinimized_ = minimized;
    updateDisplayAwake();
}

void MediaPipelineSupervisor::setUserLocalSoundMuted(const QString& pcId, bool muted) {
    if (pcId.isEmpty() || shuttingDown_ || userLocalSoundMuted_ == muted) { return; }
    userLocalSoundMuted_ = muted;
    if (holdsViewerFor(pcId) && viewer_ != nullptr) {
        viewer_->setSound(activeHasSound_ && !userLocalSoundMuted_);
    }
    emit changed();
}

void MediaPipelineSupervisor::setViewerSoundEnabled(const QString& pcId, bool on) {
    if (holdsViewerFor(pcId) && viewer_ != nullptr) { viewer_->setSound(on); }
}

void MediaPipelineSupervisor::clearSmtcPausedIf(const QString& pcId) {
    if (pcId.isEmpty() || smtcPausedPcId_ == pcId) { smtcPausedPcId_.clear(); }
}

QString MediaPipelineSupervisor::soundAlonePcId() const {
    return (!activeHasPicture_ && activeHasSound_ && !activeViewerPcId_.isEmpty())
               ? activeViewerPcId_
               : QString();
}

QString MediaPipelineSupervisor::soundAlonePcName() const {
    const QString pcId = soundAlonePcId();
    if (pcId.isEmpty()) { return {}; }
    return transport_ != nullptr ? transport_->pcLabelFor(pcId) : pcId;
}

void MediaPipelineSupervisor::updateSmtcState() {
    if (smtc_ == nullptr) { return; }
    const bool playingAlone = !activeHasPicture_ && activeHasSound_ && !activeViewerPcId_.isEmpty();
    const bool pausedAlone = !playingAlone && !playWindowOpen_ && !smtcPausedPcId_.isEmpty() &&
                             transport_ != nullptr &&
                             transport_->pcIsLiveAndGranted(smtcPausedPcId_);
    if (!playingAlone && !pausedAlone) { smtcPausedPcId_.clear(); }
    smtc_->setState(playingAlone || pausedAlone, playingAlone, smtcTitle_.toStdWString());
}

void MediaPipelineSupervisor::updateDisplayAwake() {
    const bool wantAwake = playWindowOpen_ && playWindowVisible_ && !playWindowMinimized_ &&
                           dish::screen::shouldHoldDisplayAwakeForScreen(
                               activeHasPicture_, telemetry_.lastFrameShownUs, steadyNowUs());
    if (wantAwake == displayAwakeHeld_) { return; }
    displayAwakeHeld_ = wantAwake;
    if (displayWake_ != nullptr) { displayWake_->setDisplayAwake(wantAwake); }
}

void MediaPipelineSupervisor::updateSoundAloneState() {
    const QString pcId = soundAlonePcId();
    const QString pcName = soundAlonePcName();
    if (pcId == lastSoundAlonePcId_ && pcName == lastSoundAlonePcName_) { return; }
    lastSoundAlonePcId_ = pcId;
    lastSoundAlonePcName_ = pcName;
    emit soundAloneChanged();
}

PlayWindowView MediaPipelineSupervisor::playWindowView(const ScreenSessionRegistry& registry,
                                                       const QString& activeV8PcId,
                                                       const QString& activeV8StreamId,
                                                       const QString& activeV8AudioRoute,
                                                       const QString& activeV8AudioSource) const {
    PlayWindowView snap;
    snap.open = playWindowOpen_;
    snap.pcId = playWindowPcId_;
    if (!playWindowOpen_ || playWindowPcId_.isEmpty()) { return snap; }

    snap.hasFirstFrame = telemetry_.hasFirstFrame;
    snap.viewerStalled = telemetry_.viewerStalled;
    snap.cannotCapture = telemetry_.cannotCapture;
    snap.mutedLocally = mutedLocally_;
    snap.userLocalSoundMuted = userLocalSoundMuted_;
    snap.audioReceiving = activeHasSound_ && activeViewerPcId_ == playWindowPcId_;
    snap.soundPlaying = telemetry_.soundPlaying;
    snap.soundChannels = telemetry_.soundChannels;
    snap.soundWaitingFrames = telemetry_.soundWaitingFrames;
    snap.soundWantedFrames = telemetry_.soundWantedFrames;
    snap.soundEnginePeriodFrames = telemetry_.soundEnginePeriodFrames;
    snap.soundUsedAudioClient3 = telemetry_.soundUsedAudioClient3;
    snap.soundUnderruns = telemetry_.soundUnderruns;
    if (viewer_ != nullptr && viewer_->isBound()) {
        snap.soundOutputDeviceName = QString::fromStdString(viewer_->activeAudioEndpointName());
        snap.soundOutputDeviceChannels = static_cast<int>(viewer_->activeAudioEndpointChannels());
    }
    if (snap.soundOutputDeviceChannels <= 0 && viewer_ != nullptr) {
        snap.soundOutputDeviceChannels = viewer_->probeTargetDisplay(targetPlayHwnd_).audioChannels;
    }
    snap.v8AudioRoute = activeV8AudioRoute;
    snap.v8AudioSource = activeV8AudioSource;
    snap.videoWidth = telemetry_.videoWidth;
    snap.videoHeight = telemetry_.videoHeight;
    snap.videoFps = telemetry_.videoFps;
    snap.codec = telemetry_.videoCodec;
    snap.captureStrategy = telemetry_.captureStrategy;
    snap.latencyUs = telemetry_.latencyUs;
    snap.roundTripUs = telemetry_.roundTripUs;
    snap.decodeUs = telemetry_.decodeUs;
    snap.bitsPerSecond = telemetry_.bitsPerSecond;
    snap.hasLossSample = telemetry_.hasLossSample;
    snap.lossPercent = telemetry_.lossPercent;
    snap.hdrActive = telemetry_.hdrActive;
    media_view::enrichPlayWindowView(snap, registry, transport_, activeV8PcId, activeV8StreamId);
    return snap;
}

dish::screen::ScreenTelemetrySnapshot MediaPipelineSupervisor::telemetrySnapshot() const {
    return viewer_ != nullptr ? viewer_->telemetrySnapshot()
                              : dish::screen::ScreenTelemetrySnapshot{};
}

void MediaPipelineSupervisor::setMoonlightActive(bool active) {
    moonlightActive_ = active;
    if (!active) { moonlightHadFirstFrame_ = false; }
    if (scheduler_ == nullptr) { return; }
    if (active) {
        if (moonlightStatsTimer_ == ports::kInvalidTimerHandle) {
            QPointer<MediaPipelineSupervisor> self(this);
            moonlightStatsTimer_ = scheduler_->scheduleRepeating(kMoonlightStatsTickMs, [self] {
                if (self != nullptr) { self->onMoonlightTimerTick(); }
            });
        }
    } else if (moonlightStatsTimer_ != ports::kInvalidTimerHandle) {
        scheduler_->cancel(moonlightStatsTimer_);
        moonlightStatsTimer_ = ports::kInvalidTimerHandle;
    }
}

MoonlightMediaCountersView
MediaPipelineSupervisor::moonlightMediaCounters(const QString& hostId) const {
    MoonlightMediaCountersView out;
    if (moonlight_ == nullptr || hostId.isEmpty()) { return out; }
    const auto* session = moonlight_->activeMediaSession();
    if (session == nullptr || session->mediaCounters() == nullptr) { return out; }
    const auto* c = session->mediaCounters();
    out.valid = true;
    out.decodeUs =
        static_cast<std::uint64_t>(c->decode10us.load(std::memory_order_relaxed)) * 10ULL;
    out.bitsPerSecond =
        static_cast<std::uint64_t>(c->bitsPerSecond.load(std::memory_order_relaxed));
    out.shownPerSecond = static_cast<int>(c->shownPerSecond.load(std::memory_order_relaxed));
    return out;
}

void MediaPipelineSupervisor::triggerAudioSystemStoppedForTest(
    const QString& pcId, std::uint32_t streamId, source::screen::MediaStopCause cause) {
    if (!shuttingDown_) { emit audioSystemStopped(pcId, streamId, cause); }
}

void MediaPipelineSupervisor::startViewerPoll() {
    if (scheduler_ == nullptr || viewerPollTimer_ != ports::kInvalidTimerHandle) { return; }
    QPointer<MediaPipelineSupervisor> self(this);
    viewerPollTimer_ = scheduler_->scheduleRepeating(kViewerPollIntervalMs, [self] {
        if (self != nullptr) { self->onViewerPollTick(); }
    });
}

void MediaPipelineSupervisor::stopViewerPoll() {
    if (scheduler_ != nullptr && viewerPollTimer_ != ports::kInvalidTimerHandle) {
        scheduler_->cancel(viewerPollTimer_);
        viewerPollTimer_ = ports::kInvalidTimerHandle;
    }
}

void MediaPipelineSupervisor::onMoonlightTimerTick() {
    if (!moonlightActive_ || moonlight_ == nullptr) {
        setMoonlightActive(false);
        return;
    }
    const auto* sink = moonlight_->activeMediaVideoSink();
    if (sink != nullptr && sink->hasFrame() && !moonlightHadFirstFrame_) {
        moonlightHadFirstFrame_ = true;
        emit firstMoonlightFrameReady();
    }
    emit statsTick();
}

void MediaPipelineSupervisor::onViewerPollTick() {
    if (shuttingDown_ || viewer_ == nullptr || activeStreamId_ == 0U ||
        activeViewerPcId_.isEmpty()) {
        stopViewerPoll();
        return;
    }

    const std::uint64_t nowUs = steadyNowUs();
    const std::int64_t curMs = nowMs();
    const source::screen::MediaViewerReading reading = viewer_->read();
    const QString pcId = activeViewerPcId_;
    const media_view::PollDelta delta =
        media_view::applyViewerReading(telemetry_, lossHistory_, reading, curMs, nowUs);
    if (delta.firstFrameJustArrived) { emit firstFrameClearedSettingsTransients(); }

    if (activeHasPicture_ && reading.decoderSpent) {
        emit decoderSpent(pcId);
        return;
    }
    if (reading.phase == source::screen::MediaViewerPhase::Ended) {
        emit streamEnded(pcId, activeStreamId_, static_cast<std::uint8_t>(reading.endReason));
        return;
    }
    if (reading.phase == source::screen::MediaViewerPhase::Silent &&
        (lastSilentRegetMs_ == 0 || (curMs - lastSilentRegetMs_) >= kSilentRegetCooldownMs)) {
        lastSilentRegetMs_ = curMs;
        emit streamSilent(pcId);
    }

    updateDisplayAwake();
    const bool telemetryDue =
        delta.telemetryMoved &&
        (lastTelemetryEmitMs_ == 0 || (curMs - lastTelemetryEmitMs_) >= kTelemetryEmitIntervalMs);
    if (delta.stateMoved) { emit changed(); }
    if (telemetryDue) {
        lastTelemetryEmitMs_ = curMs;
        emit statsTick();
    }
}

void MediaPipelineSupervisor::publishViewerMetadata(const QString& pcId,
                                                    const models::ScreenStateDto& state) {
    if (viewer_ == nullptr) { return; }
    viewer_->setStreamMetadata(media_view::buildStreamMetadata(pcId, state, transport_));
}

} // namespace dish::composer
