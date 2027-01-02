// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Windows HID collection admission, report-id classification, and
// descriptor-caps field mapping extracted from source/usb/WinHidGateway.cpp
// (WIN-13). Zero Win32 SDK headers and zero Qt headers so the full decision
// space is exhaustively unit-tested under DishCoreTests without hardware.

#pragma once

#include "core/controllerdb/PadModel.h"
#include "core/input/HidTransport.h"
#include "core/input/UsbHidLayout.h"
#include "core/input/UsbReportParsers.h"
#include "core/reducer/UsbPathMachine.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace dish::input::winhid {

inline constexpr std::uint16_t kUsagePageGenericDesktop = 0x01;
inline constexpr std::uint16_t kUsagePageSimulation = 0x02;
inline constexpr std::uint16_t kUsagePageButton = 0x09;
inline constexpr std::uint16_t kUsagePageVendor = 0xFF00;

inline constexpr std::uint16_t kUsageJoystick = 0x04;
inline constexpr std::uint16_t kUsageGamepad = 0x05;

inline constexpr std::uint16_t kUsageX = 0x30;
inline constexpr std::uint16_t kUsageY = 0x31;
inline constexpr std::uint16_t kUsageZ = 0x32;
inline constexpr std::uint16_t kUsageRx = 0x33;
inline constexpr std::uint16_t kUsageRy = 0x34;
inline constexpr std::uint16_t kUsageRz = 0x35;
inline constexpr std::uint16_t kUsageHatSwitch = 0x39;
inline constexpr std::uint16_t kUsageAccelerator = 0xC4;
inline constexpr std::uint16_t kUsageBrake = 0xC5;

// Microsoft's vendor id. Xbox pads belong to XInput, not the raw-HID path.
inline constexpr int kVidMicrosoft = 0x045E;

inline constexpr int kNoInterface = -1;

constexpr bool isMicrosoftHidVendor(int vendorId) noexcept { return vendorId == kVidMicrosoft; }

// Whether a HID top-level collection's UsagePage/Usage matches the collection
// that `parser` decodes:
// - 2015 Steam Controller: vendor-defined page 0xFF00 (excluding keyboard/mouse).
// - 2026 Steam Controller (Triton): any vendor-defined page >= 0xFF00.
// - All other families: Generic Desktop (0x01) Gamepad (0x05) or Joystick (0x04).
constexpr bool collectionMatchesParser(std::uint16_t usagePage, std::uint16_t usage,
                                       usbparse::HidParser parser) noexcept {
    if (parser == usbparse::HidParser::SteamController) { return usagePage == kUsagePageVendor; }
    if (parser == usbparse::HidParser::SteamTriton) { return usagePage >= kUsagePageVendor; }
    return usagePage == kUsagePageGenericDesktop &&
           (usage == kUsageGamepad || usage == kUsageJoystick);
}

// Whether the HID device path carries a pad: every non-receiver collection does;
// a Steam Controller receiver only carries pads on its declared receiver slots.
inline bool pathCarriesPad(std::string_view path, const controllerdb::PadModel& model) {
    if (!model.isReceiver()) { return true; }
    const int iface = hidInterfaceNumberFromPath(path).value_or(kNoInterface);
    return model.receiverSlots().holds(iface);
}

// Maps an unsuccessful claim open to the USB FSM failure reason:
// ERROR_ACCESS_DENIED on an observed device is PermissionDenied; every other
// miss or contention folds to Busy.
constexpr reducer::DirectClaimFailure classifyClaimFailure(bool sawDevice,
                                                           bool accessDenied) noexcept {
    return (sawDevice && accessDenied) ? reducer::DirectClaimFailure::PermissionDenied
                                       : reducer::DirectClaimFailure::Busy;
}

// For id-less HID collections, Windows ReadFile prepends a synthetic 0x00
// report-id byte that was never on the wire. Strip it when present.
inline void stripPrependedReportId(const std::uint8_t*& data, std::size_t& len) noexcept {
    if (data != nullptr && len > 1U && data[0] == 0x00U) {
        data += 1U;
        len -= 1U;
    }
}

