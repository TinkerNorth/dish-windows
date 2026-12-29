// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Runtime Protocol 6 screen, sound, and app session coordinator.
// Owns per-PC screen state, remembered grant visibility, 2 s Cast-target
// polling (active only while the Show on picker is open), the single lazy
// ScreenViewer (UDP media lane + Media Foundation / D3D11 decoder + WASAPI audio output),
// 10-minute still-picture display-wake lapse, Windows SMTC for standalone
// sound, headphone-unplug audio stop, D-94 Play window state, and auto-bind
// orchestration on play. Main-thread QObject inside dish_core.

#pragma once

#include "Models/Models.h"
#include "core/screen/ScreenDecisions.h"
#include "core/screen/ScreenTelemetry.h"
#include "core/screen/StreamQuickSettings.h"
#include "source/screen/ScreenMediaControls.h"
#include "source/screen/ScreenViewer.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

class QTimer;

namespace dish::net {
class ConnectionStore;
class WifiConnection;
class WifiConnectionManager;
} // namespace dish::net

namespace dish::source::screen {

struct PcScreenSnapshot {
    QString pcId;
    bool visibleInSession = false;
    bool hasLiveState = false;
    models::ScreenStateDto liveState;
    QList<models::ScreenAppDto> rememberedApps;
    std::optional<QString> pendingAppId;
    std::optional<dish::screen::EndReason> localPictureEnding;
    bool closingApp = false;
    QString closingAppId;
    bool appStillRunning = false;
    QString stillRunningAppId;
    QString stillRunningAppName;
    bool holdsViewer = false;
    QList<models::CastTargetDto> castTargets;
    bool castTargetsSearching = false;
    QString tvOverlayMode = QStringLiteral("intro");
};

struct PlayWindowSnapshot {
    bool open = false;
    QString pcId;
    QString appId;
    QString appKind;
    QString appName;
    bool appStarting = false;
    bool hasFirstFrame = false;
    bool viewerStalled = false;
    bool cannotCapture = false;
    bool closingApp = false;
    bool stillRunningTransient = false;
    bool appStillRunning = false;
    QString stillRunningAppId;
    QString stillRunningAppName;
    bool soundFailedTransient = false;
    bool soundOffTransient = false;
    bool applyingSettings = false;
    bool switchingSettings = false;
    QString reconfigureNotice;
    bool mutedLocally = false;
    bool userLocalSoundMuted = false;
    bool audioReceiving = false;
    bool soundPlaying = false;
    int soundChannels = 0;
    int soundCapturedChannels = 0;
    int soundBitrateKbps = 0;
    QString soundStrategyActive;
    bool soundStrategyLockedByHost = false;
    bool soundRecovering = false;
    QString soundOutputDeviceName;
    int soundOutputDeviceChannels = 0;
    QString v8AudioRoute;
    QString v8AudioSource;
    double hostSoundPeriodMs = 0.0;
    int soundWaitingFrames = 0;
    int soundWantedFrames = 0;
    int soundEnginePeriodFrames = 0;
    bool soundUsedAudioClient3 = false;
    int soundUnderruns = 0;
    QString audioPlace;
    QString audioCastName;
    dish::screen::PlaceKind audioOn = dish::screen::PlaceKind::None;
    dish::screen::AudioRoute audioRoute = dish::screen::AudioRoute::None;
    bool hostSoundSupported = true;
    int videoWidth = 0;
    int videoHeight = 0;
    int videoFps = 0;
    QString codec;
    QString captureStrategy;
    std::uint64_t latencyUs = dish::screen::kUnknownUs;
    std::uint64_t roundTripUs = dish::screen::kUnknownUs;
    std::uint64_t decodeUs = dish::screen::kUnknownUs;
    std::uint64_t bitsPerSecond = 0U;
    bool hasLossSample = false;
    double lossPercent = 0.0;
    bool hdrActive = false;
    // Protocol 8 multi-stream metadata for the active Play window.
    bool multiStream = false;
    QString myRole;
    QString myStreamId;
    QString myInputPolicy;
    int activeViewerCount = 1;
};

struct AutoBindResult {
    QStringList slotIds;
    QStringList slotNames;
};

class ScreenSessionCoordinator : public QObject {
    Q_OBJECT
  public:
    using DisplayAwakeCallback = std::function<void(bool awake)>;
    using AutoBindCallback = std::function<AutoBindResult(const QString& pcId)>;
    using SettingsResolver = std::function<dish::screen::ResolvedStreamSettings(
        const QString& pcId, const QString& appId, const dish::screen::DisplayProbeInfo& display)>;

