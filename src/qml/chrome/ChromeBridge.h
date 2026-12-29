// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The QML title bar's seam onto the native chrome filter: QML publishes its
// rects here and reads back what only Win32 knows. QmlEntryPoint wires the
// filter in once the window has a handle.

#pragma once

#include <QObject>
#include <QPointer>
#include <QRect>
#include <QWindow>
#include <QtQml/qqmlregistration.h>

namespace dish::source::screen {
class ScreenSessionCoordinator;
} // namespace dish::source::screen

namespace dish::net {
class MoonlightManager;
} // namespace dish::net

namespace dish::qml {
class ScreenVideoItem;
} // namespace dish::qml

namespace dish::source::input {
class DesktopInputCapture;
} // namespace dish::source::input

namespace dish::chrome {

class FramelessWindowChrome;

class ChromeBridge : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(bool micaActive READ micaActive NOTIFY micaActiveChanged)
    // Gates a transparent (Mica) vs solid body. Mica's tint follows the OS, so a
    // light app over a dark desktop would otherwise keep a dark backdrop while
    // the cards and text go light.
    Q_PROPERTY(bool dark READ dark NOTIFY darkChanged)
    // The maximize button answers HTMAXBUTTON (the Snap Layouts contract), which
    // makes it NON-CLIENT, and Quick never receives non-client mouse events — so
    // the QML item's own `hovered` is permanently false. The filter reconstructs
    // hover from the native messages and reports it here.
    Q_PROPERTY(bool maximizeHovered READ maximizeHovered NOTIFY maximizeHoveredChanged)
    // True while Windows reports an active screen reader (SPI_GETSCREENREADER);
    // keeps the D-94 Play pill persistently visible for screen reader users.
    Q_PROPERTY(bool screenReaderActive READ screenReaderActive NOTIFY screenReaderActiveChanged)

  public:
    explicit ChromeBridge(QObject* parent = nullptr);

    bool micaActive() const { return m_micaActive; }
    void setMicaActive(bool active);
    bool dark() const { return m_dark; }
    void setDark(bool dark);
    bool maximizeHovered() const { return m_maximizeHovered; }
    bool screenReaderActive() const { return m_screenReaderActive; }

    // The QML title bar completes before the native window exists, so rects
    // published earlier are cached and flushed here — the first frames already
    // hit-test correctly.
    void setChrome(FramelessWindowChrome* chrome);
    void setScreenCoordinator(dish::source::screen::ScreenSessionCoordinator* coordinator);
    void setMoonlightManager(dish::net::MoonlightManager* moonlight);
    void setDesktopInputCapture(dish::source::input::DesktopInputCapture* capture);

    Q_INVOKABLE void setCaptionRect(const QRect& rect);
    Q_INVOKABLE void setMaximizeButtonRect(const QRect& rect);
    // Client carve-outs inside the caption strip, so these QML buttons receive
    // real clicks instead of the press starting a native caption drag.
    Q_INVOKABLE void setMinimizeButtonRect(const QRect& rect);
    Q_INVOKABLE void setCloseButtonRect(const QRect& rect);
    Q_INVOKABLE void setLeftClientRect(const QRect& rect);
    // The update pill, published EMPTY whenever it is hidden: no update means
    // no carve-out, and the caption strip behaves exactly as it always did.
    Q_INVOKABLE void setUpdatePillRect(const QRect& rect);

    // D-94 / D-95 Play window dark chrome (DWMWA_USE_IMMERSIVE_DARK_MODE +
    // rounded corners + no backdrop), pre-show HDR10 surface format request,
    // screen-reader probe, and ScreenVideoItem sink seam.
    Q_INVOKABLE void preparePlayWindowFormat(QWindow* window, bool hdr10);
    Q_INVOKABLE void applyPlayWindowChrome(QWindow* window);
    Q_INVOKABLE void applyClickThroughHudWindow(QWindow* window);
    Q_INVOKABLE void refreshScreenReaderState();
    Q_INVOKABLE void attachScreenVideoItem(QObject* item);
    Q_INVOKABLE void attachDesktopInputWindow(QWindow* window);
    Q_INVOKABLE void setDesktopInputMode(const QString& mode);
    Q_INVOKABLE void setDesktopPointerLocked(bool locked);
    Q_INVOKABLE void setDesktopInteractiveOverlayOpen(bool open);
    Q_INVOKABLE void releaseDesktopKeys();

  signals:
    void micaActiveChanged();
    void darkChanged();
    void maximizeHoveredChanged();
    void screenReaderActiveChanged();
    void navigateBackRequested();
    void playCommandOverlayRequested();
    void playModeToggleRequested();
    void desktopPointerLockedChanged(bool locked);

  private:
    void syncVideoItemSink();

    FramelessWindowChrome* m_chrome = nullptr;
    dish::source::screen::ScreenSessionCoordinator* m_screenCoordinator = nullptr;
    dish::net::MoonlightManager* m_moonlight = nullptr;
    dish::source::input::DesktopInputCapture* m_desktopCapture = nullptr;
    QPointer<dish::qml::ScreenVideoItem> m_videoItem;
    bool m_micaActive = false;
    bool m_dark = true; // app defaults to the dark palette
    bool m_maximizeHovered = false;
    bool m_screenReaderActive = false;
    // Cached so a late-wired chrome starts correct.
    QRect m_caption;
    QRect m_maximize;
    QRect m_minimize;
    QRect m_close;
    QRect m_leftClient;
    QRect m_updatePill;
};

} // namespace dish::chrome