// True iff the collection declares at least one input value or button cap and
// every declared input cap has ReportID == 0 (meaning the wire carries no
// report-id byte and Windows prepends 0x00 on ReadFile).
inline bool inputCapsHaveNoReportId(std::span<const std::uint8_t> valueReportIds,
                                    std::span<const std::uint8_t> buttonReportIds) noexcept {
    if (valueReportIds.empty() && buttonReportIds.empty()) { return false; }
    for (const std::uint8_t id : valueReportIds) {
        if (id != 0U) { return false; }
    }
    for (const std::uint8_t id : buttonReportIds) {
        if (id != 0U) { return false; }
    }
    return true;
}

// Platform-neutral projection of Windows HIDP_VALUE_CAPS.
struct GenericHidValueCap {
    std::uint16_t usagePage = 0;
    std::uint16_t usageMin = 0;
    std::uint16_t usageMax = 0;
    bool isRange = false;
    std::uint8_t bitSize = 0;
    std::int32_t logicalMin = 0;
    std::int32_t logicalMax = 0;
};

// Platform-neutral projection of Windows HIDP_BUTTON_CAPS.
struct GenericHidButtonCap {
    std::uint16_t usagePage = 0;
    std::uint16_t usageMin = 0;
    std::uint16_t usageMax = 0;
    bool isRange = false;
};

// Caps-derived field map for GENERIC-HID pads. First declaration of each axis,
// hat, or button group wins, mirroring UsbHidLayout::assignUsage. Scaling and
// button-order mapping reuse core/input/UsbHidLayout.h directly.
struct GenericHidFieldMap {
    struct Axis {
        bool present = false;
        std::uint16_t page = 0;
        std::uint16_t usage = 0;
        usbhid::HidAxis scale{};
    };

    bool valid = false;
    Axis lx{};
    Axis ly{};
    Axis rx{};
    Axis ry{};
    Axis lt{};
    Axis rt{};
    bool hasHat = false;
    std::uint16_t hatPage = 0;
    std::uint16_t hatUsage = 0;
    std::int32_t hatLogicalMin = 0;
    std::int32_t hatLogicalMax = 0;
    bool hasButtons = false;
    std::uint16_t buttonPage = 0;
    std::uint16_t buttonUsageMin = 0;
    usbhid::ButtonOrder order = usbhid::ButtonOrder::Western;

    void assignValue(std::uint16_t page, std::uint16_t usage, std::uint8_t bitSize,
                     std::int32_t logicalMin, std::int32_t logicalMax) noexcept {
        Axis* slot = nullptr;
        if (page == kUsagePageGenericDesktop) {
            switch (usage) {
            case kUsageX:
                slot = &lx;
                break;
            case kUsageY:
                slot = &ly;
                break;
            case kUsageZ:
                slot = &rx;
                break;
            case kUsageRz:
                slot = &ry;
                break;
            case kUsageRx:
                slot = &lt;
                break;
            case kUsageRy:
                slot = &rt;
                break;
            case kUsageHatSwitch:
                if (!hasHat) {
                    hasHat = true;
                    hatPage = page;
                    hatUsage = usage;
                    hatLogicalMin = logicalMin;
                    hatLogicalMax = logicalMax;
                }
                return;
            default:
                return;
            }
        } else if (page == kUsagePageSimulation) {
            if (usage == kUsageBrake) {
                slot = &lt;
            } else if (usage == kUsageAccelerator) {
                slot = &rt;
            } else {
                return;
            }
        } else {
            return;
        }
        if (slot->present) { return; }
        slot->present = true;
        slot->page = page;
        slot->usage = usage;
        slot->scale.present = true;
        slot->scale.bitSize = bitSize;
        slot->scale.logicalMin = logicalMin;
        slot->scale.logicalMax = logicalMax;
    }

    void build(std::span<const GenericHidValueCap> values,
               std::span<const GenericHidButtonCap> buttons,
               usbhid::ButtonOrder buttonOrder) noexcept {
        *this = GenericHidFieldMap{};
        for (const auto& vc : values) {
            if (vc.isRange) {
                if (vc.usageMax < vc.usageMin) { continue; }
                for (std::uint32_t u = vc.usageMin; u <= vc.usageMax; ++u) {
                    assignValue(vc.usagePage, static_cast<std::uint16_t>(u), vc.bitSize,
                                vc.logicalMin, vc.logicalMax);
                }
            } else {
                assignValue(vc.usagePage, vc.usageMin, vc.bitSize, vc.logicalMin, vc.logicalMax);
            }
        }
        for (const auto& bc : buttons) {
            if (bc.usagePage != kUsagePageButton || hasButtons) { continue; }
            hasButtons = true;
            buttonPage = bc.usagePage;
            buttonUsageMin = bc.usageMin;
        }
        order = buttonOrder;
        valid = lx.present || ly.present || hasButtons || hasHat;
    }

