// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Windows Gaming Handheld Mode detector, controller-family glyph resolver,
// and chord classifier (D-100: ROG Ally, Legion Go, MSI Claw, Steam Deck, GPD,
// AYANEO). Pure Qt-free C++20.

#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>

namespace dish::reducer {

enum class LayoutPreference : std::uint8_t {
    Auto = 0U,
    Desktop = 1U,
    Handheld = 2U,
};

inline constexpr std::string_view layoutPreferenceName(LayoutPreference pref) noexcept {
    switch (pref) {
    case LayoutPreference::Desktop:
        return "desktop";
    case LayoutPreference::Handheld:
        return "handheld";
    case LayoutPreference::Auto:
        break;
    }
    return "auto";
}

inline constexpr LayoutPreference parseLayoutPreference(std::string_view wire) noexcept {
    if (wire == "desktop") { return LayoutPreference::Desktop; }
    if (wire == "handheld") { return LayoutPreference::Handheld; }
    return LayoutPreference::Auto;
}

struct HandheldDetectionInputs {
    LayoutPreference userPreference = LayoutPreference::Auto;
    bool cliForceHandheld = false;
    bool hasBuiltInPad = false;
    std::string dmiProductName;
    int primaryScreenWidthPx = 0;
    int primaryScreenHeightPx = 0;
    double primaryScreenDiagonalInches = 0.0;
    // False when a handheld is docked to an external HDMI/DP monitor (LH-XPLAT-09, DIV-WIN-08).
    bool primaryIsInternalPanel = true;
};

inline bool isKnownHandheldProductName(std::string_view productName) {
    std::string lower(productName.size(), '\0');
    std::transform(productName.begin(), productName.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    constexpr std::array<std::string_view, 10> kNeedles{{
        "rog ally",
        "rc71l",  // ROG Ally 2023 DMI product code
        "rc72la", // ROG Ally X DMI product code
        "legion go",
        "msi claw",
        "claw a1m",
        "steam deck",
        "ayaneo",
        "gpd win",
        "onexplayer",
    }};
    for (const auto needle : kNeedles) {
        if (lower.find(needle) != std::string::npos) { return true; }
    }
    return false;
}

inline bool resolveHandheldMode(const HandheldDetectionInputs& in) {
    if (in.cliForceHandheld) { return true; }
    if (in.userPreference == LayoutPreference::Handheld) { return true; }
    if (in.userPreference == LayoutPreference::Desktop) { return false; }

    // Docked external-monitor guardrail (LH-XPLAT-09, DIV-WIN-08): a handheld
    // docked to an external display or > 9.5" monitor uses Desktop left rail.
    if (!in.primaryIsInternalPanel) { return false; }
    if (in.primaryScreenDiagonalInches > 9.5) { return false; }

    // Auto detection: known Windows handheld DMI product name on its internal
    // panel, OR built-in handheld controller on a compact display (<= 9.5 in or
    // unknown diagonal with <= 1920x1200).
    if (isKnownHandheldProductName(in.dmiProductName)) { return true; }
    if (in.hasBuiltInPad) {
        if (in.primaryScreenDiagonalInches > 0.0 && in.primaryScreenDiagonalInches <= 9.5) {
            return true;
        }
        if (in.primaryScreenDiagonalInches <= 0.0 && in.primaryScreenWidthPx > 0 &&
            in.primaryScreenWidthPx <= 1920 && in.primaryScreenHeightPx <= 1200) {
            return true;
        }
    }
    return false;
}

// Dynamic button prompt family matched to the active controller (D-100).
enum class PromptGlyphFamily : std::uint8_t {
    Xbox = 0U,
    PlayStation = 1U,
    Nintendo = 2U,
    SteamDeck = 3U,
};

struct PromptGlyphLabels {
    std::string_view confirm = "A";
    std::string_view back = "B";
    std::string_view secondary = "X";
    std::string_view tertiary = "Y";
    std::string_view prevTab = "LB";
    std::string_view nextTab = "RB";
    std::string_view menu = "Menu";
    std::string_view view = "View";
};

inline constexpr PromptGlyphLabels promptGlyphLabelsFor(PromptGlyphFamily family) noexcept {
    switch (family) {
    case PromptGlyphFamily::PlayStation:
        return {"\xE2\x9C\x95", "\xE2\x97\x8B", "\xE2\x96\xA1", "\xE2\x96\xB3",
                "L1",           "R1",           "Options",      "Create"};
    case PromptGlyphFamily::Nintendo:
        // Under SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS="0", Dish reads
        // positional buttons (South=confirm, East=back, West=secondary, North=tertiary),
        // which are physical B/A/Y/X on Nintendo controllers (LH-XPLAT-09).
        return {"B", "A", "Y", "X", "L", "R", "+", "-"};
    case PromptGlyphFamily::SteamDeck:
        return {"A", "B", "X", "Y", "L1", "R1", "Menu", "View"};
    case PromptGlyphFamily::Xbox:
    default:
        return {"A", "B", "X", "Y", "LB", "RB", "Menu", "View"};
    }
}

inline PromptGlyphFamily promptFamilyForUsbIdentity(int vendorId, int productId) noexcept {
    if (vendorId == 0x054C) { return PromptGlyphFamily::PlayStation; } // Sony
    if (vendorId == 0x057E) { return PromptGlyphFamily::Nintendo; }    // Nintendo
    if (vendorId == 0x28DE && productId == 0x1205) { return PromptGlyphFamily::SteamDeck; }
    return PromptGlyphFamily::Xbox;
}

// Handheld streaming chord classifier (D-100):
//   LB + RB + Select + Start -> Toggle Play Command Overlay (instant)
//   Select + Start (600 ms)  -> Toggle Play Command Overlay (hold)
//   L5 back paddle           -> Toggle Play Command Overlay (instant)
//   Select + Y               -> Send Guide / Home button to PC
inline constexpr std::uint64_t kOverlaySelectStartHoldUs = 600'000ULL;

enum class HandheldChordAction : std::uint8_t {
    None = 0U,
    ToggleOverlay = 1U,
    SendGuide = 2U,
};

struct ChordButtonSnapshot {
    bool lb = false;
    bool rb = false;
    bool select = false;
    bool start = false;
    bool btnY = false;
    bool l5 = false;
};

class HandheldChordDetector {
  public:
    HandheldChordAction update(const ChordButtonSnapshot& s, std::uint64_t nowUs = 0ULL) noexcept {
        const bool fourBtnOverlay = s.lb && s.rb && s.select && s.start;
        const bool selectStartHeld = s.select && s.start && !s.lb && !s.rb;
        const bool guideHeld = s.select && s.btnY && !s.lb && !s.rb && !s.start;

        HandheldChordAction fired = HandheldChordAction::None;
        if (fourBtnOverlay && !overlayLatched_) {
            overlayLatched_ = true;
            fired = HandheldChordAction::ToggleOverlay;
        } else if (!fourBtnOverlay) {
            overlayLatched_ = false;
        }

        if (fired == HandheldChordAction::None && s.l5 && !l5Latched_) {
            l5Latched_ = true;
            fired = HandheldChordAction::ToggleOverlay;
        } else if (!s.l5) {
            l5Latched_ = false;
        }

        if (selectStartHeld) {
            if (!selectStartArmed_) {
                selectStartArmed_ = true;
                selectStartFired_ = false;
                selectStartPressedUs_ = nowUs;
            } else if (fired == HandheldChordAction::None && !selectStartFired_ &&
                       nowUs >= selectStartPressedUs_ &&
                       (nowUs - selectStartPressedUs_) >= kOverlaySelectStartHoldUs) {
                selectStartFired_ = true;
                fired = HandheldChordAction::ToggleOverlay;
            }
        } else {
            selectStartArmed_ = false;
            selectStartFired_ = false;
        }

        if (fired == HandheldChordAction::None && guideHeld && !guideLatched_) {
            guideLatched_ = true;
            fired = HandheldChordAction::SendGuide;
        } else if (!guideHeld) {
            guideLatched_ = false;
        }
        return fired;
    }

    void reset() noexcept {
        overlayLatched_ = false;
        l5Latched_ = false;
        selectStartArmed_ = false;
        selectStartFired_ = false;
        selectStartPressedUs_ = 0ULL;
        guideLatched_ = false;
    }

  private:
    bool overlayLatched_ = false;
    bool l5Latched_ = false;
    bool selectStartArmed_ = false;
    bool selectStartFired_ = false;
    std::uint64_t selectStartPressedUs_ = 0ULL;
    bool guideLatched_ = false;
};

} // namespace dish::reducer
