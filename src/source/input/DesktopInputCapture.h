// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Desktop Mode & FPS Pointer Lock input capture for the Play window (D-99):
//   - Win32 WM_INPUT raw relative mouse deltas + ClipCursor confinement
//   - Windows Virtual-Key -> USB HID Usage Page 0x07 keyboard translation
//   - Global safety hotkeys: Ctrl+Shift+O (Command Overlay), Ctrl+Alt+Shift+G
//     (toggle FPS pointer lock), Hold Esc 1.2 s (unlock + open overlay)
//   - Automatic releaseAllKeys on focus loss or overlay open so keys never stick.

#pragma once

#include "core/model/Protocol7Wire.h"
#include "core/screen/SessionInputMode.h"

#include <QAbstractNativeEventFilter>
#include <QObject>
#include <QTimer>

#include <cstdint>
#include <functional>

class QWindow;

namespace dish::source::input {

// Pure Windows Virtual-Key (VK_*) + extended-key flag + hardware scan code ->
// USB HID Usage Page 0x07. Passing scanCode distinguishes Right Shift (0x36 ->
// 0xE5) when Windows reports generic VK_SHIFT (0x10).
std::uint16_t win32VkToUsbHid(std::uint32_t vk, bool extended = false,
                              std::uint32_t scanCode = 0U) noexcept;

// Pure XT/AT Set-1 physical scan code + extended flag -> USB HID Usage Page 0x07
// (DESK-EDGE-23: ensures physical WASD on AZERTY/QWERTZ keyboards in Game Mode).
std::uint16_t xtScanCodeToUsbHid(std::uint32_t makeCode, bool extended = false) noexcept;

struct NormalizedPointerPoint {
    double normX = 0.0;
    double normY = 0.0;
};

// Pure multi-monitor MOUSE_MOVE_ABSOLUTE | MOUSE_VIRTUAL_DESKTOP normalizer
// mapping 0..65535 virtual-desktop coordinates into [0, 1] window coordinates
// across negative-origin multi-monitor setups (DESK-EDGE-23).
NormalizedPointerPoint normalizeVirtualDesktopPoint(std::int32_t rawX, std::int32_t rawY,
                                                    int virtLeft, int virtTop, int virtWidth,
                                                    int virtHeight, int winLeft, int winTop,
                                                    int winWidth, int winHeight) noexcept;

class DesktopInputCapture : public QObject, public QAbstractNativeEventFilter {
    Q_OBJECT
  public:
    using KeyboardCallback = std::function<void(const proto7::KeyboardEvent&)>;
    using PointerRelCallback = std::function<void(const proto7::PointerRelEvent&)>;
    using PointerAbsCallback = std::function<void(const proto7::PointerAbsEvent&)>;

    explicit DesktopInputCapture(QObject* parent = nullptr);
    ~DesktopInputCapture() override;

    void attachWindow(QWindow* window);
    void detachWindow();

    void setMode(::dish::screen::SessionInputMode mode);
    ::dish::screen::SessionInputMode mode() const noexcept { return state_.mode; }

    void setPointerLocked(bool locked);
    bool isPointerLocked() const noexcept { return state_.pointerLocked; }

    // Suspends keyboard capture and pointer-lock mouse consumption while an
    // interactive overlay/drawer/dialog is open in the Play window so local
    // controls stay responsive without telemetry HUD or status banners ever
    // breaking Desktop mouse input.
    void setInteractiveOverlayOpen(bool open);
    bool isInteractiveOverlayOpen() const noexcept { return interactiveOverlayOpen_; }

    void setKeyboardCallback(KeyboardCallback cb) { keyboardCb_ = std::move(cb); }
    void setPointerRelCallback(PointerRelCallback cb) { pointerRelCb_ = std::move(cb); }
    void setPointerAbsCallback(PointerAbsCallback cb) { pointerAbsCb_ = std::move(cb); }

    // Sends MSG_KEYBOARD with kKeyFlagReleaseAll and flushes any held mouse
    // buttons so no modifier, key, or mouse button stays stuck.
    void releaseAllKeys();
    void releaseHeldMouseButtons();

    // Normalized 0..65535 absolute pointer helper for Desktop Mode QML MouseArea.
    void emitAbsolutePointer(double normX01, double normY01, std::uint8_t buttons,
                             std::int16_t wheelV, std::int16_t wheelH, bool hasMove,
                             bool hasButtons, bool hasScroll);

    // Pure message classifier/dispatcher used by nativeEventFilter and unit
    // tests (pass useModOverride = true in unit tests to inject modifier bits
    // without depending on process-global GetKeyState).
    bool handleWin32Message(std::uint32_t message, std::uintptr_t wParam, std::uintptr_t lParam,
                            std::uint8_t modOverride = 0U, bool useModOverride = false);

    // Qt nativeEventFilter for Win32 WM_INPUT / WM_KEYDOWN / WM_KEYUP / WM_KILLFOCUS.
    bool nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result) override;

  signals:
    void pointerLockedChanged(bool locked);
    void commandOverlayRequested();
    void modeToggleRequested();

  private:
    void applyWin32ClipCursor(bool lock);
    void registerRawMouse(bool enable);
    void flushPendingRelative(std::uint8_t buttons, std::int16_t wheelV, std::int16_t wheelH,
                              bool btnChanged, std::uint32_t nowUs);
    static std::uint32_t steadyNowUs() noexcept;

    QWindow* window_ = nullptr;
    ::dish::screen::SessionModeState state_{};
    bool interactiveOverlayOpen_ = false;
    bool rawMouseRegistered_ = false;
    std::uint8_t modifiers_ = 0U;
    std::uint8_t rawButtons_ = 0U;
    std::uint16_t keySeq_ = 0U;
    std::uint16_t absSeq_ = 0U;
    std::int32_t pendingRelDx_ = 0;
    std::int32_t pendingRelDy_ = 0;
    std::uint32_t lastRelFlushUs_ = 0U;
    bool hasRelFlush_ = false;
    bool escHeld_ = false;
    QTimer escHoldTimer_;
    QTimer relFlushTimer_;

    KeyboardCallback keyboardCb_;
    PointerRelCallback pointerRelCb_;
    PointerAbsCallback pointerAbsCb_;
};

} // namespace dish::source::input
