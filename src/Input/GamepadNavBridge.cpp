// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Input/GamepadNavBridge.h"
#include "core/model/Protocol.h"

#include <QGuiApplication>
#include <QKeyEvent>
#include <QWindow>

namespace dish::input {

namespace {

constexpr std::uint16_t kXusbDpadUp = 0x0001U;
constexpr std::uint16_t kXusbDpadDown = 0x0002U;
constexpr std::uint16_t kXusbDpadLeft = 0x0004U;
constexpr std::uint16_t kXusbDpadRight = 0x0008U;
constexpr std::uint16_t kXusbStart = 0x0010U;
constexpr std::uint16_t kXusbBack = 0x0020U;
constexpr std::uint16_t kXusbLb = 0x0100U;
constexpr std::uint16_t kXusbRb = 0x0200U;
constexpr std::uint16_t kXusbA = 0x1000U;
constexpr std::uint16_t kXusbB = 0x2000U;
constexpr std::uint16_t kXusbX = 0x4000U;
constexpr std::uint16_t kXusbY = 0x8000U;
constexpr std::int16_t kStickNavThreshold = 18000;
constexpr std::uint64_t kRepeatIntervalUs = 180'000ULL;

QString toQString(std::string_view sv) {
    return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
}

void synthesizeFocusKey(Qt::Key key) {
    QWindow* focusWin = QGuiApplication::focusWindow();
    if (focusWin == nullptr) { return; }
    QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier);
    QKeyEvent release(QEvent::KeyRelease, key, Qt::NoModifier);
    QCoreApplication::sendEvent(focusWin, &press);
    QCoreApplication::sendEvent(focusWin, &release);
}

} // namespace

GamepadNavBridge::GamepadNavBridge(QObject* parent) : QObject(parent) {}

QString GamepadNavBridge::layoutPreference() const {
    return toQString(reducer::layoutPreferenceName(pref_));
}

void GamepadNavBridge::setLayoutPreference(const QString& pref) {
    const auto parsed = reducer::parseLayoutPreference(pref.toStdString());
    if (parsed == pref_) { return; }
    pref_ = parsed;
    lastInputs_.userPreference = pref_;
    emit layoutPreferenceChanged();
    const bool nextHandheld = reducer::resolveHandheldMode(lastInputs_);
    if (nextHandheld != handheldMode_) {
        handheldMode_ = nextHandheld;
        emit handheldModeChanged();
    }
}

void GamepadNavBridge::updateDetection(const reducer::HandheldDetectionInputs& inputs) {
    lastInputs_ = inputs;
    lastInputs_.userPreference = pref_;
    const bool nextHandheld = reducer::resolveHandheldMode(lastInputs_);
    if (nextHandheld != handheldMode_) {
        handheldMode_ = nextHandheld;
        emit handheldModeChanged();
    }
}

void GamepadNavBridge::setActiveControllerIdentity(int vendorId, int productId) {
    const auto next = reducer::promptFamilyForUsbIdentity(vendorId, productId);
    if (next == glyphFamily_) { return; }
    glyphFamily_ = next;
    emit promptGlyphsChanged();
}

void GamepadNavBridge::resetUiState() noexcept { padUiStates_.fill(PadUiState{}); }

void GamepadNavBridge::processButtons(std::uint16_t xusbButtons, std::int16_t lsX, std::int16_t lsY,
                                      std::uint64_t nowUs, std::uint32_t extButtons) {
    const bool lb = (xusbButtons & kXusbLb) != 0U;
    const bool rb = (xusbButtons & kXusbRb) != 0U;
    const bool select = (xusbButtons & kXusbBack) != 0U;
    const bool start = (xusbButtons & kXusbStart) != 0U;
    const bool btnY = (xusbButtons & kXusbY) != 0U;
    const bool l5 = (extButtons & proto::kExtButtonLeftPaddle2) != 0U;

    // 1. Streaming chords ALWAYS run (even when unobstructed Game Mode bypasses UI nav).
    const auto chord = chordDetector_.update({lb, rb, select, start, btnY, l5}, nowUs);
    if (chord == reducer::HandheldChordAction::ToggleOverlay) {
        emit commandOverlayChordPressed();
    } else if (chord == reducer::HandheldChordAction::SendGuide) {
        emit guideChordPressed();
    }
    if (modeChordDetector_.update(start, lb || rb || select, nowUs)) {
        emit modeToggleChordPressed();
    }

    processUiButtonsForPad(0U, xusbButtons, lsX, lsY, nowUs);
}

