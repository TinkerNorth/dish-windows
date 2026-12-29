// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Bridges OS power / Modern Standby / Win+L session-lock lifecycle transitions
// to MultiStreamController + MediaPipelineSupervisor + ScreenSessionRegistry:
// graceful pause on sleep, 15-second auto-resume window on wake, and
// idempotent 400 ms bounded quit flushing.

#pragma once

#include "core/ports/IClock.h"

#include <QObject>
#include <QString>

#include <cstdint>
#include <functional>

namespace dish::source {
class SleepMonitor;
} // namespace dish::source

namespace dish::source::screen {
class CastTargetPoller;
class IScreenControlTransport;
} // namespace dish::source::screen

namespace dish::composer {

class MediaPipelineSupervisor;
class MultiStreamController;
class ScreenSessionRegistry;

class PowerLifecycleBridge : public QObject {
    Q_OBJECT

  public:
    static constexpr int kQuitFlushTimeoutMs = 400;
    static constexpr std::int64_t kSleepResumeWindowMs = 15'000LL;

    PowerLifecycleBridge(source::screen::IScreenControlTransport* transport,
                         ScreenSessionRegistry* registry, MediaPipelineSupervisor* media,
                         MultiStreamController* multiStream,
                         source::screen::CastTargetPoller* castPoller,
                         source::SleepMonitor* sleepMonitor, ports::IClock* clock,
                         ports::ITimerScheduler* scheduler, QObject* parent = nullptr);

    void onSessionLocked();
    void onSessionUnlocked();
    void pauseForSleep();
    void resumeFromSleep();
    void tryResumePendingSleepSession(const QString& pcId);

    // Idempotent best-effort graceful stop of active screen/sound on quit.
    // Invokes `onDone` once the stop request completes or kQuitFlushTimeoutMs elapses.
    void prepareQuitStopScreen(std::function<void()> onDone = {});
    bool isShutDown() const noexcept { return shutDown_; }

  signals:
    void releaseDesktopInputRequested();

  private:
    source::screen::IScreenControlTransport* transport_ = nullptr;
    ScreenSessionRegistry* registry_ = nullptr;
    MediaPipelineSupervisor* media_ = nullptr;
    MultiStreamController* multiStream_ = nullptr;
    source::screen::CastTargetPoller* castPoller_ = nullptr;
    source::SleepMonitor* sleepMonitor_ = nullptr;
    ports::IClock* clock_ = nullptr;
    ports::ITimerScheduler* scheduler_ = nullptr;

    QString sleepResumePcId_;
    bool sleepResumeHadPicture_ = false;
    bool sleepResumeHadSound_ = false;
    bool sleepResumeWasV8_ = false;
    std::int64_t sleepResumeRequestedAtMs_ = 0;
    bool shutDown_ = false;
};

} // namespace dish::composer
