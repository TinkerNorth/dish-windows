// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure, SDL-free capture thresholds and hat constants shared by
// core/input/CaptureMode.h and Input/JoystickMapping.{h,cpp}.

#pragma once

#include "core/Bits.h"

#include <cstdint>

namespace dish::input {

// Mirrored from SDL_hat.h so core/ stays SDL-free; these are stable public
// constants in SDL2, not an implementation detail that can drift.
namespace hat {
inline constexpr std::uint8_t kCentered = 0x00;
inline constexpr std::uint8_t kUp = 0x01;
inline constexpr std::uint8_t kRight = 0x02;
inline constexpr std::uint8_t kDown = 0x04;
inline constexpr std::uint8_t kLeft = 0x08;
} // namespace hat

// Mirrors the bridge's rawJoystickInput `kind` argument so the UI never
// hard-codes the integers.
enum class CaptureKind : std::uint8_t { Axis = 0, Button = 1, Hat = 2 };

// ~half the int16 range, well above the ~10% stick-flat noise floor, so a
// resting axis (even a trigger resting at the negative extreme) never
// self-assigns.
inline constexpr int kCaptureAxisThreshold = 16000;

// Deliberate-press gate so resting-axis jitter never self-assigns.
inline constexpr bool captureAxisPasses(int value) noexcept {
    const int mag = value < 0 ? -value : value;
    return mag > kCaptureAxisThreshold;
}

// Always true: SDL only raises SDL_JOYBUTTONDOWN on a real press. A named
// predicate so the bridge and tests share one definition.
inline constexpr bool captureButtonPasses() noexcept { return true; }

// A release back to center is not an assignment. `hatValue` is an SDL_HAT_*
// bitmask.
inline constexpr bool captureHatPasses(int hatValue) noexcept {
    return bits::lowByte(bits::asUint32(hatValue)) != hat::kCentered;
}

} // namespace dish::input
