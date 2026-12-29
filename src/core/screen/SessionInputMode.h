// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Game Mode vs Desktop Mode state machine & Controller Virtual Mouse
// engine (D-99). Qt-free C++20; zero locks and zero heap allocations.

#pragma once

#include "core/model/Protocol7Wire.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace dish::screen {

enum class SessionInputMode : std::uint8_t {
    Game = 0U,
    Desktop = 1U,
};

enum class ClipboardSyncMode : std::uint8_t {
    Off = 0U,
    Manual = 1U,
    Auto = 2U,
};

inline constexpr std::string_view sessionInputModeName(SessionInputMode mode) noexcept {
    return mode == SessionInputMode::Desktop ? "desktop" : "game";
}

inline constexpr SessionInputMode parseSessionInputMode(std::string_view wire) noexcept {
    return wire == "desktop" ? SessionInputMode::Desktop : SessionInputMode::Game;
}

inline constexpr std::string_view clipboardSyncModeName(ClipboardSyncMode mode) noexcept {
    switch (mode) {
    case ClipboardSyncMode::Manual:
        return "manual";
    case ClipboardSyncMode::Auto:
        return "auto";
    case ClipboardSyncMode::Off:
        break;
    }
    return "off";
}

// Hold Start duration to toggle Game Mode <-> Desktop Mode from a controller.
inline constexpr std::uint64_t kModeSwitchHoldUs = 800'000ULL;
// Hold Esc duration to break out of FPS pointer lock + open Command Overlay.
inline constexpr std::uint64_t kEscUnlockHoldUs = 1'200'000ULL;

struct SessionModeState {
    SessionInputMode mode = SessionInputMode::Game;
    bool userOverridden = false;
    bool pointerLocked = false; // FPS raw relative mouse capture (Game Mode only)
    bool virtualKeyboardOpen = false;
    bool cursorSeparate = false;
    ClipboardSyncMode clipboardMode = ClipboardSyncMode::Off;
    std::uint32_t lastHostEpoch = 0U;

    // Applies an app-kind hint when launching or switching apps ("desktop" ->
    // Desktop Mode, game/launcher -> Game Mode) and clears stale manual override.
    void syncForAppKind(std::string_view appKind, std::string_view sessionModeHint = {}) noexcept {
        userOverridden = false;
        if (sessionModeHint == "desktop" || appKind == "desktop") {
            mode = SessionInputMode::Desktop;
            pointerLocked = false;
        } else {
            mode = SessionInputMode::Game;
            virtualKeyboardOpen = false;
        }
    }

    // Applies a host 0x0020 MSG_SESSION_MODE notification.
    bool applyHostMode(const proto7::SessionModeMessage& msg) noexcept {
        cursorSeparate = (msg.flags & proto7::kSessionModeFlagCursorSeparate) != 0U;
        if (msg.screenEpoch != 0U && msg.screenEpoch < lastHostEpoch) { return false; }
        if (msg.screenEpoch != 0U) { lastHostEpoch = msg.screenEpoch; }
        const SessionInputMode next = msg.mode == proto7::SessionModeWire::Desktop
                                          ? SessionInputMode::Desktop
                                          : SessionInputMode::Game;
        if (msg.reason == proto7::SessionModeReason::GameLaunched ||
            msg.reason == proto7::SessionModeReason::GameExited) {
            userOverridden = false;
        } else if (userOverridden) {
            return false;
        }
        const bool changed = (mode != next);
        mode = next;
        if (mode == SessionInputMode::Desktop) {
            pointerLocked = false;
        } else {
            virtualKeyboardOpen = false;
        }
        return changed;
    }

    // Explicit user switch from Play Command Overlay or Hold Start 800 ms chord.
    proto7::SessionModeMessage setUserMode(SessionInputMode next) noexcept {
        mode = next;
        userOverridden = true;
        if (mode == SessionInputMode::Desktop) {
            pointerLocked = false;
        } else {
            virtualKeyboardOpen = false;
        }
        proto7::SessionModeMessage wire{};
        wire.mode = (mode == SessionInputMode::Desktop) ? proto7::SessionModeWire::Desktop
                                                        : proto7::SessionModeWire::Game;
        wire.reason = proto7::SessionModeReason::UserOverride;
        return wire;
    }

