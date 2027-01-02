// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// How SDL reaches a pad, read once when it opens, and which way its rumble goes.
//
// SDL 2.32 signs byte 14 of a pad's GUID with the driver that opened it, and an XInput pad's path
// names its place there (src/joystick). The player index is no substitute: it is a seat SDL deals
// out to every pad, and for Steam's virtual ones not XInput's number either.

#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace dish::input {

enum class PadDriver : std::uint8_t {
    DirectInput,
    HidApi,
    RawInput,
    Virtual,
    WindowsGamingInput,
    XInput,
};

struct PadTransport {
    PadDriver driver = PadDriver::DirectInput;
    // Which of XInput's four pads it is, 0 to 3, on that driver alone.
    std::optional<std::uint8_t> xinputSlot;

    bool operator==(const PadTransport&) const = default;
};

constexpr std::optional<std::uint8_t> xinputSlotOfPath(std::string_view path) noexcept {
    constexpr std::string_view kPlace = "XInput#";
    if (path.size() != kPlace.size() + 1 || !path.starts_with(kPlace)) { return std::nullopt; }
    const char slot = path.back();
    if (slot < '0' || slot > '3') { return std::nullopt; }
    return static_cast<std::uint8_t>(slot - '0');
}

// `signature` is byte 14 of the GUID. DirectInput signs nothing, and a pad without a vendor id has
// a letter of its name there.
constexpr PadTransport padTransportOf(std::uint8_t signature, std::string_view path) noexcept {
    switch (signature) {
    case 'h':
        return {PadDriver::HidApi, std::nullopt};
    case 'r':
        return {PadDriver::RawInput, std::nullopt};
    case 'v':
        return {PadDriver::Virtual, std::nullopt};
    case 'w':
        return {PadDriver::WindowsGamingInput, std::nullopt};
    case 'x':
        return {PadDriver::XInput, xinputSlotOfPath(path)};
    default:
        return {PadDriver::DirectInput, std::nullopt};
    }
}

constexpr std::string_view padDriverName(PadDriver driver) noexcept {
    switch (driver) {
    case PadDriver::DirectInput:
        return "dinput";
    case PadDriver::HidApi:
        return "hidapi";
    case PadDriver::RawInput:
        return "rawinput";
    case PadDriver::Virtual:
        return "virtual";
    case PadDriver::WindowsGamingInput:
        return "wgi";
    case PadDriver::XInput:
        return "xinput";
    }
    return "unknown";
}

// The XInput pad to vibrate without SDL, whose call waits for the lock its input thread holds.
// None: only SDL knows which pad it opened, so the rumble goes through SDL.
constexpr std::optional<std::uint8_t> directRumbleSlot(const PadTransport& transport) noexcept {
    return transport.xinputSlot;
}

} // namespace dish::input
