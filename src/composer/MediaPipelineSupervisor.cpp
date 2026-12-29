// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/MediaPipelineSupervisor.h"

#include "Network/MoonlightManager.h"
#include "Network/MoonlightSession.h"
#include "source/screen/ScreenSessionCoordinator.h"
#include "source/screen/ScreenViewer.h"

#include <QTimer>

#include <atomic>
#include <cstdint>

namespace dish::composer {

namespace {
constexpr int kStatsTickMs = 500; // 2 Hz isolated HUD/audio health tick
} // namespace

MediaPipelineSupervisor::MediaPipelineSupervisor(
    source::screen::ScreenSessionCoordinator* screenCoordinator, net::MoonlightManager* moonlight,
    QObject* parent)
    : QObject(parent), screenCoordinator_(screenCoordinator), moonlight_(moonlight),
      moonlightStatsTimer_(new QTimer(this)) {
    moonlightStatsTimer_->setInterval(kStatsTickMs);
    QObject::connect(moonlightStatsTimer_, &QTimer::timeout, this,
                     &MediaPipelineSupervisor::onMoonlightTimerTick);
    if (screenCoordinator_ != nullptr) {
        QObject::connect(screenCoordinator_,
                         &source::screen::ScreenSessionCoordinator::statsChanged, this,
                         &MediaPipelineSupervisor::statsTick);
    }
}

void MediaPipelineSupervisor::setMoonlightActive(bool active) {
    moonlightActive_ = active;
    if (!active) { moonlightHadFirstFrame_ = false; }
    if (active) {
        if (!moonlightStatsTimer_->isActive()) { moonlightStatsTimer_->start(); }
    } else if (moonlightStatsTimer_->isActive()) {
        moonlightStatsTimer_->stop();
    }
}

void MediaPipelineSupervisor::onMoonlightTimerTick() {
    if (!moonlightActive_ || moonlight_ == nullptr) {
        moonlightStatsTimer_->stop();
        return;
    }
    const auto* sink = moonlight_->activeMediaVideoSink();
    const bool hasFrame = sink != nullptr && sink->hasFrame();
    if (hasFrame && !moonlightHadFirstFrame_) {
        moonlightHadFirstFrame_ = true;
        emit firstMoonlightFrameReady();
    }
    emit statsTick();
}

QVariantMap MediaPipelineSupervisor::moonlightMediaCounters(const QString& hostId) const {
    QVariantMap out;
    if (moonlight_ == nullptr || hostId.isEmpty()) { return out; }
    const auto* session = moonlight_->activeMediaSession();
    if (session == nullptr || session->mediaCounters() == nullptr) { return out; }
    const auto* c = session->mediaCounters();
    out[QStringLiteral("decodeUs")] =
        static_cast<qulonglong>(c->decode10us.load(std::memory_order_relaxed)) * 10ULL;
    out[QStringLiteral("bitsPerSecond")] =
        static_cast<qulonglong>(c->bitsPerSecond.load(std::memory_order_relaxed));
    out[QStringLiteral("shownPerSecond")] =
        static_cast<int>(c->shownPerSecond.load(std::memory_order_relaxed));
    return out;
}

QVariantMap MediaPipelineSupervisor::extractStatsFields(const QVariantMap& playState,
                                                        const QString& pcId) {
    if (!pcId.isEmpty() && playState.value(QStringLiteral("pcId")).toString() != pcId) {
        return {};
    }
    QVariantMap out;
    for (const char* key : {"videoWidth",
                            "videoHeight",
                            "videoFps",
                            "codec",
                            "captureStrategy",
                            "latencyUs",
                            "roundTripUs",
                            "decodeUs",
                            "bitsPerSecond",
                            "hasLossSample",
                            "lossPercent",
                            "audioTelemetryState",
                            "telemetryLine1",
                            "telemetryLine2",
                            "telemetryLine3",
                            "telemetryLine4",
                            "telemetryCompact",
                            "pictureFigures",
                            "soundPlaying",
                            "soundChannels",
                            "soundCapturedChannels",
                            "soundBitrateKbps",
                            "soundStrategyActive",
                            "soundStrategyLockedByHost",
                            "soundRecovering",
                            "soundOutputDeviceName",
                            "soundOutputDeviceChannels",
                            "soundWaitingFrames",
                            "soundWantedFrames",
                            "soundEnginePeriodFrames",
                            "soundUsedAudioClient3",
                            "soundUnderruns",
                            "hdrActive"}) {
        const QString k = QString::fromLatin1(key);
        out[k] = playState.value(k);
    }
    return out;
}

} // namespace dish::composer
