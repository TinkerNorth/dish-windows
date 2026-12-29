// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/input/DesktopInputCapture.h"

#include <QCoreApplication>
#include <QWindow>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace dish::source::input {

namespace {

bool isPointerLockConsumableMouseMsg(std::uint32_t msg) noexcept {
    switch (msg) {
    case 0x0201U: // WM_LBUTTONDOWN
    case 0x0202U: // WM_LBUTTONUP
    case 0x0203U: // WM_LBUTTONDBLCLK
    case 0x0204U: // WM_RBUTTONDOWN
    case 0x0205U: // WM_RBUTTONUP
    case 0x0206U: // WM_RBUTTONDBLCLK
    case 0x0207U: // WM_MBUTTONDOWN
    case 0x0208U: // WM_MBUTTONUP
    case 0x0209U: // WM_MBUTTONDBLCLK
    case 0x020AU: // WM_MOUSEWHEEL
    case 0x020BU: // WM_XBUTTONDOWN
    case 0x020CU: // WM_XBUTTONUP
    case 0x020DU: // WM_XBUTTONDBLCLK
    case 0x020EU: // WM_MOUSEHWHEEL
        return true;
    default:
        return false;
    }
}

} // namespace

std::uint16_t win32VkToUsbHid(std::uint32_t vk, bool extended, std::uint32_t scanCode) noexcept {
    // A..Z (0x41..0x5A -> HID 0x04..0x1D)
    if (vk >= 0x41U && vk <= 0x5AU) { return static_cast<std::uint16_t>(0x04U + (vk - 0x41U)); }
    // 1..9 (0x31..0x39 -> HID 0x1E..0x26), 0 (0x30 -> HID 0x27)
    if (vk >= 0x31U && vk <= 0x39U) { return static_cast<std::uint16_t>(0x1EU + (vk - 0x31U)); }
    if (vk == 0x30U) { return 0x27U; }
    // F1..F12 (0x70..0x7B -> HID 0x3A..0x45)
    if (vk >= 0x70U && vk <= 0x7BU) { return static_cast<std::uint16_t>(0x3AU + (vk - 0x70U)); }
    // F13..F24 (0x7C..0x87 -> HID 0x68..0x73)
    if (vk >= 0x7CU && vk <= 0x87U) { return static_cast<std::uint16_t>(0x68U + (vk - 0x7CU)); }
    // Numpad 1..9 (0x61..0x69 -> HID 0x59..0x61), Numpad 0 (0x60 -> HID 0x62)
    if (vk >= 0x61U && vk <= 0x69U) { return static_cast<std::uint16_t>(0x59U + (vk - 0x61U)); }
    if (vk == 0x60U) { return 0x62U; }

    switch (vk) {
    case 0x0DU:
        return extended ? 0x58U : 0x28U; // Enter / KP Enter
    case 0x1BU:
        return 0x29U; // Escape
    case 0x08U:
        return 0x2AU; // Backspace
    case 0x09U:
        return 0x2BU; // Tab
    case 0x20U:
        return 0x2CU; // Space
    case 0xBDU:
        return 0x2DU; // Minus
    case 0xBBU:
        return 0x2EU; // Equal
    case 0xDBU:
        return 0x2FU; // [
    case 0xDDU:
        return 0x30U; // ]
    case 0xDCU:
        return 0x31U; // Backslash
    case 0xBAU:
        return 0x33U; // Semicolon
    case 0xDEU:
        return 0x34U; // Apostrophe
    case 0xC0U:
        return 0x35U; // Grave
    case 0xBCU:
        return 0x36U; // Comma
    case 0xBEU:
        return 0x37U; // Period
    case 0xBFU:
        return 0x38U; // Slash
    case 0x14U:
        return 0x39U; // CapsLock
    case 0x2CU:
        return 0x46U; // PrintScreen
    case 0x91U:
        return 0x47U; // ScrollLock
    case 0x13U:
        return 0x48U; // Pause
    case 0x2DU:
        return 0x49U; // Insert
    case 0x24U:
        return 0x4AU; // Home
    case 0x21U:
        return 0x4BU; // PageUp
    case 0x2EU:
        return 0x4CU; // Delete
    case 0x23U:
        return 0x4DU; // End
    case 0x22U:
        return 0x4EU; // PageDown
    case 0x27U:
        return 0x4FU; // Right
    case 0x25U:
        return 0x50U; // Left
    case 0x28U:
        return 0x51U; // Down
    case 0x26U:
        return 0x52U; // Up
    case 0x90U:
        return 0x53U; // NumLock
    case 0x6FU:
        return 0x54U; // KP Divide
    case 0x6AU:
        return 0x55U; // KP Multiply
    case 0x6DU:
        return 0x56U; // KP Subtract
    case 0x6BU:
        return 0x57U; // KP Add
    case 0x6EU:
        return 0x63U; // KP Decimal
    case 0xE2U:
        return 0x64U; // Non-US Backslash (ISO 102)
    case 0x5DU:
        return 0x65U; // Application / Context Menu
    case 0xA2U:
        return 0xE0U; // LCtrl
    case 0x11U:
        return extended ? 0xE4U : 0xE0U; // Ctrl
    case 0xA0U:
        return 0xE1U; // LShift
    case 0x10U:
        return (extended || scanCode == 0x36U) ? 0xE5U : 0xE1U; // Shift (scan 0x36 = RShift)
    case 0xA4U:
        return 0xE2U; // LAlt
    case 0x12U:
        return extended ? 0xE6U : 0xE2U; // Alt
    case 0x5BU:
        return 0xE3U; // LWin
    case 0xA3U:
        return 0xE4U; // RCtrl
    case 0xA1U:
        return 0xE5U; // RShift
    case 0xA5U:
        return 0xE6U; // RAlt
    case 0x5CU:
        return 0xE7U; // RWin
    default:
        return 0U;
    }
}

