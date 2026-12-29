// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/BackgroundCoordinator.h"

#include "source/notification/DesktopNotifier.h"
#include "source/store/BackgroundPreferenceStore.h"
#include "source/tray/TrayIcon.h"

#include <utility>

namespace dish::composer {

BackgroundCoordinator::BackgroundCoordinator(source::BackgroundPreferenceStore* prefs,
                                             source::TrayIcon* tray,
                                             source::DesktopNotifier* notifier, QObject* parent)
    : QObject(parent), prefs_(prefs), tray_(tray), notifier_(notifier) {
    if (tray_ == nullptr) { return; }
    QObject::connect(tray_, &source::TrayIcon::showWindowRequested, this,
                     &BackgroundCoordinator::showWindowRequested);
    QObject::connect(tray_, &source::TrayIcon::stopStreamingRequested, this,
                     &BackgroundCoordinator::stopStreamingRequested);
    QObject::connect(tray_, &source::TrayIcon::stopSoundRequested, this,
                     &BackgroundCoordinator::stopSoundRequested);
    QObject::connect(tray_, &source::TrayIcon::toggleMicMuteRequested, this,
                     &BackgroundCoordinator::toggleMicMuteRequested);
    QObject::connect(tray_, &source::TrayIcon::scanForPcsRequested, this,
                     &BackgroundCoordinator::scanForPcsRequested);
    QObject::connect(tray_, &source::TrayIcon::openDiagnosticsRequested, this,
                     &BackgroundCoordinator::openDiagnosticsRequested);
    QObject::connect(tray_, &source::TrayIcon::openSettingsRequested, this,
                     &BackgroundCoordinator::openSettingsRequested);
    QObject::connect(tray_, &source::TrayIcon::quitRequested, this,
                     &BackgroundCoordinator::quitRequested);
    QObject::connect(tray_, &source::TrayIcon::availabilityChanged, this,
                     &BackgroundCoordinator::onAvailabilityChanged);
}

void BackgroundCoordinator::setNoticeFormatter(NoticeFormatter formatter) {
    noticeFormatter_ = std::move(formatter);
}

bool BackgroundCoordinator::trayAvailable() const {
    return tray_ != nullptr && tray_->isAvailable();
}

reducer::WindowCloseAction BackgroundCoordinator::closeRequested() {
    const bool enabled = prefs_ != nullptr && prefs_->runInBackground();
    const auto action = reducer::decideWindowCloseAction(enabled, trayAvailable());
    const bool announced = prefs_ != nullptr && prefs_->noticeShown();
    if (reducer::shouldAnnounceBackground(action, announced)) {
        announce();
        if (prefs_ != nullptr) { prefs_->setNoticeShown(true); }
    }
    return action;
}

void BackgroundCoordinator::setWindowVisible(bool visible) { windowVisible_.set(visible); }

// A panel that dies while the window is hidden would otherwise leave a running
// Dish with nothing to click, so the window comes back instead.
void BackgroundCoordinator::onAvailabilityChanged(bool available) {
    emit trayAvailabilityChanged(available);
    if (!available && !windowVisible_.value()) { emit showWindowRequested(); }
}

void BackgroundCoordinator::announce() {
    emit backgroundNoticeRequested(BackgroundNoticeKind::StillRunning);
    if (notifier_ == nullptr || !noticeFormatter_) { return; }
    const auto [title, body] = noticeFormatter_(BackgroundNoticeKind::StillRunning);
    if (!title.isEmpty() || !body.isEmpty()) { notifier_->notify(title, body); }
}

} // namespace dish::composer