    ScreenSessionCoordinator(net::WifiConnectionManager* wifi, net::ConnectionStore* store,
                             QObject* parent = nullptr);
    ~ScreenSessionCoordinator() override;

    ScreenSessionCoordinator(const ScreenSessionCoordinator&) = delete;
    ScreenSessionCoordinator& operator=(const ScreenSessionCoordinator&) = delete;

    void setDisplayAwakeCallback(DisplayAwakeCallback cb) { displayAwakeCb_ = std::move(cb); }
    void setAutoBindCallback(AutoBindCallback cb) { autoBindCb_ = std::move(cb); }
    void setSettingsResolver(SettingsResolver fn) { settingsResolver_ = std::move(fn); }
    void setTargetPlayWindow(void* hwnd) noexcept { targetPlayHwnd_ = hwnd; }
    void* targetPlayWindow() const noexcept { return targetPlayHwnd_; }

    // Binds Windows SMTC to the application's top-level HWND. Passing nullptr
    // detaches cleanly.
    void attachSmtcWindow(void* hwnd);
    void setSmtcTitle(const QString& title);

    // Exposes the lazy ScreenViewer's ScreenVideoSink to the exe's
    // ScreenVideoItem via ChromeBridge. Null until the first stream is opened.
    ScreenVideoSink* videoSink() const noexcept;

    // ── Read snapshots ───────────────────────────────────────────────────────
    bool isVisibleInSession(const QString& pcId) const;
    PcScreenSnapshot snapshotFor(const QString& pcId) const;
    PlayWindowSnapshot playWindowSnapshot() const;
    dish::screen::ScreenTelemetrySnapshot telemetrySnapshot() const;

    bool playWindowOpen() const noexcept { return playWindowOpen_; }
    bool hasActiveScreenOrSound() const noexcept {
        return playWindowOpen_ || activeHasPicture_ || activeHasSound_;
    }
    // Non-empty ONLY when holding standalone sound without showing the picture
    // here (drives Win32TrayIcon's "Sound on <PC>" + "Stop playing the sound").
    QString soundAlonePcName() const;
    QString soundAlonePcId() const;

    // ── User actions (D-91 & D-94) ───────────────────────────────────────────
    void playApp(const QString& pcId, const QString& appId);
    void playAppOnCast(const QString& pcId, const QString& appId, const QString& targetId);
    void showHere(const QString& pcId);
    void showOnCast(const QString& pcId, const QString& targetId);
    void stopPicture(const QString& pcId);
    void closePlayWindow();
    void setSoundHere(const QString& pcId, bool on);
    void setSoundWithScreen(const QString& pcId);
    void setSoundOff(const QString& pcId);
    void setLocalSoundMuted(const QString& pcId, bool muted);
    void stopBackgroundSound();
    void closeApp(const QString& pcId, const QString& appId, bool force = false);
    void dismissStillRunningBanner(const QString& pcId);
    // Clears buffered tile press(es); empty `pcId` cancels all pending presses
    // (called when leaving Home).
    void cancelPendingPlay(const QString& pcId = QString());

