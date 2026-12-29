// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/reducer/HandheldMode.h"

#include <catch2/catch_test_macros.hpp>

using dish::reducer::HandheldDetectionInputs;
using dish::reducer::LayoutPreference;
using dish::reducer::promptFamilyForUsbIdentity;
using dish::reducer::PromptGlyphFamily;
using dish::reducer::promptGlyphLabelsFor;
using dish::reducer::resolveHandheldMode;

TEST_CASE("Docked Windows handheld uses Desktop left rail while undocked uses Handheld Mode "
          "(LH-XPLAT-09, DIV-WIN-08)",
          "[handheld][detection]") {
    // Undocked ROG Ally on its 7.0" 1080p internal panel -> Handheld Mode ON.
    HandheldDetectionInputs allyUndocked{};
    allyUndocked.dmiProductName = "ROG Ally RC71L_RC71L";
    allyUndocked.hasBuiltInPad = true;
    allyUndocked.primaryScreenWidthPx = 1920;
    allyUndocked.primaryScreenHeightPx = 1080;
    allyUndocked.primaryScreenDiagonalInches = 7.0;
    allyUndocked.primaryIsInternalPanel = true;
    CHECK(resolveHandheldMode(allyUndocked));

    // ROG Ally docked to a 27" 4K external monitor -> Desktop Mode (false).
    HandheldDetectionInputs allyDocked4k = allyUndocked;
    allyDocked4k.primaryScreenWidthPx = 3840;
    allyDocked4k.primaryScreenHeightPx = 2160;
    allyDocked4k.primaryScreenDiagonalInches = 27.0;
    allyDocked4k.primaryIsInternalPanel = false;
    CHECK_FALSE(resolveHandheldMode(allyDocked4k));

    // Legion Go docked to a 24" 1080p external monitor -> Desktop Mode (false).
    HandheldDetectionInputs legionDocked1080{};
    legionDocked1080.dmiProductName = "Lenovo Legion Go 8APU1";
    legionDocked1080.hasBuiltInPad = true;
    legionDocked1080.primaryScreenWidthPx = 1920;
    legionDocked1080.primaryScreenHeightPx = 1080;
    legionDocked1080.primaryScreenDiagonalInches = 24.0;
    legionDocked1080.primaryIsInternalPanel = false;
    CHECK_FALSE(resolveHandheldMode(legionDocked1080));

    // Explicit user override still wins even when docked.
    legionDocked1080.userPreference = LayoutPreference::Handheld;
    CHECK(resolveHandheldMode(legionDocked1080));

    // Generic 14" laptop + external controller -> Desktop Mode (false).
    HandheldDetectionInputs laptop{};
    laptop.dmiProductName = "ThinkPad X1 Carbon";
    laptop.hasBuiltInPad = false;
    laptop.primaryScreenWidthPx = 1920;
    laptop.primaryScreenHeightPx = 1080;
    laptop.primaryScreenDiagonalInches = 14.0;
    laptop.primaryIsInternalPanel = true;
    CHECK_FALSE(resolveHandheldMode(laptop));
}

TEST_CASE("Nintendo prompt legends accurately match positional SDL buttons (LH-XPLAT-09)",
          "[handheld][glyphs]") {
    CHECK(promptFamilyForUsbIdentity(0x057E, 0x2009) == PromptGlyphFamily::Nintendo);
    const auto nintendo = promptGlyphLabelsFor(PromptGlyphFamily::Nintendo);
    // Positional South = confirm (Nintendo physical B), East = back (Nintendo physical A).
    CHECK(nintendo.confirm == "B");
    CHECK(nintendo.back == "A");
    CHECK(nintendo.secondary == "Y");
    CHECK(nintendo.tertiary == "X");
    CHECK(nintendo.prevTab == "L");
    CHECK(nintendo.nextTab == "R");
}