void GamepadNavBridge::processUiButtonsForPad(std::size_t padSlot, std::uint16_t xusbButtons,
                                              std::int16_t lsX, std::int16_t lsY,
                                              std::uint64_t nowUs) {
    if (padSlot >= kMaxUiPads) { return; }
    PadUiState& pad = padUiStates_[padSlot];

    // D-113 Tier-1 Desktop purity & unobstructed Game Mode: 100% pass-through.
    if (!handheldMode_ || bypassUiNav_) {
        pad.prevButtons = xusbButtons;
        pad.prevStickDir = 0;
        return;
    }

    const auto pressed = static_cast<std::uint16_t>(static_cast<unsigned int>(xusbButtons) &
                                                    ~static_cast<unsigned int>(pad.prevButtons));
    pad.prevButtons = xusbButtons;

    if ((pressed & kXusbLb) != 0U) { emit previousTabRequested(); }
    if ((pressed & kXusbRb) != 0U) { emit nextTabRequested(); }
    if ((pressed & kXusbA) != 0U) {
        synthesizeFocusKey(Qt::Key_Return);
        emit confirmPressed();
    }
    if ((pressed & kXusbB) != 0U) {
        // Emit ONLY backPressed() so AppShell.handleBack() / PlayOverlayStack owns
        // single-hop Back unwinding without a duplicate synthesized Escape double-pop.
        emit backPressed();
    }
    if ((pressed & kXusbX) != 0U) { emit secondaryPressed(); }
    if ((pressed & kXusbY) != 0U) { emit tertiaryPressed(); }

    int dir = 0;
    if ((xusbButtons & kXusbDpadUp) != 0U || lsY > kStickNavThreshold) {
        dir = 1;
    } else if ((xusbButtons & kXusbDpadDown) != 0U || lsY < -kStickNavThreshold) {
        dir = 2;
    } else if ((xusbButtons & kXusbDpadLeft) != 0U || lsX < -kStickNavThreshold) {
        dir = 3;
    } else if ((xusbButtons & kXusbDpadRight) != 0U || lsX > kStickNavThreshold) {
        dir = 4;
    }

    const bool shouldEmitDir =
        dir != 0 && (dir != pad.prevStickDir || (nowUs >= pad.lastNavRepeatUs + kRepeatIntervalUs));
    pad.prevStickDir = dir;
    if (shouldEmitDir) {
        pad.lastNavRepeatUs = nowUs;
        switch (dir) {
        case 1:
            synthesizeFocusKey(Qt::Key_Up);
            emit navigateUp();
            break;
        case 2:
            synthesizeFocusKey(Qt::Key_Down);
            emit navigateDown();
            break;
        case 3:
            synthesizeFocusKey(Qt::Key_Left);
            emit navigateLeft();
            break;
        case 4:
            synthesizeFocusKey(Qt::Key_Right);
            emit navigateRight();
            break;
        default:
            break;
        }
    }
}

QString GamepadNavBridge::confirmGlyph() const {
    return toQString(reducer::promptGlyphLabelsFor(glyphFamily_).confirm);
}
QString GamepadNavBridge::backGlyph() const {
    return toQString(reducer::promptGlyphLabelsFor(glyphFamily_).back);
}
QString GamepadNavBridge::secondaryGlyph() const {
    return toQString(reducer::promptGlyphLabelsFor(glyphFamily_).secondary);
}
QString GamepadNavBridge::tertiaryGlyph() const {
    return toQString(reducer::promptGlyphLabelsFor(glyphFamily_).tertiary);
}
QString GamepadNavBridge::prevTabGlyph() const {
    return toQString(reducer::promptGlyphLabelsFor(glyphFamily_).prevTab);
}
QString GamepadNavBridge::nextTabGlyph() const {
    return toQString(reducer::promptGlyphLabelsFor(glyphFamily_).nextTab);
}

} // namespace dish::input