    proto7::SessionModeMessage toggleUserMode() noexcept {
        return setUserMode(mode == SessionInputMode::Game ? SessionInputMode::Desktop
                                                          : SessionInputMode::Game);
    }

    // FPS pointer lock is strictly a Game Mode tool; opening the overlay,
    // switching to Desktop Mode, or losing focus always releases lock cleanly.
    bool setPointerLocked(bool locked) noexcept {
        const bool allowed = locked && mode == SessionInputMode::Game;
        const bool changed = (pointerLocked != allowed);
        pointerLocked = allowed;
        return changed;
    }

    bool shouldSendClipboardAuto() const noexcept {
        return mode == SessionInputMode::Desktop && clipboardMode == ClipboardSyncMode::Auto;
    }
};

// Detects "Hold Start for 800 ms" without firing on short Start taps or
// multi-button overlay chords (e.g. LB+RB+Select+Start).
class ModeChordDetector {
  public:
    bool update(bool startHeld, bool otherChordButtonHeld, std::uint64_t nowUs) noexcept {
        if (!startHeld || otherChordButtonHeld) {
            armed_ = false;
            fired_ = false;
            return false;
        }
        if (!armed_) {
            armed_ = true;
            fired_ = false;
            pressedAtUs_ = nowUs;
            return false;
        }
        if (!fired_ && nowUs >= pressedAtUs_ && (nowUs - pressedAtUs_) >= kModeSwitchHoldUs) {
            fired_ = true;
            return true;
        }
        return false;
    }

    void reset() noexcept {
        armed_ = false;
        fired_ = false;
        pressedAtUs_ = 0ULL;
    }

  private:
    bool armed_ = false;
    bool fired_ = false;
    std::uint64_t pressedAtUs_ = 0ULL;
};

// Controller Virtual Mouse for Desktop Mode (D-99):
//   Right stick -> normalized 0..65535 cursor velocity with deadzone & curve
//   Left stick  -> 2D scroll (wheelV / wheelH)
//   A / R2      -> left click
//   B / L2      -> right click
//   X           -> toggle drag lock (left button held)
//   Y           -> toggle built-in On-Screen Keyboard (rising edge)
struct VirtualMouseInput {
    std::int16_t lsX = 0;
    std::int16_t lsY = 0;
    std::int16_t rsX = 0;
    std::int16_t rsY = 0;
    std::uint8_t lt = 0U;
    std::uint8_t rt = 0U;
    bool btnA = false;
    bool btnB = false;
    bool btnX = false;
    bool btnY = false;
    // Canonical D-99 default: Right stick = cursor, Left stick = scroll.
    // Opt-in accessibility toggle swaps cursor & scroll sticks.
    bool swapSticks = false;
};

struct VirtualMouseOutput {
    bool emitPointerAbs = false;
    proto7::PointerAbsEvent pointerAbs{};
    bool toggleOsk = false;
};

class ControllerVirtualMouse {
  public:
    void reset(std::uint16_t startX = 32768U, std::uint16_t startY = 32768U) noexcept {
        cursorX_ = static_cast<double>(startX);
        cursorY_ = static_cast<double>(startY);
        dragLocked_ = false;
        prevX_ = false;
        prevY_ = false;
        prevButtons_ = 0U;
        scrollAccumV_ = 0.0;
        scrollAccumH_ = 0.0;
    }

