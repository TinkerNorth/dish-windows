// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Owns the lazy Protocol 6/8 media viewer port (UDP media lane + decoder +
// WASAPI audio), offer construction, 4 Hz viewer polling + 2 s loss window +
// 2 Hz isolated statsTick, Moonlight 2 Hz counters, Windows SMTC controls,
// WASAPI audio-stop notifications, and 10-minute display-wake hold.
// Purely typed: zero QVariant*, zero QtGui/QtNetwork/qml/.

#pragma once

#include "Models/ScreenModels.h"
#include "composer/MediaViewBuilder.h"
#include "composer/MultiStreamTypes.h"
#include "core/ports/IClock.h"
#include "core/screen/ScreenTelemetry.h"
#include "core/screen/StreamQuickSettings.h"
#include "source/screen/IScreenMediaViewerPort.h"

#include <QObject>
#include <QString>

#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <vector>

namespace dish::net {
class MoonlightManager;
} // namespace dish::net

namespace dish::source::screen {
class IScreenControlTransport;
} // namespace dish::source::screen

namespace dish::composer {

class ScreenSessionRegistry;

class MediaPipelineSupervisor : public QObject {
    Q_OBJECT

  public:
    static constexpr int kViewerPollIntervalMs = 250;
    static constexpr int kMoonlightStatsTickMs = 500;

    MediaPipelineSupervisor(source::screen::IScreenControlTransport* transport,
                            std::unique_ptr<source::screen::IScreenMediaViewerPort> viewer,
                            std::unique_ptr<source::screen::ISystemMediaControlsPort> smtc,
                            source::screen::IDisplayWakePort* displayWake,
                            net::MoonlightManager* moonlight, ports::IClock* clock,
                            ports::ITimerScheduler* scheduler, QObject* parent = nullptr);
    ~MediaPipelineSupervisor() override;

    MediaPipelineSupervisor(const MediaPipelineSupervisor&) = delete;
    MediaPipelineSupervisor& operator=(const MediaPipelineSupervisor&) = delete;

    // ── Cold-path bindings & hot-path ScreenVideoSink* handoff ───────────────
    void setTargetPlayWindow(void* hwnd) noexcept { targetPlayHwnd_ = hwnd; }
    void* targetPlayWindow() const noexcept { return targetPlayHwnd_; }
    source::screen::ScreenVideoSink* videoSink() const noexcept;
    void attachSmtcWindow(void* hwnd);
    void setSmtcTitle(const QString& title);

    // ── Viewer lifecycle ─────────────────────────────────────────────────────
    bool ensureViewer();
    bool isViewerBound() const noexcept;
    QString viewerTagHex() const;
    bool viewerSoundReady() const;
    dish::screen::DisplayProbeInfo probeTargetDisplay() const;
    std::optional<models::ViewerDto> buildViewerDto(const QString& pcId = QString());

    bool openOrUpdateFromOffer(const QString& pcId, const models::ScreenStreamDto& stream,
                               bool serverWantsPic, bool serverWantsSound,
                               const models::ScreenStateDto* optionalState);
    void stopActiveViewer(bool closePlayWin);
    void stopVideoPipelineOnly();
    void closeForQuit();

    // ── Active session state accessors ───────────────────────────────────────
    QString activeViewerPcId() const { return activeViewerPcId_; }
    std::uint32_t activeStreamId() const noexcept { return activeStreamId_; }
    bool activeHasPicture() const noexcept { return activeHasPicture_; }
    bool activeHasSound() const noexcept { return activeHasSound_; }
    bool holdsViewerFor(const QString& pcId) const noexcept {
        return !activeViewerPcId_.isEmpty() && activeViewerPcId_ == pcId && activeStreamId_ != 0U;
    }

    bool playWindowOpen() const noexcept { return playWindowOpen_; }
    QString playWindowPcId() const { return playWindowPcId_; }
    void openPlayWindowFor(const QString& pcId);
    void clearPlayWindow(const QString& pcId = QString());
    void setPlayWindowState(bool visible, bool minimized);
    bool hasActiveScreenOrSound() const noexcept {
        return playWindowOpen_ || activeHasPicture_ || activeHasSound_;
    }

