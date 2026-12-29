// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/chrome/ChromeBridge.h"

#include "Network/MoonlightManager.h"
#include "qml/ScreenVideoItem.h"
#include "qml/chrome/FramelessWindowChrome.h"
#include "source/input/DesktopInputCapture.h"
#include "source/screen/DisplayProbe.h"
#include "source/screen/ScreenSessionCoordinator.h"
#include "source/screen/ScreenVideoDecoder.h"

#include <QColorSpace>
#include <QSurfaceFormat>
#include <QWindow>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <dwmapi.h>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND 2
#endif
#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif
#ifndef DWMSBT_NONE
#define DWMSBT_NONE 1
#endif
#endif

namespace dish::chrome {

namespace {

bool probeScreenReaderActive() {
#ifdef Q_OS_WIN
    BOOL active = FALSE;
    if (::SystemParametersInfoW(SPI_GETSCREENREADER, 0, &active, 0) != FALSE) {
        return active != FALSE;
    }
#endif
    return false;
}

} // namespace

ChromeBridge::ChromeBridge(QObject* parent)
    : QObject(parent), m_screenReaderActive(probeScreenReaderActive()) {}

void ChromeBridge::setMicaActive(bool active) {
    if (m_micaActive == active) { return; }
    m_micaActive = active;
    emit micaActiveChanged();
}

void ChromeBridge::setDark(bool dark) {
    if (m_dark == dark) { return; }
    m_dark = dark;
    emit darkChanged();
}

void ChromeBridge::setChrome(FramelessWindowChrome* chrome) {
    m_chrome = chrome;
    if (m_chrome == nullptr) { return; }
    // The filter is the only party that sees WM_NCMOUSEMOVE; this republishes.
    QObject::connect(m_chrome, &FramelessWindowChrome::maximizeButtonHoveredChanged, this,
                     [this](bool hovered) {
                         if (m_maximizeHovered == hovered) { return; }
                         m_maximizeHovered = hovered;
                         emit maximizeHoveredChanged();
                     });
    QObject::connect(m_chrome, &FramelessWindowChrome::navigateBackRequested, this,
                     &ChromeBridge::navigateBackRequested);
    // Flush what QML published before the native window existed.
    m_chrome->setCaptionRect(m_caption);
    m_chrome->setMaximizeButtonRect(m_maximize);
    m_chrome->setMinimizeButtonRect(m_minimize);
    m_chrome->setCloseButtonRect(m_close);
    m_chrome->setLeftClientRect(m_leftClient);
    m_chrome->setUpdatePillRect(m_updatePill);
}

void ChromeBridge::setScreenCoordinator(
    dish::source::screen::ScreenSessionCoordinator* coordinator) {
    if (m_screenCoordinator == coordinator) { return; }
    m_screenCoordinator = coordinator;
    if (m_screenCoordinator != nullptr) {
        QObject::connect(m_screenCoordinator,
                         &dish::source::screen::ScreenSessionCoordinator::videoSinkChanged, this,
                         &ChromeBridge::syncVideoItemSink);
    }
    syncVideoItemSink();
}

void ChromeBridge::setMoonlightManager(dish::net::MoonlightManager* moonlight) {
    if (m_moonlight == moonlight) { return; }
    m_moonlight = moonlight;
    if (m_moonlight != nullptr) {
        QObject::connect(m_moonlight, &dish::net::MoonlightManager::mediaSinkChanged, this,
                         &ChromeBridge::syncVideoItemSink);
    }
    syncVideoItemSink();
}

void ChromeBridge::setCaptionRect(const QRect& rect) {
    m_caption = rect;
    if (m_chrome != nullptr) { m_chrome->setCaptionRect(rect); }
}

void ChromeBridge::setMaximizeButtonRect(const QRect& rect) {
    m_maximize = rect;
    if (m_chrome != nullptr) { m_chrome->setMaximizeButtonRect(rect); }
}

void ChromeBridge::setMinimizeButtonRect(const QRect& rect) {
    m_minimize = rect;
    if (m_chrome != nullptr) { m_chrome->setMinimizeButtonRect(rect); }
}

void ChromeBridge::setCloseButtonRect(const QRect& rect) {
    m_close = rect;
    if (m_chrome != nullptr) { m_chrome->setCloseButtonRect(rect); }
}

void ChromeBridge::setLeftClientRect(const QRect& rect) {
    m_leftClient = rect;
    if (m_chrome != nullptr) { m_chrome->setLeftClientRect(rect); }
}

void ChromeBridge::setUpdatePillRect(const QRect& rect) {
    m_updatePill = rect;
    if (m_chrome != nullptr) { m_chrome->setUpdatePillRect(rect); }
}

void ChromeBridge::preparePlayWindowFormat(QWindow* window, bool hdr10) {
    if (window == nullptr || window->handle() != nullptr) { return; }
    const bool useHdr10 = hdr10 && dish::source::screen::probeDisplayForWindow(window).hdrActive;
    QSurfaceFormat fmt = window->format();
    if (useHdr10) {
        fmt.setRedBufferSize(10);
        fmt.setGreenBufferSize(10);
        fmt.setBlueBufferSize(10);
        fmt.setAlphaBufferSize(2);
        fmt.setColorSpace(QColorSpace(QColorSpace::Bt2100Pq));
    } else {
        fmt.setRedBufferSize(8);
        fmt.setGreenBufferSize(8);
        fmt.setBlueBufferSize(8);
        fmt.setAlphaBufferSize(8);
        fmt.setColorSpace(QColorSpace(QColorSpace::SRgb));
    }
    window->setFormat(fmt);
}

void ChromeBridge::applyPlayWindowChrome(QWindow* window) {
#ifdef Q_OS_WIN
    if (window == nullptr || window->handle() == nullptr) { return; }
    auto* const hwnd = reinterpret_cast<HWND>(window->winId());
    if (hwnd == nullptr) { return; }
    if (m_screenCoordinator != nullptr) {
        m_screenCoordinator->setTargetPlayWindow(static_cast<void*>(hwnd));
    }
    const BOOL darkMode = TRUE;
    ::DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkMode, sizeof(darkMode));
    const DWORD corner = DWMWCP_ROUND;
    ::DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
    const DWORD backdrop = DWMSBT_NONE;
    ::DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
#else
    static_cast<void>(window);
#endif
}