std::uint16_t xtScanCodeToUsbHid(std::uint32_t makeCode, bool extended) noexcept {
    if (extended) {
        switch (makeCode) {
        case 0x1CU:
            return 0x58U; // KP Enter
        case 0x1DU:
            return 0xE4U; // RCtrl
        case 0x35U:
            return 0x54U; // KP Divide
        case 0x38U:
            return 0xE6U; // RAlt
        case 0x47U:
            return 0x4AU; // Home
        case 0x48U:
            return 0x52U; // Up
        case 0x49U:
            return 0x4BU; // PageUp
        case 0x4BU:
            return 0x50U; // Left
        case 0x4DU:
            return 0x4FU; // Right
        case 0x4FU:
            return 0x4DU; // End
        case 0x50U:
            return 0x51U; // Down
        case 0x51U:
            return 0x4EU; // PageDown
        case 0x52U:
            return 0x49U; // Insert
        case 0x53U:
            return 0x4CU; // Delete
        case 0x5BU:
            return 0xE3U; // LWin
        case 0x5CU:
            return 0xE7U; // RWin
        case 0x5DU:
            return 0x65U; // Menu
        default:
            return 0U;
        }
    }
    switch (makeCode) {
    case 0x01U:
        return 0x29U; // Escape
    case 0x02U:
        return 0x1EU; // 1
    case 0x03U:
        return 0x1FU; // 2
    case 0x04U:
        return 0x20U; // 3
    case 0x05U:
        return 0x21U; // 4
    case 0x06U:
        return 0x22U; // 5
    case 0x07U:
        return 0x23U; // 6
    case 0x08U:
        return 0x24U; // 7
    case 0x09U:
        return 0x25U; // 8
    case 0x0AU:
        return 0x26U; // 9
    case 0x0BU:
        return 0x27U; // 0
    case 0x0CU:
        return 0x2DU; // Minus
    case 0x0DU:
        return 0x2EU; // Equal
    case 0x0EU:
        return 0x2AU; // Backspace
    case 0x0FU:
        return 0x2BU; // Tab
    case 0x10U:
        return 0x14U; // Q
    case 0x11U:
        return 0x1AU; // W (physical W regardless of AZERTY/QWERTZ)
    case 0x12U:
        return 0x08U; // E
    case 0x13U:
        return 0x15U; // R
    case 0x14U:
        return 0x17U; // T
    case 0x15U:
        return 0x1CU; // Y
    case 0x16U:
        return 0x18U; // U
    case 0x17U:
        return 0x0CU; // I
    case 0x18U:
        return 0x12U; // O
    case 0x19U:
        return 0x13U; // P
    case 0x1AU:
        return 0x2FU; // Left bracket
    case 0x1BU:
        return 0x30U; // Right bracket
    case 0x1CU:
        return 0x28U; // Enter
    case 0x1DU:
        return 0xE0U; // LCtrl
    case 0x1EU:
        return 0x04U; // A
    case 0x1FU:
        return 0x16U; // S
    case 0x20U:
        return 0x07U; // D
    case 0x21U:
        return 0x09U; // F
    case 0x22U:
        return 0x0AU; // G
    case 0x23U:
        return 0x0BU; // H
    case 0x24U:
        return 0x0DU; // J
    case 0x25U:
        return 0x0EU; // K
    case 0x26U:
        return 0x0FU; // L
    case 0x27U:
        return 0x33U; // Semicolon
    case 0x28U:
        return 0x34U; // Apostrophe
    case 0x29U:
        return 0x35U; // Grave accent
    case 0x2AU:
        return 0xE1U; // LShift
    case 0x2BU:
        return 0x31U; // Backslash
    case 0x2CU:
        return 0x1DU; // Z
    case 0x2DU:
        return 0x1BU; // X
    case 0x2EU:
        return 0x06U; // C
    case 0x2FU:
        return 0x19U; // V
    case 0x30U:
        return 0x05U; // B
    case 0x31U:
        return 0x11U; // N
    case 0x32U:
        return 0x10U; // M
    case 0x33U:
        return 0x36U; // Comma
    case 0x34U:
        return 0x37U; // Period
    case 0x35U:
        return 0x38U; // Slash
    case 0x36U:
        return 0xE5U; // RShift
    case 0x37U:
        return 0x55U; // KP Multiply
    case 0x38U:
        return 0xE2U; // LAlt
    case 0x39U:
        return 0x2CU; // Space
    case 0x3AU:
        return 0x39U; // CapsLock
    case 0x3BU:
    case 0x3CU:
    case 0x3DU:
    case 0x3EU:
    case 0x3FU:
    case 0x40U:
    case 0x41U:
    case 0x42U:
    case 0x43U:
    case 0x44U:
        return static_cast<std::uint16_t>(0x3AU + (makeCode - 0x3BU)); // F1..F10
    case 0x57U:
        return 0x44U; // F11
    case 0x58U:
        return 0x45U; // F12
    case 0x56U:
        return 0x64U; // ISO Non-US Backslash
    default:
        return 0U;
    }
}

