// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Bridges OS power / Modern Standby / Win+L session-lock lifecycle transitions
// to ScreenSessionCoordinator graceful pause/resume and graceful quit flushing.

#pragma once

#include <QObject>

#include <functional>

namespace dish::source::screen {
class ScreenSessionCoordinator;
} // namespace dish::source::screen

namespace dish::source {
class SleepMonitor;
} // namespace dish::source

namespace dish::composer {

class PowerLifecycleBridge : public QObject {
    Q_OBJECT

  public:
    PowerLifecycleBridge(source::screen::ScreenSessionCoordinator* screenCoordinator,
                         source::SleepMonitor* sleepMonitor, QObject* parent = nullptr);

    void onSessionLocked();
    void onSessionUnlocked();
    void prepareQuitStopScreen(std::function<void()> onDone);
    bool isShutDown() const noexcept { return shutDown_; }

  signals:
    void releaseDesktopInputRequested();

  private:
    source::screen::ScreenSessionCoordinator* screenCoordinator_ = nullptr;
    source::SleepMonitor* sleepMonitor_ = nullptr;
    bool shutDown_ = false;
};

} // namespace dish::composer