    // Tracks Play window visibility & minimization (suspends display-wake hold
    // while minimized/hidden while keeping picture streaming live).
    void setPlayWindowState(bool visible, bool minimized);
    // Tracks main window visibility (delivers deferred background sound-ended
    // notices within 10 minutes when the main window returns).
    void setMainWindowVisible(bool visible);
    // Enables 2 s Cast-target polling ONLY while the Show on picker is open.
    void setTargetPickerOpen(const QString& pcId, bool open);

    // D-103 live mid-stream Quick Settings application via POST /api/screen
    // { keep, quickSettings } (Fast Path 1/2/3).
    void applyLiveQuickSettings(const QString& pcId,
                                const dish::screen::ResolvedStreamSettings& resolved,
                                dish::screen::LiveApplyPath path);
    void sendLegacyQuickSettingsPost(const QString& pcId,
                                     const dish::screen::ResolvedStreamSettings& resolved,
                                     dish::screen::LiveApplyPath path, bool soundAlone);
    void setReconfigureNotice(const QString& pcId, const QString& notice);

    // ── Protocol 8: Multi-Stream & TV Overlay control plane ──────────────────
    bool speaksMultiStreamV8(const QString& pcId) const;
    void refreshDisplays(const QString& pcId);
    void refreshRosterV8(const QString& pcId);
    void createStreamV8(const QString& pcId, const QString& mode, const QString& displayId,
                        const QString& targetStreamId, const QString& appId = QString());
    void leaveStreamV8(const QString& pcId, bool stopApp = false);
    void setAudioRouteV8(const QString& pcId, const QString& v8Route,
                         const QString& audioSource = QString());
    void setStreamInputPolicyV8(const QString& pcId, const QString& streamId,
                                const QString& inputPolicy);
    void setRosterPanicMuteV8(const QString& pcId, bool paused);
    void removeViewerStreamV8(const QString& pcId, const QString& streamId);
    void setTvOverlayMode(const QString& pcId, const QString& mode);

    // System sleep / Modern Standby / Win+L lifecycle hooks.
    void pauseForSleep();
    void resumeFromSleep();

    // Best-effort graceful stop of picture & sound on application quit. When
    // `onDone` is supplied, invokes it once the stop POST finishes or a bounded
    // quit-flush timeout elapses.
    void shutdownForQuit(std::function<void()> onDone = {});

  signals:
    void changed();
    // 2 Hz isolated live telemetry & audio health tick (zero coarse screenStateChanged churn).
    void statsChanged();
    void videoSinkChanged();
    void soundAloneChanged();
    void raisePlayWindowRequested();
    void autoBindCompleted(const QString& pcId, const QString& pcLabel, const QStringList& slotIds,
                           const QStringList& slotNames, bool pictureOpensHere);
    void soundEndingNotice(const QString& pcId, const QString& pcLabel, int noticeKind);
    void castTargetGone(const QString& pcId, const QString& targetId, const QString& targetName);
    void multiStreamError(const QString& pcId, const QString& code, const QString& message,
                          const QString& fallbackAttachDisplayId);

  private:
    friend class ScreenSessionCoordinatorTestAccess;

    struct PcEntry {
        bool visibleInSession = false;
        std::uint64_t lastSessionRevision = 0U;
        std::optional<models::ScreenStateDto> liveState;
        QList<models::ScreenAppDto> rememberedApps;
        std::optional<QString> pendingAppId;
        std::optional<dish::screen::EndReason> localPictureEnding;
        std::int64_t localEndingSetMs = 0;
        std::uint32_t lastSeenSoundEndedEpoch = 0U;
        bool closingApp = false;
        QString closingAppId;
        std::int64_t closingStartedMs = 0;
        QString stillRunningAppId;
        QString stillRunningAppName;
        bool fetchInFlight = false;
        bool fetchQueued = false;
        int writesInFlight = 0;
        bool orphanCleanupSent = false;
        QList<models::CastTargetDto> castTargets;
        bool castTargetsSearching = false;
        QString tvOverlayMode = QStringLiteral("intro");
    };

