// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Owns per-PC screen session state, remembered grants, pool/grant/epoch
// synchronization, GET /api/screen coalescing, 8-second Close-app timeout,
// 10-minute local ending expiry, deferred background sound-ended notices,
// and bounded END(Restarted) retry backoff.

#pragma once

#include "Models/ScreenModels.h"
#include "composer/MultiStreamTypes.h"
#include "core/ports/IClock.h"
#include "core/reducer/ScreenRestartBackoff.h"
#include "core/screen/ScreenDecisions.h"
#include "core/screen/ScreenTransientClock.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QString>

#include <cstdint>
#include <functional>
#include <optional>

namespace dish::source::screen {
class CastTargetPoller;
class IScreenControlTransport;
} // namespace dish::source::screen

namespace dish::composer {

class ScreenSessionRegistry : public QObject {
    Q_OBJECT

  public:
    ScreenSessionRegistry(source::screen::IScreenControlTransport* transport,
                          source::screen::CastTargetPoller* castPoller, ports::IClock* clock,
                          ports::ITimerScheduler* scheduler, QObject* parent = nullptr);
    ~ScreenSessionRegistry() override;

    ScreenSessionRegistry(const ScreenSessionRegistry&) = delete;
    ScreenSessionRegistry& operator=(const ScreenSessionRegistry&) = delete;

    static QString acceptLanguageHeader();

    // ── Read accessors ───────────────────────────────────────────────────────
    std::int64_t nowMs() const noexcept;
    std::uint64_t steadyNowUs() const noexcept;
    bool isVisibleInSession(const QString& pcId) const;
    bool speaksMultiStreamV8(const QString& pcId) const;
    PcScreenView snapshotFor(const QString& pcId, bool holdsViewer) const;
    dish::screen::ScreenWriteContext writeContextFor(const QString& pcId, bool holdsViewer,
                                                     std::uint32_t activeStreamId) const;

    const ScreenPcEntry* findEntry(const QString& pcId) const;
    ScreenPcEntry* findMutableEntry(const QString& pcId);
    ScreenPcEntry& ensureEntry(const QString& pcId);

    dish::screen::ScreenTransientClock& transients() noexcept { return transients_; }
    const dish::screen::ScreenTransientClock& transients() const noexcept { return transients_; }
    dish::reducer::ScreenRestartBackoff& restartBackoff() noexcept { return restartBackoff_; }
    const dish::reducer::ScreenRestartBackoff& restartBackoff() const noexcept {
        return restartBackoff_;
    }

    // ── Control-plane sync & queries ─────────────────────────────────────────
    void requestScreenState(const QString& pcId);
    void refreshDisplays(const QString& pcId);
    void refreshRosterV8(const QString& pcId);
    void closeApp(const QString& pcId, const QString& appId, bool force = false);
    void dismissStillRunningBanner(const QString& pcId);
    void cancelPendingPlay(const QString& pcId = QString());
    void setMainWindowVisible(bool visible);
    void setReconfigureNotice(const QString& pcId, const QString& activePlayPcId,
                              const QString& notice);

    // ── Reply & error state transitions ──────────────────────────────────────
    void applyScreenStateReply(const QString& pcId, const models::ScreenStateDto& state,
                               ScreenWritePurpose purpose, const QString& requestedTarget,
                               const QString& activePlayPcId, std::uint32_t activeStreamId);
    void handleScreenErrorReply(const QString& pcId, const models::ScreenStateDto& state,
                                ScreenWritePurpose purpose, const QString& requestedTarget,
                                const QString& activePlayPcId, bool activeHasPicture);

    void setLocalPictureEnding(const QString& pcId, dish::screen::EndReason reason);
    void clearLocalPictureEnding(const QString& pcId);
    void clearPcLiveState(const QString& pcId, bool clearPending);
    void armRestartBackoff(const QString& pcId, std::uint32_t endedStreamId);
    void clearRestartBackoff();
    void emitOrDeferSoundNotice(const QString& pcId, dish::screen::SoundEndingNotice notice);
    void scheduleNextTransient();
    void fireTransientTimeoutForTest() { onTransientTimerTimeout(); }
    bool transientTimerActive() const noexcept {
        return transientTimer_ != ports::kInvalidTimerHandle;
    }
    void stop();

    // Callbacks registered by MultiStreamController / PowerLifecycleBridge to avoid cycles.
    void setPlayWindowContextFn(std::function<std::pair<QString, std::uint32_t>()> fn) {
        playWindowContextFn_ = std::move(fn);
    }
    void setActiveHasPictureFn(std::function<bool()> fn) { activeHasPictureFn_ = std::move(fn); }

  signals:
    void changed();
    void pcRemoved(const QString& pcId);
    void pcLiveStateCleared(const QString& pcId);
    void pcBecameLiveGranted(const QString& pcId);
    void stateReplyReadyForReconcile(const QString& pcId, const models::ScreenStateDto& state);
    void pendingPlayReady(const QString& pcId, const QString& appId);
    void closePlayWindowOnError(const QString& pcId);
    void restartBackoffExhausted(const QString& pcId);
    void soundEndingNotice(const QString& pcId, const QString& pcLabel, int noticeKind);
    void castTargetGone(const QString& pcId, const QString& targetId, const QString& targetName);

  private:
    struct DeferredSoundNotice {
        QString pcId;
        dish::screen::SoundEndingNotice notice = dish::screen::SoundEndingNotice::None;
        std::int64_t setAtMs = 0;
    };

    void seedRememberedGrants();
    void syncConnectionsFromPool();
    void onScreenGrantChanged(const QString& pcId);
    void onScreenStateEpochChanged(const QString& pcId, std::uint32_t epoch);
    void onTransientTimerTimeout();
    bool expireLocalEndings(std::int64_t curMs);
    static QString appDisplayNameFor(const QList<models::ScreenAppDto>& liveApps,
                                     const QList<models::ScreenAppDto>& rememberedApps,
                                     const QString& appId);

    source::screen::IScreenControlTransport* transport_ = nullptr;
    source::screen::CastTargetPoller* castPoller_ = nullptr;
    ports::IClock* clock_ = nullptr;
    ports::ITimerScheduler* scheduler_ = nullptr;
    ports::TimerHandle transientTimer_ = ports::kInvalidTimerHandle;

    QHash<QString, ScreenPcEntry> entries_;
    dish::screen::ScreenTransientClock transients_;
    dish::reducer::ScreenRestartBackoff restartBackoff_;
    std::optional<DeferredSoundNotice> deferredSoundNotice_;
    bool mainWindowVisible_ = true;
    bool stopped_ = false;

    std::function<std::pair<QString, std::uint32_t>()> playWindowContextFn_;
    std::function<bool()> activeHasPictureFn_;
};

} // namespace dish::composer
