// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure zero-Qt special-key token mapping (Protocol 7 HID usage + modifiers)
// and Protocol 7 -> Moonlight modifier / pointer-button translation.

#pragma once

#include "core/model/Protocol7Wire.h"
#include "core/moonlight/MoonlightControl.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

namespace dish::input {

struct SpecialKeyMapping {
    std::uint16_t hidUsage = 0U;
    std::uint8_t proto7Mods = 0U;

    constexpr bool operator==(const SpecialKeyMapping&) const = default;
};

inline constexpr std::optional<SpecialKeyMapping>
lookupSpecialKey(std::string_view token) noexcept {
    constexpr auto kCtrlAlt = static_cast<std::uint8_t>(
        static_cast<unsigned int>(proto7::kModLCtrl) | static_cast<unsigned int>(proto7::kModLAlt));
    constexpr auto kCtrlShift =
        static_cast<std::uint8_t>(static_cast<unsigned int>(proto7::kModLCtrl) |
                                  static_cast<unsigned int>(proto7::kModLShift));

    if (token == "altTab") { return SpecialKeyMapping{0x2BU, proto7::kModLAlt}; }
    if (token == "win") { return SpecialKeyMapping{0xE3U, proto7::kModLMeta}; }
    if (token == "ctrlAltDel") { return SpecialKeyMapping{0x4CU, kCtrlAlt}; }
    if (token == "esc") { return SpecialKeyMapping{0x29U, 0U}; }
    if (token == "showDesktop") { return SpecialKeyMapping{0x07U, proto7::kModLMeta}; }
    if (token == "altF4") { return SpecialKeyMapping{0x3DU, proto7::kModLAlt}; }
    if (token == "ctrlShiftEsc") { return SpecialKeyMapping{0x29U, kCtrlShift}; }
    // Win+G (Game Bar / Steam Guide hook on Windows hosts).
    if (token == "guide") { return SpecialKeyMapping{0x0AU, proto7::kModLMeta}; }
    if (token == "backspace") { return SpecialKeyMapping{0x2AU, 0U}; }
    if (token == "enter") { return SpecialKeyMapping{0x28U, 0U}; }
    if (token == "tab") { return SpecialKeyMapping{0x2BU, 0U}; }
    if (token == "space") { return SpecialKeyMapping{0x2CU, 0U}; }
    if (token == "delete") { return SpecialKeyMapping{0x4CU, 0U}; }
    if (token == "home") { return SpecialKeyMapping{0x4AU, 0U}; }
    if (token == "end") { return SpecialKeyMapping{0x4DU, 0U}; }
    if (token == "right") { return SpecialKeyMapping{0x4FU, 0U}; }
    if (token == "left") { return SpecialKeyMapping{0x50U, 0U}; }
    if (token == "down") { return SpecialKeyMapping{0x51U, 0U}; }
    if (token == "up") { return SpecialKeyMapping{0x52U, 0U}; }
    if (token == "ctrl") { return SpecialKeyMapping{0xE0U, proto7::kModLCtrl}; }
    if (token == "alt") { return SpecialKeyMapping{0xE2U, proto7::kModLAlt}; }
    return std::nullopt;
}

inline constexpr std::uint8_t proto7ModsToMoonlightMods(std::uint8_t hidMods) noexcept {
    const auto m = static_cast<unsigned int>(hidMods);
    unsigned int out = 0U;
    if ((m & (static_cast<unsigned int>(proto7::kModLShift) |
              static_cast<unsigned int>(proto7::kModRShift))) != 0U) {
        out |= static_cast<unsigned int>(moonlight::kModShift);
    }
    if ((m & (static_cast<unsigned int>(proto7::kModLCtrl) |
              static_cast<unsigned int>(proto7::kModRCtrl))) != 0U) {
        out |= static_cast<unsigned int>(moonlight::kModCtrl);
    }
    if ((m & (static_cast<unsigned int>(proto7::kModLAlt) |
              static_cast<unsigned int>(proto7::kModRAlt))) != 0U) {
        out |= static_cast<unsigned int>(moonlight::kModAlt);
    }
    if ((m & (static_cast<unsigned int>(proto7::kModLMeta) |
              static_cast<unsigned int>(proto7::kModRMeta))) != 0U) {
        out |= static_cast<unsigned int>(moonlight::kModMeta);
    }
    return static_cast<std::uint8_t>(out);
}

struct PointerButtonTransition {
    std::uint8_t moonlightButton = 0U;
    bool down = false;
};

struct PointerButtonDiff {
    std::array<PointerButtonTransition, 5> changes{};
    std::size_t count = 0U;
};

inline constexpr PointerButtonDiff diffPointerButtonsToMoonlight(std::uint8_t prevBtns,
                                                                 std::uint8_t nextBtns) noexcept {
    constexpr std::array<std::pair<std::uint8_t, std::uint8_t>, 5> kBtnMap{{
        {proto7::kPtrBtnLeft, moonlight::kMouseBtnLeft},
        {proto7::kPtrBtnRight, moonlight::kMouseBtnRight},
        {proto7::kPtrBtnMiddle, moonlight::kMouseBtnMiddle},
        {proto7::kPtrBtnX1, moonlight::kMouseBtnX1},
        {proto7::kPtrBtnX2, moonlight::kMouseBtnX2},
    }};
    PointerButtonDiff diff{};
    for (const auto& [p7Bit, mlBtn] : kBtnMap) {
        const bool wasDown = (static_cast<unsigned int>(prevBtns) & p7Bit) != 0U;
        const bool isDown = (static_cast<unsigned int>(nextBtns) & p7Bit) != 0U;
        if (wasDown != isDown) {
            diff.changes[diff.count++] = PointerButtonTransition{mlBtn, isDown};
        }
    }
    return diff;
}

} // namespace dish::input