    enum class WritePurpose : std::uint8_t {
        Generic,
        PlayApp,
        ShowHere,
        ShowOnCast,
        StopPicture,
        SoundToggle,
        ApplyQuickSettings,
        ReconcileOrphan,
        SwitchAway,
    };

    std::int64_t nowMs() const;
    static std::int64_t steadyNowMs() noexcept;
    static std::uint64_t steadyNowUs() noexcept;
    static QString acceptLanguageHeader();
    QString pcLabelFor(const QString& pcId) const;
    bool pcIsLiveAndGranted(const QString& pcId) const;
    bool holdsViewerFor(const QString& pcId) const;
    dish::screen::ScreenWriteContext writeContextFor(const QString& pcId) const;

    bool ensureViewer();
    std::optional<models::ViewerDto> buildViewerDto(const QString& pcId = QString());
    bool openOrUpdateViewerFromOffer(const QString& pcId, const models::ScreenStreamDto& stream,
                                     bool serverWantsPic, bool serverWantsSound,
                                     const models::ScreenStateDto* optionalState);
    void tryResumePendingSleepSession(const QString& pcId);
    void seedRememberedGrants();
    void syncConnectionsFromPool();
    void onScreenGrantChanged(const QString& pcId);
    void onScreenStateEpochChanged(const QString& pcId, std::uint32_t epoch);
    void requestScreenState(const QString& pcId);
    void applyScreenStateReply(const QString& pcId, const models::ScreenStateDto& state,
                               WritePurpose purpose, const QString& requestedTarget);
    void handleScreenErrorReply(const QString& pcId, const models::ScreenStateDto& state,
                                WritePurpose purpose, const QString& requestedTarget);
    void reconcileViewerForState(const QString& pcId, const models::ScreenStateDto& state);
    void stopActiveViewer(bool closePlayWin);
    void stopOtherPcMediaBeforeTaking(const QString& nextPcId);
    bool sendDeltaWrite(const QString& pcId, const dish::screen::ScreenDeltaWrite& delta,
                        WritePurpose purpose, const QString& requestedTarget = QString());
    void executePendingPlayIfReady(const QString& pcId);
    void triggerAutoBind(const QString& pcId, bool pictureOpensHere);

    void onAudioSystemStopped(const QString& pcId, std::uint32_t streamId,
                              ScreenAudioOutput::StopCause cause);
    void onSmtcPlayPressed();
    void onSmtcPausePressed();
    void onViewerPollTick();
    void onCastPollTick();
    void onTransientTimerTimeout();

    void updateSmtcState();
    void updateDisplayAwake(std::uint64_t nowUs);
    void updateSoundAloneState();
    void armTransient(std::int64_t& slotUntilMs, std::int64_t curMs);
    void setLocalPictureEnding(PcEntry& entry, dish::screen::EndReason reason, std::int64_t curMs);
    void scheduleNextTransient(std::int64_t curMs);
    void clearAwaitingRestart();
    void handleRestartRetryTimeout(std::int64_t curMs);
    void emitOrDeferSoundNotice(const QString& pcId, dish::screen::SoundEndingNotice notice);
    bool expireLocalEndings(std::int64_t curMs);
    void clearPcLiveState(const QString& pcId, bool clearPending);
    void publishViewerMetadata(const QString& pcId, const models::ScreenStateDto& state);

    net::WifiConnectionManager* wifi_ = nullptr;
    net::ConnectionStore* store_ = nullptr;
    DisplayAwakeCallback displayAwakeCb_;
    AutoBindCallback autoBindCb_;
    SettingsResolver settingsResolver_;
    void* targetPlayHwnd_ = nullptr;

    QHash<QString, PcEntry> entries_;
    std::unique_ptr<ScreenViewer> viewer_;
    std::vector<models::ViewerVideoDto> probedVideoCaps_;
    bool videoCapsProbed_ = false;
    ScreenMediaControls smtc_;
    QString smtcTitle_ = QStringLiteral("PC sound");
    QString smtcPausedPcId_;

