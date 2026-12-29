// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Thin QML-facing adapter (`App.play`) over the pure PlayOverlayStack reducer.
// Lives in dish_core (no QtQml dependency); ForeignTypes.h exposes it to QML.

#pragma once

#include "core/reducer/PlayOverlayStack.h"

#include <QObject>
#include <QString>

namespace dish::qml {

class PlayUiController : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool chromeInteractive READ chromeInteractive NOTIFY stateChanged)
    Q_PROPERTY(bool commandOverlayOpen READ commandOverlayOpen NOTIFY stateChanged)
    Q_PROPERTY(bool commandOverlayInteractive READ commandOverlayInteractive NOTIFY stateChanged)
    Q_PROPERTY(QString activeSubDrawer READ activeSubDrawer NOTIFY stateChanged)
    Q_PROPERTY(QString activeConfirm READ activeConfirm NOTIFY stateChanged)
    Q_PROPERTY(bool hasConfirm READ hasConfirm NOTIFY stateChanged)
    Q_PROPERTY(bool specialKeysMenuOpen READ specialKeysMenuOpen NOTIFY stateChanged)
    Q_PROPERTY(bool autoHideOverlayPaused READ autoHideOverlayPaused NOTIFY stateChanged)
    Q_PROPERTY(QString pendingOverlayFocus READ pendingOverlayFocus NOTIFY stateChanged)

  public:
    explicit PlayUiController(QObject* parent = nullptr);

    bool chromeInteractive() const noexcept;
    bool commandOverlayOpen() const noexcept;
    bool commandOverlayInteractive() const noexcept;
    QString activeSubDrawer() const;
    QString activeConfirm() const;
    bool hasConfirm() const noexcept;
    bool specialKeysMenuOpen() const noexcept;
    bool autoHideOverlayPaused() const noexcept;
    QString pendingOverlayFocus() const;

    const dish::reducer::PlayOverlayStackState& rawState() const noexcept { return state_; }

    Q_INVOKABLE void summonOverlay(const QString& focusControl = QString());
    Q_INVOKABLE void openSubDrawer(const QString& drawerToken,
                                   const QString& openerControl = QString(),
                                   bool returnToOverlay = true);
    Q_INVOKABLE void openSpecialKeysMenu();
    Q_INVOKABLE void openConfirm(const QString& confirmToken,
                                 const QString& openerControl = QString());
    Q_INVOKABLE void closeSubDrawer(bool skipReturnToOverlay = false);
    Q_INVOKABLE void closeConfirm();
    Q_INVOKABLE void handleToggleChord();
    Q_INVOKABLE void handlePictureClick(bool pointerLocked = false);
    // Returns action token: "noOp" | "handled" | "exitFullScreen" | "summonedOverlay".
    Q_INVOKABLE QString handleBack(const QString& triggerToken, bool isFullscreen = false);
    Q_INVOKABLE void clearAll();
    Q_INVOKABLE QString takePendingOverlayFocus();

  signals:
    void stateChanged();
    void chromeInteractiveChanged(bool interactive);
    void focusReturnRequested(const QString& focusToken);
    void focusRootVideoRequested();
    void exitFullscreenRequested();

  private:
    void applyState(const dish::reducer::PlayOverlayStackState& next,
                    dish::reducer::PlayBackEffect effect = dish::reducer::PlayBackEffect::NoOp);

    dish::reducer::PlayOverlayStackState state_{};
    QString pendingOverlayFocus_;
};

} // namespace dish::qml