NormalizedPointerPoint normalizeVirtualDesktopPoint(std::int32_t rawX, std::int32_t rawY,
                                                    int virtLeft, int virtTop, int virtWidth,
                                                    int virtHeight, int winLeft, int winTop,
                                                    int winWidth, int winHeight) noexcept {
    if (virtWidth <= 0 || virtHeight <= 0 || winWidth <= 0 || winHeight <= 0) {
        return NormalizedPointerPoint{
            std::clamp(static_cast<double>(rawX) / 65535.0, 0.0, 1.0),
            std::clamp(static_cast<double>(rawY) / 65535.0, 0.0, 1.0),
        };
    }
    const double screenX =
        static_cast<double>(virtLeft) + (static_cast<double>(rawX) / 65535.0) * virtWidth;
    const double screenY =
        static_cast<double>(virtTop) + (static_cast<double>(rawY) / 65535.0) * virtHeight;
    const double nx = (screenX - static_cast<double>(winLeft)) / static_cast<double>(winWidth);
    const double ny = (screenY - static_cast<double>(winTop)) / static_cast<double>(winHeight);
    return NormalizedPointerPoint{std::clamp(nx, 0.0, 1.0), std::clamp(ny, 0.0, 1.0)};
}

DesktopInputCapture::DesktopInputCapture(QObject* parent) : QObject(parent) {
    escHoldTimer_.setSingleShot(true);
    escHoldTimer_.setInterval(static_cast<int>(::dish::screen::kEscUnlockHoldUs / 1000ULL));
    QObject::connect(&escHoldTimer_, &QTimer::timeout, this, [this] {
        if (!escHeld_) { return; }
        escHeld_ = false;
        setPointerLocked(false);
        releaseAllKeys();
        emit commandOverlayRequested();
    });
    relFlushTimer_.setSingleShot(true);
    relFlushTimer_.setInterval(1);
    QObject::connect(&relFlushTimer_, &QTimer::timeout, this, [this] {
        if (pendingRelDx_ == 0 && pendingRelDy_ == 0) { return; }
        flushPendingRelative(rawButtons_, 0, 0, false, steadyNowUs());
    });
}

DesktopInputCapture::~DesktopInputCapture() { detachWindow(); }