    QString activeViewerPcId_;
    std::uint32_t activeStreamId_ = 0U;
    bool activeHasPicture_ = false;
    bool activeHasSound_ = false;
    QString activeV8PcId_;
    QString activeV8StreamId_;
    std::int64_t activeV8CreatedAtMs_ = 0;
    bool activeV8HasVideo_ = false;
    bool activeV8HasAudio_ = false;
    QString activeV8AudioRoute_;
    QString activeV8AudioSource_;
    bool playWindowOpen_ = false;
    QString playWindowPcId_;
    bool playWindowVisible_ = false;
    bool playWindowMinimized_ = false;
    bool mainWindowVisible_ = true;
    bool displayAwakeHeld_ = false;
    QString lastSoundAlonePcId_;
    QString lastSoundAlonePcName_;
    QString sleepResumePcId_;
    bool sleepResumeHadPicture_ = false;
    bool sleepResumeHadSound_ = false;
    bool sleepResumeWasV8_ = false;
    std::int64_t sleepResumeRequestedAtMs_ = 0;

    bool hasFirstFrame_ = false;
    int videoWidth_ = 0;
    int videoHeight_ = 0;
    int videoFps_ = 0;
    QString videoCodec_;
    QString captureStrategy_;
    std::uint64_t latencyUs_ = dish::screen::kUnknownUs;
    std::uint64_t roundTripUs_ = dish::screen::kUnknownUs;
    std::uint64_t decodeUs_ = dish::screen::kUnknownUs;
    std::uint64_t bitsPerSecond_ = 0U;
    bool hasLossSample_ = false;
    double lossPercent_ = 0.0;
    struct LossSample {
        std::int64_t atMs = 0;
        std::uint64_t shown = 0U;
        std::uint64_t lost = 0U;
    };
    std::deque<LossSample> lossHistory_;
    std::int64_t lastTelemetryEmitMs_ = 0;
    bool mutedLocally_ = false;
    bool userLocalSoundMuted_ = false;
    bool soundPlaying_ = false;
    int soundChannels_ = 0;
    int soundWaitingFrames_ = 0;
    int soundWantedFrames_ = 0;
    int soundEnginePeriodFrames_ = 0;
    bool soundUsedAudioClient3_ = false;
    int soundUnderruns_ = 0;
    bool hdrActive_ = false;
    bool viewerStalled_ = false;
    bool cannotCapture_ = false;
    std::uint64_t lastSinkFrameUs_ = 0ULL;
    std::uint64_t lastFrameShownUs_ = 0ULL;
    std::int64_t lastSilentRegetMs_ = 0;

    std::int64_t stillRunningUntilMs_ = 0;
    std::int64_t soundFailedUntilMs_ = 0;
    std::int64_t soundOffUntilMs_ = 0;
    std::int64_t applyingSettingsUntilMs_ = 0;
    std::int64_t switchingSettingsUntilMs_ = 0;
    QString reconfigureNotice_;
    std::int64_t reconfigureNoticeUntilMs_ = 0;

    QString awaitingRestartPcId_;
    std::uint32_t awaitingRestartOldStreamId_ = 0U;
    int restartRetryCount_ = 0;
    std::int64_t nextRestartRetryMs_ = 0;

    std::function<std::int64_t()> clockMsOverride_;

    struct DeferredSoundNotice {
        QString pcId;
        dish::screen::SoundEndingNotice notice = dish::screen::SoundEndingNotice::None;
        std::int64_t setAtMs = 0;
    };
    std::optional<DeferredSoundNotice> deferredSoundNotice_;

    QString targetPickerPcId_;
    QTimer* viewerPollTimer_ = nullptr;
    QTimer* castPollTimer_ = nullptr;
    QTimer* transientTimer_ = nullptr;
    bool shuttingDown_ = false;
};

} // namespace dish::source::screen
