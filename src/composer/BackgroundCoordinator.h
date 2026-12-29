// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The command surface for running without a window: what a close means, the
// one-time notice that says so, and the tray's commands on the way back.
//
// Window visibility is published here rather than read from the shell, because
// the tray item is derived from it and the shell is the only thing that knows.

#pragma once

#include "architecture/Observable.h"
#include "core/model/BackgroundNoticeKind.h"
#include "core/reducer/BackgroundMode.h"

#include <QObject>
#include <QString>

#include <functional>
#include <utility>

namespace dish::source {
class BackgroundPreferenceStore;
class DesktopNotifier;
class TrayIcon;
} // namespace dish::source

namespace dish::composer {

class BackgroundCoordinator : public QObject {
    Q_OBJECT
  public:
    using NoticeFormatter = std::function<std::pair<QString, QString>(BackgroundNoticeKind)>;

    BackgroundCoordinator(source::BackgroundPreferenceStore* prefs, source::TrayIcon* tray,
                          source::DesktopNotifier* notifier, QObject* parent = nullptr);
    ~BackgroundCoordinator() override = default;

    // Supplies localized copy from the UI edge (UI/DesktopShellCopy) so
    // dish_composer stays 100% tr()-free.
    void setNoticeFormatter(NoticeFormatter formatter);

    // Decides, and announces the first hide. Not const: the notice is one-shot
    // and answering the question is what spends it.
    reducer::WindowCloseAction closeRequested();

    bool trayAvailable() const;

    void setWindowVisible(bool visible);
    const arch::Observable<bool>& windowVisible() const { return windowVisible_; }

  signals:
    void showWindowRequested();
    void stopStreamingRequested();
    void stopSoundRequested();
    void toggleMicMuteRequested();
    void scanForPcsRequested();
    void openDiagnosticsRequested();
    void openSettingsRequested();
    void quitRequested();
    void trayAvailabilityChanged(bool available);
    void backgroundNoticeRequested(dish::composer::BackgroundNoticeKind kind);

  private:
    void onAvailabilityChanged(bool available);
    void announce();

    source::BackgroundPreferenceStore* prefs_;
    source::TrayIcon* tray_;
    source::DesktopNotifier* notifier_;
    NoticeFormatter noticeFormatter_;
    arch::Observable<bool> windowVisible_{true};
};

} // namespace dish::composer
