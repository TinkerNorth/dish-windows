// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure virtual/loopback controller filter shared across SDL2 and WinHidGateway
// (DESK-EDGE-01..03, ERR-WIRE-14). Zero Qt, SDL, or Win32 dependencies.
//
// Binding ERR-WIRE-14 invariants:
// 1. NEVER unconditionally reject "Steam Virtual Gamepad" (28DE:11FF): suppress
//    it ONLY when another physical pad or HostBuiltInPad is already open in Dish.
// 2. Allowlist isHostBuiltInPad(vid, pid) BEFORE evaluating generic SWD\ /
//    ROOT\SYSTEM\ PnP rejects so ROG Ally / Legion Go / MSI Claw / GPD Win
//    built-in controllers are NEVER blocked.
// 3. Unconditionally reject SDL virtual joysticks, "Dish *", "Satellite Virtual *",
//    "vJoy", "ViGEm", "HIDMaestro", and explicit virtual bus PnP IDs.
// 4. Raw joystick fallback requires buttons >= 4 && (axes >= 2 || hats >= 1) and
//    rejects accelerometers/touchpads/sensors.

#pragma once

#include "core/reducer/HostBuiltInPad.h"

#include <array>
#include <cctype>
#include <cstddef>
#include <string>
#include <string_view>

namespace dish::input {

inline constexpr int kSteamVirtualGamepadVendorId = 0x28DE;
inline constexpr int kSteamVirtualGamepadProductId = 0x11FF;

namespace detail {

inline constexpr unsigned char asciiLowerByte(char ch) noexcept {
    const auto u = static_cast<unsigned char>(ch);
    return (u >= static_cast<unsigned char>('A') && u <= static_cast<unsigned char>('Z'))
               ? static_cast<unsigned char>(
                     u + (static_cast<unsigned char>('a') - static_cast<unsigned char>('A')))
               : u;
}

inline bool equalsIgnoreCase(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) { return false; }
    for (std::size_t i = 0U; i < a.size(); ++i) {
        if (asciiLowerByte(a[i]) != asciiLowerByte(b[i])) { return false; }
    }
    return true;
}

inline bool startsWithIgnoreCase(std::string_view text, std::string_view prefix) noexcept {
    if (text.size() < prefix.size()) { return false; }
    for (std::size_t i = 0U; i < prefix.size(); ++i) {
        if (asciiLowerByte(text[i]) != asciiLowerByte(prefix[i])) { return false; }
    }
    return true;
}

inline bool containsIgnoreCase(std::string_view haystack, std::string_view needle) noexcept {
    if (needle.empty()) { return true; }
    if (needle.size() > haystack.size()) { return false; }
    const std::size_t limit = haystack.size() - needle.size();
    for (std::size_t start = 0U; start <= limit; ++start) {
        bool match = true;
        for (std::size_t j = 0U; j < needle.size(); ++j) {
            if (asciiLowerByte(haystack[start + j]) != asciiLowerByte(needle[j])) {
                match = false;
                break;
            }
        }
        if (match) { return true; }
    }
    return false;
}

} // namespace detail

// Unconditional loopback / virtual driver name match.
// Deliberately does NOT reject "Steam Virtual Gamepad" (ERR-WIRE-14).
inline bool isLoopbackOrVirtualPadName(std::string_view name) noexcept {
    if (name.empty()) { return false; }
    if (detail::startsWithIgnoreCase(name, "dish ") || detail::equalsIgnoreCase(name, "dish")) {
        return true;
    }
    if (detail::startsWithIgnoreCase(name, "satellite virtual ")) { return true; }
    constexpr std::array<std::string_view, 3> kVirtualDrivers{{
        "vjoy",
        "vigem",
        "hidmaestro",
    }};
    for (const std::string_view driver : kVirtualDrivers) {
        if (detail::containsIgnoreCase(name, driver)) { return true; }
    }
    return false;
}

// Identifies Valve's Steam Input virtual controller (28DE:11FF).
// Suppressed ONLY when a real physical pad or HostBuiltInPad is already open.
inline bool isSteamVirtualGamepad(int vendorId, int productId,
                                  std::string_view name = {}) noexcept {
    if (vendorId == kSteamVirtualGamepadVendorId && productId == kSteamVirtualGamepadProductId) {
        return true;
    }
    return !name.empty() && detail::containsIgnoreCase(name, "steam virtual gamepad");
}

