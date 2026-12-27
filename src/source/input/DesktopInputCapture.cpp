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

std::uint16_t win32VkToUsbHid(std::uint32_t vk, bool extended) noexcept {
    // A..Z (0x41..0x5A -> HID 0x04..0x1D)
    if (vk >= 0x41U && vk <= 0x5AU) { return static_cast<std::uint16_t>(0x04U + (vk - 0x41U)); }
    // 1..9 (0x31..0x39 -> HID 0x1E..0x26), 0 (0x30 -> HID 0x27)
    if (vk >= 0x31U && vk <= 0x39U) { return static_cast<std::uint16_t>(0x1EU + (vk - 0x31U)); }
    if (vk == 0x30U) { return 0x27U; }
    // F1..F12 (0x70..0x7B -> HID 0x3A..0x45)
    if (vk >= 0x70U && vk <= 0x7BU) { return static_cast<std::uint16_t>(0x3AU + (vk - 0x70U)); }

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
    case 0xA2U:
        return 0xE0U; // LCtrl
    case 0x11U:
        return extended ? 0xE4U : 0xE0U; // Ctrl
    case 0xA0U:
        return 0xE1U; // LShift
    case 0x10U:
        return extended ? 0xE5U : 0xE1U; // Shift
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
    if (!state_.pointerLocked) { releaseAllKeys(); }
    emit pointerLockedChanged(state_.pointerLocked);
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

    if (msg->message == WM_KILLFOCUS || (msg->message == WM_ACTIVATEAPP && msg->wParam == FALSE)) {
        escHoldTimer_.stop();
        escHeld_ = false;
        setPointerLocked(false);
        releaseAllKeys();
        return false;
    }

    if (msg->message == WM_INPUT && state_.pointerLocked && pointerRelCb_) {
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
                        const double normX =
                            std::clamp(static_cast<double>(m.lLastX) / 65535.0, 0.0, 1.0);
                        const double normY =
                            std::clamp(static_cast<double>(m.lLastY) / 65535.0, 0.0, 1.0);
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

    if (msg->message == WM_KEYDOWN || msg->message == WM_SYSKEYDOWN || msg->message == WM_KEYUP ||
        msg->message == WM_SYSKEYUP) {
        const bool down = (msg->message == WM_KEYDOWN || msg->message == WM_SYSKEYDOWN);
        const auto lp = static_cast<std::uintptr_t>(msg->lParam);
        const bool repeat = down && ((lp & (std::uintptr_t{1U} << 30U)) != 0U);
        const bool extended = ((lp & (std::uintptr_t{1U} << 24U)) != 0U);
        const auto vk = static_cast<std::uint32_t>(msg->wParam);

        const auto keyDown = [](int vkCode) noexcept {
            return (static_cast<std::uint16_t>(::GetKeyState(vkCode)) & 0x8000U) != 0U;
        };
        const bool ctrl = keyDown(VK_CONTROL);
        const bool shift = keyDown(VK_SHIFT);
        const bool alt = keyDown(VK_MENU);

        // Global Play window hotkeys:
        //   Ctrl+Shift+O       -> Command Overlay
        //   Ctrl+Alt+Shift+G   -> Toggle FPS pointer lock (Game Mode)
        if (down && !repeat && ctrl && shift && !alt && vk == 'O') {
            setPointerLocked(false);
            emit commandOverlayRequested();
            return true;
        }
        if (down && !repeat && ctrl && alt && shift && vk == 'G') {
            setPointerLocked(!state_.pointerLocked);
            return true;
        }

        // Hold Esc 1.2 s unlocks FPS pointer lock + opens Command Overlay.
        if (vk == VK_ESCAPE) {
            if (down && !repeat && state_.pointerLocked) {
                escHeld_ = true;
                escHoldTimer_.start();
            } else if (!down) {
                escHeld_ = false;
                escHoldTimer_.stop();
            }
        }

        // Update HID modifier bitmask.
        std::uint8_t nextMods = 0U;
        if (keyDown(VK_LCONTROL)) { nextMods |= 0x01U; }
        if (keyDown(VK_LSHIFT)) { nextMods |= 0x02U; }
        if (keyDown(VK_LMENU)) { nextMods |= 0x04U; }
        if (keyDown(VK_LWIN)) { nextMods |= 0x08U; }
        if (keyDown(VK_RCONTROL)) { nextMods |= 0x10U; }
        if (keyDown(VK_RSHIFT)) { nextMods |= 0x20U; }
        if (keyDown(VK_RMENU)) { nextMods |= 0x40U; }
        if (keyDown(VK_RWIN)) { nextMods |= 0x80U; }
        modifiers_ = nextMods;

        if (keyboardCb_ &&
            (state_.mode == ::dish::screen::SessionInputMode::Desktop || state_.pointerLocked)) {
            if (state_.pointerLocked && (pendingRelDx_ != 0 || pendingRelDy_ != 0)) {
                flushPendingRelative(rawButtons_, 0, 0, false, steadyNowUs());
            }
            const std::uint16_t hid = win32VkToUsbHid(vk, extended);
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
            }
        }
    }
#else
    static_cast<void>(eventType);
    static_cast<void>(message);
#endif
    return false;
}

} // namespace dish::source::input