void ChromeBridge::applyClickThroughHudWindow(QWindow* window) {
#ifdef Q_OS_WIN
    if (window == nullptr || window->handle() == nullptr) { return; }
    auto* const hwnd = reinterpret_cast<HWND>(window->winId());
    if (hwnd == nullptr) { return; }
    const LONG_PTR exStyle = ::GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    const auto desired = static_cast<LONG_PTR>(
        static_cast<ULONG_PTR>(exStyle) | static_cast<ULONG_PTR>(WS_EX_TRANSPARENT) |
        static_cast<ULONG_PTR>(WS_EX_LAYERED) | static_cast<ULONG_PTR>(WS_EX_NOACTIVATE));
    if (desired != exStyle) {
        ::SetWindowLongPtrW(hwnd, GWL_EXSTYLE, desired);
        ::SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                       SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
#else
    static_cast<void>(window);
#endif
}

void ChromeBridge::refreshScreenReaderState() {
    const bool next = probeScreenReaderActive();
    if (m_screenReaderActive == next) { return; }
    m_screenReaderActive = next;
    emit screenReaderActiveChanged();
}

void ChromeBridge::attachScreenVideoItem(QObject* item) {
    auto* next = qobject_cast<dish::qml::ScreenVideoItem*>(item);
    if (m_videoItem == next) {
        syncVideoItemSink();
        return;
    }
    if (m_videoItem != nullptr) { m_videoItem->setSink(nullptr); }
    m_videoItem = next;
    syncVideoItemSink();
}

void ChromeBridge::syncVideoItemSink() {
    if (m_videoItem == nullptr) { return; }
    dish::source::screen::ScreenVideoSink* sink = nullptr;
    if (m_moonlight != nullptr) { sink = m_moonlight->activeMediaVideoSink(); }
    if (sink == nullptr && m_screenCoordinator != nullptr) {
        sink = m_screenCoordinator->videoSink();
    }
    m_videoItem->setSink(sink);
}

void ChromeBridge::setDesktopInputCapture(dish::source::input::DesktopInputCapture* capture) {
    if (m_desktopCapture == capture) { return; }
    m_desktopCapture = capture;
    if (m_desktopCapture == nullptr) { return; }
    QObject::connect(m_desktopCapture,
                     &dish::source::input::DesktopInputCapture::pointerLockedChanged, this,
                     &ChromeBridge::desktopPointerLockedChanged);
    QObject::connect(m_desktopCapture,
                     &dish::source::input::DesktopInputCapture::commandOverlayRequested, this,
                     &ChromeBridge::playCommandOverlayRequested);
    QObject::connect(m_desktopCapture,
                     &dish::source::input::DesktopInputCapture::modeToggleRequested, this,
                     &ChromeBridge::playModeToggleRequested);
}

void ChromeBridge::attachDesktopInputWindow(QWindow* window) {
    if (m_desktopCapture == nullptr) { return; }
    if (window != nullptr) {
        m_desktopCapture->attachWindow(window);
    } else {
        m_desktopCapture->detachWindow();
    }
}

void ChromeBridge::setDesktopInputMode(const QString& mode) {
    if (m_desktopCapture == nullptr) { return; }
    m_desktopCapture->setMode(mode == QLatin1String("desktop")
                                  ? dish::screen::SessionInputMode::Desktop
                                  : dish::screen::SessionInputMode::Game);
}

void ChromeBridge::setDesktopPointerLocked(bool locked) {
    if (m_desktopCapture == nullptr) { return; }
    m_desktopCapture->setPointerLocked(locked);
}

void ChromeBridge::setDesktopInteractiveOverlayOpen(bool open) {
    if (m_desktopCapture == nullptr) { return; }
    m_desktopCapture->setInteractiveOverlayOpen(open);
}

void ChromeBridge::releaseDesktopKeys() {
    if (m_desktopCapture == nullptr) { return; }
    m_desktopCapture->releaseAllKeys();
}

} // namespace dish::chrome
