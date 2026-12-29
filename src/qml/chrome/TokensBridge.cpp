// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/chrome/TokensBridge.h"

#include "UI/FontStacks.h"

#include <cmath>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace dish::chrome {

namespace {

// Without the Win32 probe, motion stays allowed: a missing probe is not a
// stated preference.
bool probeReducedMotion() {
#ifdef Q_OS_WIN
    BOOL animationsOn = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animationsOn, 0) == FALSE) {
        return false;
    }
    return animationsOn == FALSE;
#else
    return false;
#endif
}

// Windows Settings > Accessibility > Text size writes UISettings.TextScaleFactor
// (100..225 percent) under HKCU\Software\Microsoft\Accessibility.
qreal probeWindowsTextScaleFactor() {
#ifdef Q_OS_WIN
    DWORD percent = 100;
    DWORD byteCount = sizeof(percent);
    const LONG status =
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Accessibility", L"TextScaleFactor",
                     RRF_RT_REG_DWORD, nullptr, &percent, &byteCount);
    if (status == ERROR_SUCCESS && percent >= 100U && percent <= 225U) {
        return static_cast<qreal>(percent) / 100.0;
    }
#endif
    return 1.0;
}

} // namespace

TokensBridge::TokensBridge(QObject* parent)
    : QObject(parent), reducedMotion_(probeReducedMotion()),
      osTextScale_(probeWindowsTextScaleFactor()) {}

// Probed by name rather than asking for the platform FixedFont, which resolves
// to Courier New on several Windows configurations.
QString TokensBridge::monoFamily() const { return ui::preferredMonoFamily(); }

QString TokensBridge::sansFamily() const { return ui::preferredSansFamily(); }

QFont TokensBridge::monoTabularFont() const {
    QFont f(monoFamily());
    f.setPixelSize(textMonoDetail());
    f.setFeature(QFont::Tag("tnum"), 1U);
    return f;
}

QFont TokensBridge::monoTabularSemiBoldFont() const {
    QFont f = monoTabularFont();
    f.setWeight(QFont::DemiBold);
    return f;
}

void TokensBridge::setUserScale(qreal scale) {
    const qreal clamped = std::clamp(scale, 1.0, 1.5);
    if (std::abs(clamped - userScale_) < 0.001) { return; }
    userScale_ = clamped;
    emit textScaleChanged();
}

void TokensBridge::setWindowVisible(bool visible) {
    if (visible == windowVisible_) { return; }
    windowVisible_ = visible;
    emit windowVisibleChanged();
}

void TokensBridge::refreshMotionPreference() {
    const bool next = probeReducedMotion();
    if (next != reducedMotion_) {
        reducedMotion_ = next;
        emit reducedMotionChanged();
    }
}

void TokensBridge::refreshSystemPreferences() {
    refreshMotionPreference();
    const qreal nextScale = probeWindowsTextScaleFactor();
    if (std::abs(nextScale - osTextScale_) >= 0.001) {
        osTextScale_ = nextScale;
        emit textScaleChanged();
    }
    emit artColorsChanged();
}

void TokensBridge::refreshArtColors() { emit artColorsChanged(); }

} // namespace dish::chrome