    // Decodes one report into `s` using zero-alloc caller callbacks:
    // - `readValue(page, usage, std::uint32_t& raw) -> bool`
    // - `readButtons(page, std::span<std::uint16_t> outUsages, std::size_t& outCount) -> bool`
    template <typename ReadValueFn, typename ReadButtonsFn>
    bool decode(ReadValueFn&& readValue, ReadButtonsFn&& readButtons,
                usbparse::ParsedReport& s) const noexcept {
        if (!valid) { return false; }

        auto readAxis = [&readValue](const Axis& a) noexcept -> std::uint32_t {
            std::uint32_t raw = 0;
            return readValue(a.page, a.usage, raw) ? raw : 0U;
        };

        using usbhid::axisIsDirection;
        using usbhid::directionBits;
        using usbhid::scaleAxis16;
        using usbhid::scaleTrig8;
        std::uint16_t b = 0;
        if (axisIsDirection(lx.scale)) {
            b = static_cast<std::uint16_t>(
                b | directionBits(readAxis(lx), lx.scale,
                                  static_cast<std::uint16_t>(layout::kXusbDpadLeft),
                                  static_cast<std::uint16_t>(layout::kXusbDpadRight)));
        } else if (lx.present) {
            s.lx = scaleAxis16(readAxis(lx), lx.scale, false);
        }
        if (axisIsDirection(ly.scale)) {
            b = static_cast<std::uint16_t>(
                b | directionBits(readAxis(ly), ly.scale,
                                  static_cast<std::uint16_t>(layout::kXusbDpadUp),
                                  static_cast<std::uint16_t>(layout::kXusbDpadDown)));
        } else if (ly.present) {
            s.ly = scaleAxis16(readAxis(ly), ly.scale, true);
        }
        if (rx.present) { s.rx = scaleAxis16(readAxis(rx), rx.scale, false); }
        if (ry.present) { s.ry = scaleAxis16(readAxis(ry), ry.scale, true); }
        if (lt.present) { s.lt = scaleTrig8(readAxis(lt), lt.scale); }
        if (rt.present) { s.rt = scaleTrig8(readAxis(rt), rt.scale); }

        if (hasHat) {
            std::uint32_t raw = 0;
            if (readValue(hatPage, hatUsage, raw)) {
                const std::int64_t dir =
                    static_cast<std::int64_t>(raw) - static_cast<std::int64_t>(hatLogicalMin);
                const std::int64_t range = static_cast<std::int64_t>(hatLogicalMax) -
                                           static_cast<std::int64_t>(hatLogicalMin);
                if (dir >= 0 && dir <= range && dir <= 7) {
                    b = static_cast<std::uint16_t>(b |
                                                   usbhid::dpadBitsForDir(static_cast<int>(dir)));
                }
            }
        }
        if (hasButtons) {
            std::array<std::uint16_t, 64> usages{};
            std::size_t count = 0;
            if (readButtons(buttonPage, std::span<std::uint16_t>{usages}, count)) {
                if (count > usages.size()) { count = usages.size(); }
                const usbhid::ButtonOrderMap& map = usbhid::buttonOrderMap(order);
                bool leftTrigger = false;
                bool rightTrigger = false;
                for (std::size_t i = 0; i < count; ++i) {
                    if (usages[i] < buttonUsageMin) { continue; }
                    const auto index = static_cast<std::uint16_t>(usages[i] - buttonUsageMin);
                    if (index >= usbhid::kMaxButtons) { continue; }
                    const auto idx = static_cast<std::uint8_t>(index);
                    if (idx == map.leftTriggerIndex) {
                        leftTrigger = true;
                    } else if (idx == map.rightTriggerIndex) {
                        rightTrigger = true;
                    } else {
                        b = static_cast<std::uint16_t>(b | map.bits[idx]);
                    }
                }
                if (map.leftTriggerIndex != usbhid::kNoDigitalTrigger) {
                    s.lt = leftTrigger ? 255 : 0;
                    s.rt = rightTrigger ? 255 : 0;
                }
            }
        }
        s.wButtons = b;
        return true;
    }
};

} // namespace dish::input::winhid