    void setMutedLocally(bool muted) noexcept { mutedLocally_ = muted; }
    void setUserLocalSoundMuted(const QString& pcId, bool muted);
    void clearUserLocalSoundMuted() noexcept { userLocalSoundMuted_ = false; }
    void setViewerSoundEnabled(const QString& pcId, bool on);
    void markActiveHasPicture(bool hasPic) noexcept { activeHasPicture_ = hasPic; }
    void markActiveHasSound(bool hasSound) noexcept { activeHasSound_ = hasSound; }

    QString smtcPausedPcId() const { return smtcPausedPcId_; }
    void setSmtcPausedPcId(const QString& pcId) { smtcPausedPcId_ = pcId; }
    void clearSmtcPausedIf(const QString& pcId = QString());
    void updateSmtcState();
    void updateDisplayAwake();
    void updateSoundAloneState();

    QString soundAlonePcId() const;
    QString soundAlonePcName() const;

    PlayWindowView playWindowView(const ScreenSessionRegistry& registry,
                                  const QString& activeV8PcId, const QString& activeV8StreamId,
                                  const QString& activeV8AudioRoute,
                                  const QString& activeV8AudioSource) const;
    dish::screen::ScreenTelemetrySnapshot telemetrySnapshot() const;

    // ── Moonlight 2 Hz counters (zero QVariantMap) ───────────────────────────
    void setMoonlightActive(bool active);
    MoonlightMediaCountersView moonlightMediaCounters(const QString& hostId) const;

    // Test hooks for deterministic media-lane transitions.
    void pollViewerOnceForTest() { onViewerPollTick(); }
    void triggerAudioSystemStoppedForTest(const QString& pcId, std::uint32_t streamId,
                                          source::screen::MediaStopCause cause);

  signals:
    void changed();
    void statsTick();
    void firstMoonlightFrameReady();
    void videoSinkChanged();
    void soundAloneChanged();
    void firstFrameClearedSettingsTransients();
    void audioSystemStopped(const QString& pcId, std::uint32_t streamId,
                            dish::source::screen::MediaStopCause cause);
    void smtcPlayRequested();
    void smtcPauseRequested();
    void decoderSpent(const QString& pcId);
    void streamEnded(const QString& pcId, std::uint32_t endedStreamId, std::uint8_t endReasonWire);
    void streamSilent(const QString& pcId);

  private:
    std::int64_t nowMs() const noexcept;
    std::uint64_t steadyNowUs() const noexcept;
    void publishViewerMetadata(const QString& pcId, const models::ScreenStateDto& state);
    void onViewerPollTick();
    void onMoonlightTimerTick();
    void startViewerPoll();
    void stopViewerPoll();

    source::screen::IScreenControlTransport* transport_ = nullptr;
    std::unique_ptr<source::screen::IScreenMediaViewerPort> viewer_;
    std::unique_ptr<source::screen::ISystemMediaControlsPort> smtc_;
    source::screen::IDisplayWakePort* displayWake_ = nullptr;
    net::MoonlightManager* moonlight_ = nullptr;
    ports::IClock* clock_ = nullptr;
    ports::ITimerScheduler* scheduler_ = nullptr;
    ports::TimerHandle viewerPollTimer_ = ports::kInvalidTimerHandle;
    ports::TimerHandle moonlightStatsTimer_ = ports::kInvalidTimerHandle;

    void* targetPlayHwnd_ = nullptr;
    std::vector<models::ViewerVideoDto> probedVideoCaps_;
    bool videoCapsProbed_ = false;
    QString smtcTitle_ = QStringLiteral("PC sound");
    QString smtcPausedPcId_;

    QString activeViewerPcId_;
    std::uint32_t activeStreamId_ = 0U;
    bool activeHasPicture_ = false;
    bool activeHasSound_ = false;
    bool playWindowOpen_ = false;
    QString playWindowPcId_;
    bool playWindowVisible_ = false;
    bool playWindowMinimized_ = false;
    bool displayAwakeHeld_ = false;
    QString lastSoundAlonePcId_;
    QString lastSoundAlonePcName_;

    media_view::LiveTelemetryState telemetry_;
    std::deque<media_view::LossSample> lossHistory_;
    std::int64_t lastTelemetryEmitMs_ = 0;
    bool mutedLocally_ = false;
    bool userLocalSoundMuted_ = false;
    std::int64_t lastSilentRegetMs_ = 0;

    bool moonlightActive_ = false;
    bool moonlightHadFirstFrame_ = false;
    bool shuttingDown_ = false;
};

} // namespace dish::composer
