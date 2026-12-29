// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/PlayUiController.h"

namespace dish::qml {

namespace {

using dish::reducer::OverlayControlToken;
using dish::reducer::PlayBackEffect;
using dish::reducer::PlayBackSource;
using dish::reducer::PlayConfirmKind;
using dish::reducer::PlaySubDrawerKind;

QString subDrawerToken(PlaySubDrawerKind d) {
    switch (d) {
    case PlaySubDrawerKind::None:
        return {};
    case PlaySubDrawerKind::VideoStream:
        return QStringLiteral("videoSettings");
    case PlaySubDrawerKind::AudioStream:
        return QStringLiteral("audioSettings");
    case PlaySubDrawerKind::Roster:
        return QStringLiteral("roster");
    case PlaySubDrawerKind::Destination:
        return QStringLiteral("destination");
    case PlaySubDrawerKind::VirtualKeyboard:
        return QStringLiteral("virtualKeyboard");
    }
    return {};
}

PlaySubDrawerKind parseSubDrawerToken(const QString& token) {
    if (token == QLatin1String("videoSettings") || token == QLatin1String("video") ||
        token == QLatin1String("videoStream")) {
        return PlaySubDrawerKind::VideoStream;
    }
    if (token == QLatin1String("audioSettings") || token == QLatin1String("audio") ||
        token == QLatin1String("audioStream")) {
        return PlaySubDrawerKind::AudioStream;
    }
    if (token == QLatin1String("roster")) { return PlaySubDrawerKind::Roster; }
    if (token == QLatin1String("destination")) { return PlaySubDrawerKind::Destination; }
    if (token == QLatin1String("virtualKeyboard") || token == QLatin1String("keyboard")) {
        return PlaySubDrawerKind::VirtualKeyboard;
    }
    return PlaySubDrawerKind::None;
}

QString confirmToken(PlayConfirmKind c) {
    switch (c) {
    case PlayConfirmKind::None:
        return {};
    case PlayConfirmKind::CloseApp:
        return QStringLiteral("closeApp");
    case PlayConfirmKind::ForceClose:
        return QStringLiteral("forceCloseApp");
    }
    return {};
}

PlayConfirmKind parseConfirmToken(const QString& token) {
    if (token == QLatin1String("closeApp")) { return PlayConfirmKind::CloseApp; }
    if (token == QLatin1String("forceCloseApp") || token == QLatin1String("forceClose")) {
        return PlayConfirmKind::ForceClose;
    }
    return PlayConfirmKind::None;
}

PlayBackSource parseBackSource(const QString& token) {
    if (token == QLatin1String("escape")) { return PlayBackSource::Escape; }
    if (token == QLatin1String("gamepad") || token == QLatin1String("gamepadB")) {
        return PlayBackSource::GamepadB;
    }
    if (token == QLatin1String("mouseBack") || token == QLatin1String("xbutton1")) {
        return PlayBackSource::MouseBack;
    }
    if (token == QLatin1String("scrim")) { return PlayBackSource::ScrimClick; }
    if (token == QLatin1String("done") || token == QLatin1String("drawerDone")) {
        return PlayBackSource::DrawerDone;
    }
    return PlayBackSource::Escape;
}

QString effectToken(PlayBackEffect e) {
    switch (e) {
    case PlayBackEffect::NoOp:
        return QStringLiteral("noOp");
    case PlayBackEffect::Handled:
        return QStringLiteral("handled");
    case PlayBackEffect::ExitFullScreen:
        return QStringLiteral("exitFullScreen");
    case PlayBackEffect::SummonedOverlay:
        return QStringLiteral("summonedOverlay");
    }
    return QStringLiteral("noOp");
}

} // namespace

PlayUiController::PlayUiController(QObject* parent) : QObject(parent) {}

bool PlayUiController::chromeInteractive() const noexcept { return state_.isChromeInteractive(); }
bool PlayUiController::commandOverlayOpen() const noexcept { return state_.commandOverlayOpen(); }
bool PlayUiController::commandOverlayInteractive() const noexcept {
    return state_.commandOverlayInteractive();
}
QString PlayUiController::activeSubDrawer() const {
    return subDrawerToken(state_.activeSubDrawer());
}
QString PlayUiController::activeConfirm() const { return confirmToken(state_.activeConfirm()); }
bool PlayUiController::hasConfirm() const noexcept {
    return state_.activeConfirm() != PlayConfirmKind::None;
}
bool PlayUiController::specialKeysMenuOpen() const noexcept { return state_.specialKeysMenuOpen(); }
bool PlayUiController::autoHideOverlayPaused() const noexcept {
    return state_.autoHideOverlayPaused();
}
QString PlayUiController::pendingOverlayFocus() const { return pendingOverlayFocus_; }

void PlayUiController::applyState(const dish::reducer::PlayOverlayStackState& next,
                                  PlayBackEffect effect) {
    const bool prevInteractive = state_.isChromeInteractive();
    const bool stateDiff = (state_ != next);
    state_ = next;
    const std::string_view focusSv =
        dish::reducer::overlayControlTokenName(state_.pendingOverlayFocus);
    const QString focus =
        QString::fromLatin1(focusSv.data(), static_cast<qsizetype>(focusSv.size()));
    if (!focus.isEmpty()) { pendingOverlayFocus_ = focus; }
    if (stateDiff || !focus.isEmpty()) { emit stateChanged(); }
    if (state_.isChromeInteractive() != prevInteractive) {
        emit chromeInteractiveChanged(state_.isChromeInteractive());
    }
    if (!focus.isEmpty()) { emit focusReturnRequested(focus); }
    if (state_.focusRootVideo) { emit focusRootVideoRequested(); }
    if (effect == PlayBackEffect::ExitFullScreen) { emit exitFullscreenRequested(); }
}

void PlayUiController::summonOverlay(const QString& focusControl) {
    const OverlayControlToken tok =
        dish::reducer::parseOverlayControlToken(focusControl.toStdString());
    applyState(dish::reducer::summonPlayOverlay(state_, tok), PlayBackEffect::SummonedOverlay);
}

void PlayUiController::openSubDrawer(const QString& drawerToken, const QString& openerControl,
                                     bool returnToOverlay) {
    const PlaySubDrawerKind drawer = parseSubDrawerToken(drawerToken);
    if (drawer == PlaySubDrawerKind::None) { return; }
    const OverlayControlToken opener =
        dish::reducer::parseOverlayControlToken(openerControl.toStdString());
    applyState(dish::reducer::openPlaySubDrawer(state_, drawer, opener, returnToOverlay));
}

void PlayUiController::openSpecialKeysMenu() {
    applyState(dish::reducer::openSpecialKeysMenu(state_));
}

void PlayUiController::openConfirm(const QString& token, const QString& openerControl) {
    const PlayConfirmKind confirm = parseConfirmToken(token);
    if (confirm == PlayConfirmKind::None) { return; }
    const OverlayControlToken opener =
        openerControl.isEmpty()
            ? OverlayControlToken::CloseAppBtn
            : dish::reducer::parseOverlayControlToken(openerControl.toStdString());
    applyState(dish::reducer::openPlayConfirm(state_, confirm, opener));
}

void PlayUiController::closeSubDrawer(bool skipReturnToOverlay) {
    applyState(dish::reducer::closeActivePlaySubDrawer(state_, skipReturnToOverlay));
}

void PlayUiController::closeConfirm() {
    if (state_.activeConfirm() == PlayConfirmKind::None) { return; }
    const auto res = dish::reducer::handlePlayBack(state_, PlayBackSource::Escape, false);
    applyState(res.next, res.effect);
}

void PlayUiController::handleToggleChord() {
    applyState(dish::reducer::handlePlayToggleChord(state_));
}

void PlayUiController::handlePictureClick(bool pointerLocked) {
    const auto res = dish::reducer::handlePlayPictureClick(state_, pointerLocked);
    applyState(res.next, res.effect);
}

QString PlayUiController::handleBack(const QString& triggerToken, bool isFullscreen) {
    const auto res =
        dish::reducer::handlePlayBack(state_, parseBackSource(triggerToken), isFullscreen);
    applyState(res.next, res.effect);
    return effectToken(res.effect);
}

void PlayUiController::clearAll() {
    pendingOverlayFocus_.clear();
    applyState(dish::reducer::clearPlayOverlayStack());
}

QString PlayUiController::takePendingOverlayFocus() {
    QString out = pendingOverlayFocus_;
    if (!pendingOverlayFocus_.isEmpty()) {
        pendingOverlayFocus_.clear();
        emit stateChanged();
    }
    return out;
}

} // namespace dish::qml
