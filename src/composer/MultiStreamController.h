// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure-typed Protocol 6/7/8 screen, sound, Cast, and Multi-Stream command &
// projection coordinator. Coordinates ScreenSessionRegistry,
// MediaPipelineSupervisor, CastTargetPoller, and IScreenControlTransport.
// Zero QVariant*, zero tr(), zero QtGui/QtNetwork/qml/.

#pragma once

#include "composer/MultiStreamTypes.h"
#include "composer/ScreenSessionRegistry.h"
#include "core/reducer/MultiStreamSessionReducer.h"
#include "core/screen/StreamQuickSettings.h"
#include "source/screen/IScreenMediaViewerPort.h"

#include <QObject>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <functional>
#include <vector>

namespace dish::source::screen {
class CastTargetPoller;
class IScreenControlTransport;
} // namespace dish::source::screen

namespace dish::composer {

class MediaPipelineSupervisor;

class MultiStreamController : public QObject {
    Q_OBJECT

  public:
    using AutoBindCallback = std::function<AutoBindResult(const QString& pcId)>;
    using SettingsResolver = std::function<dish::screen::ResolvedStreamSettings(
        const QString& pcId, const QString& appId, const dish::screen::DisplayProbeInfo& display)>;

    MultiStreamController(source::screen::IScreenControlTransport* transport,
                          ScreenSessionRegistry* registry, MediaPipelineSupervisor* media,
                          source::screen::CastTargetPoller* castPoller, QObject* parent = nullptr);

    MultiStreamController(const MultiStreamController&) = delete;
    MultiStreamController& operator=(const MultiStreamController&) = delete;

    void setAutoBindCallback(AutoBindCallback cb) { autoBindCb_ = std::move(cb); }
    void setSettingsResolver(SettingsResolver fn) { settingsResolver_ = std::move(fn); }
    bool hasSettingsResolver() const noexcept { return static_cast<bool>(settingsResolver_); }

    // ── Pure typed read projections ──────────────────────────────────────────
    bool isVisibleInSession(const QString& pcId) const;
    bool speaksMultiStreamV8(const QString& pcId) const;
    bool hasActiveScreenOrSound() const noexcept;
    PcScreenView snapshotFor(const QString& pcId) const;
    PlayWindowView playWindowView() const;
    MultiStreamInfoView multiStreamInfoFor(const QString& pcId, bool isMoonlightHost) const;
    std::vector<CastTargetView> dedupedCastTargetsFor(const QString& pcId,
                                                      bool isMoonlightHost) const;
    dish::reducer::MultiStreamPcState buildReducerState(const QString& pcId, bool isMoonlightHost,
                                                        bool localPlayOpen) const;
    dish::reducer::MultiStreamCtaProjection deriveCtaFor(const QString& pcId, bool isMoonlightHost,
                                                         bool localPlayOpen) const;

    QString activeV8PcId() const { return activeV8PcId_; }
    QString activeV8StreamId() const { return activeV8StreamId_; }
    void clearV8SessionState();

    // ── Protocol 6/7 user actions ────────────────────────────────────────────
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
    void cancelPendingPlay(const QString& pcId = QString());
    void setTargetPickerOpen(const QString& pcId, bool open);
    void setTvOverlayMode(const QString& pcId, const QString& mode);

    // ── D-103 live mid-stream Quick Settings ─────────────────────────────────
    void applyLiveQuickSettings(const QString& pcId,
                                const dish::screen::ResolvedStreamSettings& resolved,
                                dish::screen::LiveApplyPath path);
    void setReconfigureNotice(const QString& pcId, const QString& notice);

    // ── Protocol 8 Multi-Stream actions ──────────────────────────────────────
    void refreshDisplays(const QString& pcId);
    void refreshRoster(const QString& pcId);
    void createStreamV8(const QString& pcId, const QString& mode, const QString& displayId,
                        const QString& targetStreamId, const QString& appId = QString());
    void joinSharedStream(const QString& pcId, const QString& displayId,
                          const QString& targetStreamId);
    void startVirtualDisplayStream(const QString& pcId, const QString& appId);
    void startPhysicalDisplayStream(const QString& pcId, const QString& displayId,
                                    const QString& appId);
    void takeoverStreamAdmin(const QString& pcId, const QString& appId);
    void leaveStreamV8(const QString& pcId, bool stopApp = false);
    void leaveOwnStream(const QString& pcId);
    void setAudioRoute(const QString& pcId, const QString& v8Route,
                       const QString& audioSource = QString());
    void setViewerInputPolicy(const QString& pcId, const QString& streamId,
                              const QString& inputPolicy);
    void setRosterPanicMute(const QString& pcId, bool paused);
    void removeViewerFromStream(const QString& pcId, const QString& streamId);

    void markShuttingDown() noexcept { shuttingDown_ = true; }
    void simulateRestartedEndForTest(const QString& pcId, std::uint32_t endedStreamId);

  signals:
    void changed();
    void raisePlayWindowRequested();
    void autoBindCompleted(const QString& pcId, const QString& pcLabel, const QStringList& slotIds,
                           const QStringList& slotNames,
                           const QList<models::BuiltInPadKind>& slotBuiltInKinds,
                           bool pictureOpensHere);
    void multiStreamError(const QString& pcId, const QString& code, const QString& message,
                          const QString& fallbackAttachDisplayId);

  private:
    void reconcileViewerForState(const QString& pcId, const models::ScreenStateDto& state);
    void stopOtherPcMediaBeforeTaking(const QString& nextPcId);
    bool sendDeltaWrite(const QString& pcId, const dish::screen::ScreenDeltaWrite& delta,
                        ScreenWritePurpose purpose, const QString& requestedTarget = QString());
    void sendLegacyQuickSettingsPost(const QString& pcId,
                                     const dish::screen::ResolvedStreamSettings& resolved,
                                     dish::screen::LiveApplyPath path, bool soundAlone);
    void triggerAutoBind(const QString& pcId, bool pictureOpensHere);
    void onAudioSystemStopped(const QString& pcId, std::uint32_t streamId,
                              source::screen::MediaStopCause cause);
    void onSmtcPlayRequested();
    void onSmtcPauseRequested();
    void onDecoderSpent(const QString& pcId);
    void onStreamEnded(const QString& pcId, std::uint32_t endedStreamId, std::uint8_t reasonWire);
    void syncMediaSideEffects();

    source::screen::IScreenControlTransport* transport_ = nullptr;
    ScreenSessionRegistry* registry_ = nullptr;
    MediaPipelineSupervisor* media_ = nullptr;
    source::screen::CastTargetPoller* castPoller_ = nullptr;
    AutoBindCallback autoBindCb_;
    SettingsResolver settingsResolver_;

    QString activeV8PcId_;
    QString activeV8StreamId_;
    std::int64_t activeV8CreatedAtMs_ = 0;
    bool activeV8HasVideo_ = false;
    bool activeV8HasAudio_ = false;
    QString activeV8AudioRoute_;
    QString activeV8AudioSource_;
    bool shuttingDown_ = false;
};

} // namespace dish::composer