// Evaluates PnP / HID device instance paths for virtual/loopback buses.
// Explicitly checks known virtual bus drivers first, then allowlists
// HostBuiltInPad (ROG Ally, Legion Go, MSI Claw, GPD Win, Steam Deck) BEFORE
// rejecting generic SWD\ or ROOT\SYSTEM\ software device enumerators.
inline bool isVirtualPnPDevicePath(std::string_view devicePath, int vendorId = 0,
                                   int productId = 0) {
    if (devicePath.empty()) { return false; }
    constexpr std::array<std::string_view, 5> kExplicitVirtualBuses{{
        "vigembus",
        "hidmaestro",
        "vjoy",
        "satellite/virt-pad-",
        "uhid",
    }};
    for (const std::string_view marker : kExplicitVirtualBuses) {
        if (detail::containsIgnoreCase(devicePath, marker)) { return true; }
    }
    if (dish::reducer::isHostBuiltInPad(vendorId, productId)) { return false; }
    constexpr std::array<std::string_view, 3> kGenericSoftwareRoots{{
        "root\\system\\",
        "root\\",
        "swd\\",
    }};
    for (const std::string_view marker : kGenericSoftwareRoots) {
        if (detail::containsIgnoreCase(devicePath, marker)) { return true; }
    }
    return false;
}

// Verifies a WinHidGateway device-tree ancestor path represents a real physical
// USB controller devnode (or an allowlisted built-in handheld controller), and
// never a ViGEmBus / HIDMaestro / vJoy / ROOT / SWD virtual bus.
inline bool isPhysicalUsbHidAncestor(std::string_view usbAncestorInstanceId,
                                     std::string_view hidInstanceId, int vendorId = 0,
                                     int productId = 0) {
    if (isVirtualPnPDevicePath(hidInstanceId, vendorId, productId)) { return false; }
    if (isVirtualPnPDevicePath(usbAncestorInstanceId, vendorId, productId)) { return false; }
    if (dish::reducer::isHostBuiltInPad(vendorId, productId)) { return true; }
    if (usbAncestorInstanceId.empty()) { return false; }
    return detail::startsWithIgnoreCase(usbAncestorInstanceId, "usb\\vid_") ||
           detail::startsWithIgnoreCase(usbAncestorInstanceId, "bthenum\\") ||
           detail::startsWithIgnoreCase(usbAncestorInstanceId, "bthledevice\\");
}

// Raw SDL_Joystick fallback floor (DESK-EDGE-03): excludes accelerometers,
// gyro sensors, trackpads, and consumer IR remotes while keeping retro pads
// (e.g. 8BitDo D-pad-only with 1 hat + 8 buttons), arcade sticks, and flight sticks.
inline constexpr bool meetsRawJoystickCapabilityFloor(int buttons, int axes, int hats,
                                                      bool isSensorOrTouchpad) noexcept {
    if (isSensorOrTouchpad) { return false; }
    return buttons >= 4 && (axes >= 2 || hats >= 1);
}

struct PadAdmissionFacts {
    std::string_view name;
    std::string_view devicePath;
    int vendorId = 0;
    int productId = 0;
    bool sdlIsVirtual = false;
    bool hasOtherPhysicalOrBuiltInOpen = false;
    bool isRawJoystickFallback = false;
    int buttons = 0;
    int axes = 0;
    int hats = 0;
    bool isSensorOrTouchpad = false;
};

enum class PadAdmissionVerdict : std::uint8_t {
    Accept = 0U,
    RejectVirtualFlag = 1U,
    RejectLoopbackName = 2U,
    RejectVirtualPnP = 3U,
    SuppressSteamVirtualDuplicate = 4U,
    RejectRawCapabilityFloor = 5U,
};

inline PadAdmissionVerdict evaluatePadAdmission(const PadAdmissionFacts& facts) {
    if (facts.sdlIsVirtual) { return PadAdmissionVerdict::RejectVirtualFlag; }
    if (isLoopbackOrVirtualPadName(facts.name)) { return PadAdmissionVerdict::RejectLoopbackName; }
    if (isSteamVirtualGamepad(facts.vendorId, facts.productId, facts.name)) {
        return facts.hasOtherPhysicalOrBuiltInOpen
                   ? PadAdmissionVerdict::SuppressSteamVirtualDuplicate
                   : PadAdmissionVerdict::Accept;
    }
    if (isVirtualPnPDevicePath(facts.devicePath, facts.vendorId, facts.productId)) {
        return PadAdmissionVerdict::RejectVirtualPnP;
    }
    if (facts.isRawJoystickFallback &&
        !meetsRawJoystickCapabilityFloor(facts.buttons, facts.axes, facts.hats,
                                         facts.isSensorOrTouchpad)) {
        return PadAdmissionVerdict::RejectRawCapabilityFloor;
    }
    return PadAdmissionVerdict::Accept;
}

} // namespace dish::input
