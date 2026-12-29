// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/PowerLifecycleBridge.h"

#include "source/screen/ScreenSessionCoordinator.h"
#include "source/system/SleepMonitor.h"

namespace dish::composer {

PowerLifecycleBridge::PowerLifecycleBridge(
    source::screen::ScreenSessionCoordinator* screenCoordinator, source::SleepMonitor* sleepMonitor,
    QObject* parent)
    : QObject(parent), screenCoordinator_(screenCoordinator), sleepMonitor_(sleepMonitor) {
    if (sleepMonitor_ != nullptr) {
        QObject::connect(sleepMonitor_, &source::SleepMonitor::sessionLockedChanged, this,
                         [this](bool locked) {
                             if (locked) {
                                 onSessionLocked();
                             } else {
                                 onSessionUnlocked();
                             }
                         });
    }
}

void PowerLifecycleBridge::onSessionLocked() { emit releaseDesktopInputRequested(); }

void PowerLifecycleBridge::onSessionUnlocked() {
    // Releasing held input on unlock guarantees no stale modifier state survives Win+L.
    emit releaseDesktopInputRequested();
}

void PowerLifecycleBridge::prepareQuitStopScreen(std::function<void()> onDone) {
    if (shutDown_) {
        if (onDone) { onDone(); }
        return;
    }
    shutDown_ = true;
    if (screenCoordinator_ == nullptr) {
        if (onDone) { onDone(); }
        return;
    }
    screenCoordinator_->shutdownForQuit(std::move(onDone));
}

} // namespace dish::composer