std::uint32_t DesktopInputCapture::steadyNowUs() noexcept {
    return static_cast<std::uint32_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

void DesktopInputCapture::attachWindow(QWindow* window) {
    if (window_ == window) { return; }
    detachWindow();
    window_ = window;
    if (window_ != nullptr) {
        if (auto* app = QCoreApplication::instance(); app != nullptr) {
            app->installNativeEventFilter(this);
        }
    }
}

void DesktopInputCapture::detachWindow() {
    escHoldTimer_.stop();
    relFlushTimer_.stop();
    pendingRelDx_ = 0;
    pendingRelDy_ = 0;
    hasRelFlush_ = false;
    escHeld_ = false;
    setPointerLocked(false);
    releaseAllKeys();
    if (window_ != nullptr) {
        if (auto* app = QCoreApplication::instance(); app != nullptr) {
            app->removeNativeEventFilter(this);
        }
        window_ = nullptr;
    }
}

void DesktopInputCapture::setMode(::dish::screen::SessionInputMode mode) {
    const bool wasLocked = state_.pointerLocked;
    state_.mode = mode;
    if (mode == ::dish::screen::SessionInputMode::Desktop) {
        state_.pointerLocked = false;
        if (wasLocked) {
            registerRawMouse(false);
            applyWin32ClipCursor(false);
            emit pointerLockedChanged(false);
        }
    }
}

void DesktopInputCapture::setInteractiveOverlayOpen(bool open) {
    if (interactiveOverlayOpen_ == open) { return; }
    interactiveOverlayOpen_ = open;
    if (open) {
        escHoldTimer_.stop();
        escHeld_ = false;
        setPointerLocked(false);
        releaseAllKeys();
    }
}

void DesktopInputCapture::setPointerLocked(bool locked) {
    if (!state_.setPointerLocked(locked)) { return; }
    if (!state_.pointerLocked) {
        relFlushTimer_.stop();
        if (pendingRelDx_ != 0 || pendingRelDy_ != 0) {
            flushPendingRelative(rawButtons_, 0, 0, false, steadyNowUs());
        }
        hasRelFlush_ = false;
    }
    registerRawMouse(state_.pointerLocked);
    applyWin32ClipCursor(state_.pointerLocked);
    if (!state_.pointerLocked) {
        releaseHeldMouseButtons();
        releaseAllKeys();
    }
    emit pointerLockedChanged(state_.pointerLocked);
}

void DesktopInputCapture::releaseHeldMouseButtons() {
    if (rawButtons_ == 0U) { return; }
    rawButtons_ = 0U;
    if (pointerRelCb_) { flushPendingRelative(0U, 0, 0, true, steadyNowUs()); }
}

void DesktopInputCapture::flushPendingRelative(std::uint8_t buttons, std::int16_t wheelV,
                                               std::int16_t wheelH, bool btnChanged,
                                               std::uint32_t nowUs) {
    relFlushTimer_.stop();
    if (!pointerRelCb_) {
        pendingRelDx_ = 0;
        pendingRelDy_ = 0;
        return;
    }
    const std::int32_t dx = pendingRelDx_;
    const std::int32_t dy = pendingRelDy_;
    pendingRelDx_ = 0;
    pendingRelDy_ = 0;
    lastRelFlushUs_ = nowUs;
    hasRelFlush_ = true;

    proto7::PointerRelEvent rel{};
    rel.dx = static_cast<std::int16_t>(std::clamp<std::int32_t>(dx, -32767, 32767));
    rel.dy = static_cast<std::int16_t>(std::clamp<std::int32_t>(dy, -32767, 32767));
    rel.buttons = buttons;
    rel.flags = static_cast<std::uint8_t>(
        static_cast<unsigned int>(proto7::kPtrRelFlagRawGameDelta) |
        (btnChanged ? static_cast<unsigned int>(proto7::kPtrRelFlagHasButtons) : 0U));
    rel.wheelV = wheelV;
    rel.wheelH = wheelH;
    rel.eventTimeUs = nowUs;
    pointerRelCb_(rel);
}

void DesktopInputCapture::releaseAllKeys() {
    modifiers_ = 0U;
    if (!keyboardCb_) { return; }
    proto7::KeyboardEvent ev{};
    ev.hidUsage = 0U;
    ev.flags = proto7::kKeyFlagReleaseAll;
    ev.modifiers = 0U;
    ev.seq = ++keySeq_;
    ev.eventTimeUs = steadyNowUs();
    keyboardCb_(ev);
}

void DesktopInputCapture::emitAbsolutePointer(double normX01, double normY01, std::uint8_t buttons,
                                              std::int16_t wheelV, std::int16_t wheelH,
                                              bool hasMove, bool hasButtons, bool hasScroll) {
    if (!pointerAbsCb_) { return; }
    proto7::PointerAbsEvent ev{};
    ev.normX = static_cast<std::uint16_t>(std::clamp(std::lround(normX01 * 65535.0), 0L, 65535L));
    ev.normY = static_cast<std::uint16_t>(std::clamp(std::lround(normY01 * 65535.0), 0L, 65535L));
    ev.buttons = buttons;
    ev.flags = 0U;
    if (hasMove) { ev.flags |= proto7::kPtrAbsFlagHasMove; }
    if (hasButtons) { ev.flags |= proto7::kPtrAbsFlagHasButtons; }
    if (hasScroll) { ev.flags |= proto7::kPtrAbsFlagHasScroll; }
    ev.wheelV = wheelV;
    ev.wheelH = wheelH;
    ev.seq = ++absSeq_;
    ev.eventTimeUs = steadyNowUs();
    pointerAbsCb_(ev);
}

void DesktopInputCapture::applyWin32ClipCursor(bool lock) {
#ifdef _WIN32
    if (!lock || window_ == nullptr || window_->handle() == nullptr) {
        ::ClipCursor(nullptr);
        return;
    }
    auto* hwnd = reinterpret_cast<HWND>(window_->winId());
    RECT rc{};
    if (::GetClientRect(hwnd, &rc) != FALSE) {
        POINT tl{rc.left, rc.top};
        POINT br{rc.right, rc.bottom};
        ::ClientToScreen(hwnd, &tl);
        ::ClientToScreen(hwnd, &br);
        RECT screenRc{tl.x, tl.y, br.x, br.y};
        ::ClipCursor(&screenRc);
    }
#else
    static_cast<void>(lock);
#endif
}

void DesktopInputCapture::registerRawMouse(bool enable) {
#ifdef _WIN32
    if (rawMouseRegistered_ == enable) { return; }
    RAWINPUTDEVICE rid{};
    rid.usUsagePage = 0x01U; // Generic Desktop Controls
    rid.usUsage = 0x02U;     // Mouse
    if (enable && window_ != nullptr && window_->handle() != nullptr) {
        rid.dwFlags = 0UL;
        rid.hwndTarget = reinterpret_cast<HWND>(window_->winId());
    } else {
        rid.dwFlags = RIDEV_REMOVE;
        rid.hwndTarget = nullptr;
    }
    if (::RegisterRawInputDevices(&rid, 1U, static_cast<UINT>(sizeof(rid))) != FALSE) {
        rawMouseRegistered_ = enable;
    }
#else
    static_cast<void>(enable);
#endif
}

bool DesktopInputCapture::handleWin32Message(std::uint32_t message, std::uintptr_t wParam,
                                             std::uintptr_t lParam, std::uint8_t modOverride,
                                             bool useModOverride) {
    constexpr std::uint32_t kWmMove = 0x0003U;
    constexpr std::uint32_t kWmSize = 0x0005U;
    constexpr std::uint32_t kWmKillFocus = 0x0008U;
    constexpr std::uint32_t kWmActivateApp = 0x001CU;
    constexpr std::uint32_t kWmKeyDown = 0x0100U;
    constexpr std::uint32_t kWmKeyUp = 0x0101U;
    constexpr std::uint32_t kWmSysKeyDown = 0x0104U;
    constexpr std::uint32_t kWmSysKeyUp = 0x0105U;
    constexpr std::uint32_t kWmCaptureChanged = 0x0215U;
    constexpr std::uint32_t kWmWtsSessionChange = 0x02B1U;
    constexpr std::uint32_t kWmDpiChanged = 0x02E0U;

    if (message == kWmKillFocus || message == kWmCaptureChanged || message == kWmWtsSessionChange ||
        (message == kWmActivateApp && wParam == 0U)) {
        escHoldTimer_.stop();
        escHeld_ = false;
        setPointerLocked(false);
        releaseHeldMouseButtons();
        releaseAllKeys();
        return false;
    }

    if (message == kWmMove || message == kWmSize || message == kWmDpiChanged) {
        if (state_.pointerLocked && !interactiveOverlayOpen_) { applyWin32ClipCursor(true); }
        return false;
    }

    // Swallow local mouse button & wheel messages while FPS pointer lock is
    // engaged so raw clicks never click through to Qt Quick / PlaySurface.
    if (state_.pointerLocked && !interactiveOverlayOpen_ &&
        isPointerLockConsumableMouseMsg(message)) {
        return true;
    }

    if (message == kWmKeyDown || message == kWmSysKeyDown || message == kWmKeyUp ||
        message == kWmSysKeyUp) {
        const bool down = (message == kWmKeyDown || message == kWmSysKeyDown);
        const bool repeat = down && ((lParam & (std::uintptr_t{1U} << 30U)) != 0U);
        const bool extended = ((lParam & (std::uintptr_t{1U} << 24U)) != 0U);
        const auto scanCode = static_cast<std::uint32_t>((lParam >> 16U) & 0xFFU);
        const auto vk = static_cast<std::uint32_t>(wParam);

        std::uint8_t nextMods = 0U;
        if (useModOverride) {
            nextMods = modOverride;
        } else {
#ifdef _WIN32
            const auto keyDown = [](int vkCode) noexcept {
                return (static_cast<std::uint16_t>(::GetKeyState(vkCode)) & 0x8000U) != 0U;
            };
            if (keyDown(VK_LCONTROL)) { nextMods |= 0x01U; }
            if (keyDown(VK_LSHIFT)) { nextMods |= 0x02U; }
            if (keyDown(VK_LMENU)) { nextMods |= 0x04U; }
            if (keyDown(VK_LWIN)) { nextMods |= 0x08U; }
            if (keyDown(VK_RCONTROL)) { nextMods |= 0x10U; }
            if (keyDown(VK_RSHIFT)) { nextMods |= 0x20U; }
            if (keyDown(VK_RMENU)) { nextMods |= 0x40U; }
            if (keyDown(VK_RWIN)) { nextMods |= 0x80U; }
#endif
        }
        const bool ctrl = (static_cast<unsigned int>(nextMods) & 0x11U) != 0U;
        const bool shift = (static_cast<unsigned int>(nextMods) & 0x22U) != 0U;
        const bool alt = (static_cast<unsigned int>(nextMods) & 0x44U) != 0U;

        // Global Play window hotkeys:
        //   Ctrl+Shift+O       -> Command Overlay (unlock + release held keys)
        //   Ctrl+Alt+Shift+G   -> Toggle FPS pointer lock (Game Mode)
        if (down && !repeat && ctrl && shift && !alt && vk == static_cast<std::uint32_t>('O')) {
            setPointerLocked(false);
            releaseAllKeys();
            emit commandOverlayRequested();
            return true;
        }
        if (down && !repeat && ctrl && alt && shift && vk == static_cast<std::uint32_t>('G')) {
            setPointerLocked(!state_.pointerLocked);
            return true;
        }

        // Hold Esc 1.2 s unlocks FPS pointer lock or exits Desktop Mode grab +
        // opens Command Overlay.
        constexpr std::uint32_t kVkEscape = 0x1BU;
        if (vk == kVkEscape) {
            if (down && !repeat && !interactiveOverlayOpen_ &&
                (state_.pointerLocked ||
                 state_.mode == ::dish::screen::SessionInputMode::Desktop)) {
                escHeld_ = true;
                escHoldTimer_.start();
            } else if (!down) {
                escHeld_ = false;
                escHoldTimer_.stop();
            }
        }

        modifiers_ = nextMods;

        if (!interactiveOverlayOpen_ && keyboardCb_ &&
            (state_.mode == ::dish::screen::SessionInputMode::Desktop || state_.pointerLocked)) {
            if (state_.pointerLocked && (pendingRelDx_ != 0 || pendingRelDy_ != 0)) {
                flushPendingRelative(rawButtons_, 0, 0, false, steadyNowUs());
            }
            // DESK-EDGE-23: In FPS Pointer Lock (Game Mode), map physical XT/AT
            // scan codes first so WASD matches physical keys on AZERTY/QWERTZ.
            std::uint16_t hid = 0U;
            if (state_.pointerLocked && scanCode != 0U) {
                hid = xtScanCodeToUsbHid(scanCode, extended);
            }
            if (hid == 0U) { hid = win32VkToUsbHid(vk, extended, scanCode); }
            if (hid != 0U) {
                proto7::KeyboardEvent ev{};
                ev.hidUsage = hid;
                ev.flags = static_cast<std::uint8_t>(
                    (down ? static_cast<unsigned int>(proto7::kKeyFlagDown) : 0U) |
                    (repeat ? static_cast<unsigned int>(proto7::kKeyFlagAutoRepeat) : 0U));
                ev.modifiers = modifiers_;
                ev.seq = ++keySeq_;
                ev.eventTimeUs = steadyNowUs();
                keyboardCb_(ev);
                // Consume forwarded key messages so Tab / Esc / F11 / Shift+F10 /
                // Alt+F4 never leak locally to the Play window in Desktop Mode or
                // FPS Pointer Lock.
                return true;
            }
        }
    }
    return false;
}

bool DesktopInputCapture::nativeEventFilter(const QByteArray& eventType, void* message,
                                            qintptr* /*result*/) {
#ifdef _WIN32
    if (window_ == nullptr || message == nullptr || window_->handle() == nullptr) { return false; }
    if (eventType != QByteArrayLiteral("windows_generic_MSG") &&
        eventType != QByteArrayLiteral("windows_dispatcher_MSG")) {
        return false;
    }
    const auto* msg = static_cast<const MSG*>(message);
    auto* targetHwnd = reinterpret_cast<HWND>(window_->winId());
    if (msg->hwnd != targetHwnd) { return false; }

    if (msg->message == WM_INPUT && state_.pointerLocked && !interactiveOverlayOpen_ &&
        pointerRelCb_) {
        UINT size = 0U;
        if (::GetRawInputData(reinterpret_cast<HRAWINPUT>(msg->lParam), RID_INPUT, nullptr, &size,
                              static_cast<UINT>(sizeof(RAWINPUTHEADER))) == 0U &&
            size > 0U && size <= 256U) {
            std::array<std::uint8_t, 256> buf{};
            if (::GetRawInputData(reinterpret_cast<HRAWINPUT>(msg->lParam), RID_INPUT, buf.data(),
                                  &size, static_cast<UINT>(sizeof(RAWINPUTHEADER))) == size) {
                const auto* raw = reinterpret_cast<const RAWINPUT*>(buf.data());
                if (raw->header.dwType == RIM_TYPEMOUSE) {
                    const RAWMOUSE& m = raw->data.mouse;
                    const auto btnFlags = static_cast<std::uint32_t>(m.usButtonFlags);
                    std::uint8_t nextBtns = rawButtons_;
                    if ((btnFlags & static_cast<std::uint32_t>(RI_MOUSE_LEFT_BUTTON_DOWN)) != 0U) {
                        nextBtns |= proto7::kPtrBtnLeft;
                    }
                    if ((btnFlags & static_cast<std::uint32_t>(RI_MOUSE_LEFT_BUTTON_UP)) != 0U) {
                        nextBtns &= static_cast<std::uint8_t>(
                            ~static_cast<unsigned int>(proto7::kPtrBtnLeft));
                    }
                    if ((btnFlags & static_cast<std::uint32_t>(RI_MOUSE_RIGHT_BUTTON_DOWN)) != 0U) {
                        nextBtns |= proto7::kPtrBtnRight;
                    }
                    if ((btnFlags & static_cast<std::uint32_t>(RI_MOUSE_RIGHT_BUTTON_UP)) != 0U) {
                        nextBtns &= static_cast<std::uint8_t>(
                            ~static_cast<unsigned int>(proto7::kPtrBtnRight));
                    }
                    if ((btnFlags & static_cast<std::uint32_t>(RI_MOUSE_MIDDLE_BUTTON_DOWN)) !=
                        0U) {
                        nextBtns |= proto7::kPtrBtnMiddle;
                    }
                    if ((btnFlags & static_cast<std::uint32_t>(RI_MOUSE_MIDDLE_BUTTON_UP)) != 0U) {
                        nextBtns &= static_cast<std::uint8_t>(
                            ~static_cast<unsigned int>(proto7::kPtrBtnMiddle));
                    }
                    if ((btnFlags & static_cast<std::uint32_t>(RI_MOUSE_BUTTON_4_DOWN)) != 0U) {
                        nextBtns |= proto7::kPtrBtnX1;
                    }
                    if ((btnFlags & static_cast<std::uint32_t>(RI_MOUSE_BUTTON_4_UP)) != 0U) {
                        nextBtns &= static_cast<std::uint8_t>(
                            ~static_cast<unsigned int>(proto7::kPtrBtnX1));
                    }
                    if ((btnFlags & static_cast<std::uint32_t>(RI_MOUSE_BUTTON_5_DOWN)) != 0U) {
                        nextBtns |= proto7::kPtrBtnX2;
                    }
                    if ((btnFlags & static_cast<std::uint32_t>(RI_MOUSE_BUTTON_5_UP)) != 0U) {
                        nextBtns &= static_cast<std::uint8_t>(
                            ~static_cast<unsigned int>(proto7::kPtrBtnX2));
                    }

                    std::int16_t wheelV = 0;
                    std::int16_t wheelH = 0;
                    if ((btnFlags & static_cast<std::uint32_t>(RI_MOUSE_WHEEL)) != 0U) {
                        wheelV = static_cast<std::int16_t>(m.usButtonData);
                    }
                    if ((btnFlags & static_cast<std::uint32_t>(RI_MOUSE_HWHEEL)) != 0U) {
                        wheelH = static_cast<std::int16_t>(m.usButtonData);
                    }

                    const bool btnChanged = (nextBtns != rawButtons_);
                    rawButtons_ = nextBtns;
                    const bool isAbsolute = (static_cast<unsigned int>(m.usFlags) &
                                             static_cast<unsigned int>(MOUSE_MOVE_ABSOLUTE)) != 0U;
                    if (isAbsolute) {
                        const bool isVirtualDesktop =
                            (static_cast<unsigned int>(m.usFlags) &
                             static_cast<unsigned int>(MOUSE_VIRTUAL_DESKTOP)) != 0U;
                        double normX =
                            std::clamp(static_cast<double>(m.lLastX) / 65535.0, 0.0, 1.0);
                        double normY =
                            std::clamp(static_cast<double>(m.lLastY) / 65535.0, 0.0, 1.0);
                        if (isVirtualDesktop && targetHwnd != nullptr) {
                            RECT rc{};
                            if (::GetClientRect(targetHwnd, &rc) != FALSE) {
                                POINT tl{rc.left, rc.top};
                                POINT br{rc.right, rc.bottom};
                                ::ClientToScreen(targetHwnd, &tl);
                                ::ClientToScreen(targetHwnd, &br);
                                const auto pt = normalizeVirtualDesktopPoint(
                                    m.lLastX, m.lLastY, ::GetSystemMetrics(SM_XVIRTUALSCREEN),
                                    ::GetSystemMetrics(SM_YVIRTUALSCREEN),
                                    ::GetSystemMetrics(SM_CXVIRTUALSCREEN),
                                    ::GetSystemMetrics(SM_CYVIRTUALSCREEN), tl.x, tl.y, br.x - tl.x,
                                    br.y - tl.y);
                                normX = pt.normX;
                                normY = pt.normY;
                            }
                        }
                        emitAbsolutePointer(normX, normY, rawButtons_, wheelV, wheelH, true,
                                            btnChanged, wheelV != 0 || wheelH != 0);
                    } else {
                        // Coalesce high-polling (2-8 kHz) relative deltas to <= 1 kHz,
                        // flushing immediately on any button edge or wheel event.
                        pendingRelDx_ = std::clamp<std::int32_t>(
                            pendingRelDx_ + static_cast<std::int32_t>(m.lLastX), -32767, 32767);
                        pendingRelDy_ = std::clamp<std::int32_t>(
                            pendingRelDy_ + static_cast<std::int32_t>(m.lLastY), -32767, 32767);
                        const std::uint32_t nowUs = steadyNowUs();
                        const bool due = !hasRelFlush_ || ((nowUs - lastRelFlushUs_) >= 1000U);
                        if (btnChanged || wheelV != 0 || wheelH != 0 || due) {
                            flushPendingRelative(rawButtons_, wheelV, wheelH, btnChanged, nowUs);
                        } else if (!relFlushTimer_.isActive()) {
                            relFlushTimer_.start();
                        }
                    }
                }
            }
        }
        return false;
    }

    return handleWin32Message(static_cast<std::uint32_t>(msg->message),
                              static_cast<std::uintptr_t>(msg->wParam),
                              static_cast<std::uintptr_t>(msg->lParam));
#else
    static_cast<void>(eventType);
    static_cast<void>(message);
    return false;
#endif
}

} // namespace dish::source::input