    VirtualMouseOutput step(const VirtualMouseInput& in, double dtSec,
                            std::uint32_t eventTimeUs) noexcept {
        VirtualMouseOutput out{};
        const double dt = std::clamp(dtSec, 0.001, 0.050);

        if (in.btnX && !prevX_) { dragLocked_ = !dragLocked_; }
        if (in.btnY && !prevY_) { out.toggleOsk = true; }
        prevX_ = in.btnX;
        prevY_ = in.btnY;

        const std::int16_t cursorStickX = in.swapSticks ? in.lsX : in.rsX;
        const std::int16_t cursorStickY = in.swapSticks ? in.lsY : in.rsY;
        const std::int16_t scrollStickX = in.swapSticks ? in.rsX : in.lsX;
        const std::int16_t scrollStickY = in.swapSticks ? in.rsY : in.lsY;

        const double rx = applyStickCurve(cursorStickX);
        const double ry = applyStickCurve(cursorStickY);
        // Full-screen sweep in ~1.25 s at full deflection (52000 norm units/s).
        constexpr double kCursorSpeed = 52000.0;
        const double prevCurX = cursorX_;
        const double prevCurY = cursorY_;
        cursorX_ = std::clamp(cursorX_ + (rx * kCursorSpeed * dt), 0.0, 65535.0);
        // SDL/XUSB +Y is up; screen +Y is down.
        cursorY_ = std::clamp(cursorY_ - (ry * kCursorSpeed * dt), 0.0, 65535.0);
        const bool moved = static_cast<std::uint16_t>(std::lround(cursorX_)) !=
                               static_cast<std::uint16_t>(std::lround(prevCurX)) ||
                           static_cast<std::uint16_t>(std::lround(cursorY_)) !=
                               static_cast<std::uint16_t>(std::lround(prevCurY));

        const bool leftDown = dragLocked_ || in.btnA || in.rt > 160U;
        const bool rightDown = in.btnB || in.lt > 160U;
        std::uint8_t buttons = 0U;
        if (leftDown) { buttons |= proto7::kPtrBtnLeft; }
        if (rightDown) { buttons |= proto7::kPtrBtnRight; }
        const bool buttonsChanged = (buttons != prevButtons_);
        prevButtons_ = buttons;

        // Scroll stick (Left by default; Right when swapSticks is true):
        // 120 units per notch, up to ~12 notches/sec.
        const double sx = applyStickCurve(scrollStickX);
        const double sy = applyStickCurve(scrollStickY);
        scrollAccumV_ += sy * 1440.0 * dt;
        scrollAccumH_ += sx * 1440.0 * dt;
        std::int16_t wheelV = 0;
        std::int16_t wheelH = 0;
        if (std::fabs(scrollAccumV_) >= 30.0) {
            wheelV = static_cast<std::int16_t>(std::clamp(scrollAccumV_, -1200.0, 1200.0));
            scrollAccumV_ -= static_cast<double>(wheelV);
        }
        if (std::fabs(scrollAccumH_) >= 30.0) {
            wheelH = static_cast<std::int16_t>(std::clamp(scrollAccumH_, -1200.0, 1200.0));
            scrollAccumH_ -= static_cast<double>(wheelH);
        }
        const bool scrolled = (wheelV != 0 || wheelH != 0);

        if (moved || buttonsChanged || scrolled) {
            out.emitPointerAbs = true;
            out.pointerAbs.normX = static_cast<std::uint16_t>(std::lround(cursorX_));
            out.pointerAbs.normY = static_cast<std::uint16_t>(std::lround(cursorY_));
            out.pointerAbs.buttons = buttons;
            out.pointerAbs.flags = 0U;
            if (moved) { out.pointerAbs.flags |= proto7::kPtrAbsFlagHasMove; }
            if (buttonsChanged) { out.pointerAbs.flags |= proto7::kPtrAbsFlagHasButtons; }
            if (scrolled) { out.pointerAbs.flags |= proto7::kPtrAbsFlagHasScroll; }
            out.pointerAbs.wheelV = wheelV;
            out.pointerAbs.wheelH = wheelH;
            out.pointerAbs.seq = ++seq_;
            out.pointerAbs.eventTimeUs = eventTimeUs;
        }
        return out;
    }

    std::uint16_t cursorX() const noexcept {
        return static_cast<std::uint16_t>(std::lround(cursorX_));
    }
    std::uint16_t cursorY() const noexcept {
        return static_cast<std::uint16_t>(std::lround(cursorY_));
    }
    bool dragLocked() const noexcept { return dragLocked_; }

  private:
    static double applyStickCurve(std::int16_t raw) noexcept {
        constexpr double kDeadzone = 0.14;
        const double n = std::clamp(static_cast<double>(raw) / 32767.0, -1.0, 1.0);
        const double mag = std::fabs(n);
        if (mag <= kDeadzone) { return 0.0; }
        const double scaled = (mag - kDeadzone) / (1.0 - kDeadzone);
        // Quadratic precision curve for fine button targeting + fast edge sweeps.
        return std::copysign(scaled * scaled, n);
    }

    double cursorX_ = 32768.0;
    double cursorY_ = 32768.0;
    double scrollAccumV_ = 0.0;
    double scrollAccumH_ = 0.0;
    std::uint16_t seq_ = 0U;
    std::uint8_t prevButtons_ = 0U;
    bool dragLocked_ = false;
    bool prevX_ = false;
    bool prevY_ = false;
};

} // namespace dish::screen
