// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Regression tests for FPS pointer-lock click-through prevention, Desktop Mode
// key consumption & overlay suspension, expanded USB HID key mapping
// (Numpad, F13..F24, RShift 0xE5), letterbox pointer math, and Moonlight key
// release.

#include "InstalledCatalog.h"
#include "core/moonlight/MoonlightControl.h"
#include "core/screen/AspectFit.h"
#include "source/input/DesktopInputCapture.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#ifdef _WIN32
#include <windows.h>
#endif

#include <vector>

using dish::proto7::KeyboardEvent;
using dish::source::input::DesktopInputCapture;
using dish::source::input::win32VkToUsbHid;

TEST_CASE("win32VkToUsbHid maps Numpad, F13..F24, Menu, OEM_102, and Right Shift 0xE5",
          "[input][hid]") {
    CHECK(win32VkToUsbHid(0x60U) == 0x62U);               // VK_NUMPAD0
    CHECK(win32VkToUsbHid(0x61U) == 0x59U);               // VK_NUMPAD1
    CHECK(win32VkToUsbHid(0x69U) == 0x61U);               // VK_NUMPAD9
    CHECK(win32VkToUsbHid(0x6AU) == 0x55U);               // VK_MULTIPLY
    CHECK(win32VkToUsbHid(0x6BU) == 0x57U);               // VK_ADD
    CHECK(win32VkToUsbHid(0x6DU) == 0x56U);               // VK_SUBTRACT
    CHECK(win32VkToUsbHid(0x6EU) == 0x63U);               // VK_DECIMAL
    CHECK(win32VkToUsbHid(0x6FU) == 0x54U);               // VK_DIVIDE
    CHECK(win32VkToUsbHid(0x7CU) == 0x68U);               // VK_F13
    CHECK(win32VkToUsbHid(0x87U) == 0x73U);               // VK_F24
    CHECK(win32VkToUsbHid(0x5DU) == 0x65U);               // VK_APPS
    CHECK(win32VkToUsbHid(0xE2U) == 0x64U);               // VK_OEM_102
    CHECK(win32VkToUsbHid(0x10U, false, 0x2AU) == 0xE1U); // LShift
    CHECK(win32VkToUsbHid(0x10U, false, 0x36U) == 0xE5U); // RShift
    CHECK(win32VkToUsbHid(0x0DU, true, 0x1CU) == 0x58U);  // Numpad Enter
}

#ifdef _WIN32
TEST_CASE("DesktopInputCapture consumes pointer-lock mouse clicks and Desktop Mode keys",
          "[input][desktop][pointer-lock]") {
    dish::test::ensureApp();
    DesktopInputCapture cap;
    std::vector<KeyboardEvent> keys;
    int overlayCount = 0;
    cap.setKeyboardCallback([&](const KeyboardEvent& ev) { keys.push_back(ev); });
    QObject::connect(&cap, &DesktopInputCapture::commandOverlayRequested, [&] { ++overlayCount; });

    // Pointer lock consumes local mouse events so they never click-through to QML.
    cap.setMode(dish::screen::SessionInputMode::Game);
    cap.setPointerLocked(true);
    CHECK(cap.handleWin32Message(WM_LBUTTONDOWN, 0U, 0U));
    CHECK(cap.handleWin32Message(WM_RBUTTONDOWN, 0U, 0U));
    CHECK(cap.handleWin32Message(WM_MOUSEWHEEL, 0U, 0U));

    // When an interactive overlay is open, local mouse & keys pass through cleanly.
    cap.setInteractiveOverlayOpen(true);
    CHECK_FALSE(cap.handleWin32Message(WM_LBUTTONDOWN, 0U, 0U));
    cap.setInteractiveOverlayOpen(false);
    cap.setPointerLocked(false);

    // Desktop Mode forwards and consumes Tab, Esc, F11, Alt+F4 so host OS/QML never steals them.
    cap.setMode(dish::screen::SessionInputMode::Desktop);
    keys.clear();
    CHECK(cap.handleWin32Message(WM_KEYDOWN, VK_TAB, 0U, 0U, true));
    CHECK(cap.handleWin32Message(WM_KEYDOWN, VK_F11, 0U, 0U, true));
    CHECK(cap.handleWin32Message(WM_SYSKEYDOWN, VK_F4, 0U, dish::proto7::kModLAlt, true));
    CHECK(keys.size() == 3U);
    CHECK(keys[0].hidUsage == 0x2BU); // Tab
    CHECK(keys[1].hidUsage == 0x44U); // F11
    CHECK(keys[2].hidUsage == 0x3DU); // F4 with Alt

    // Interactive overlay open suspends Desktop Mode key interception.
    cap.setInteractiveOverlayOpen(true);
    CHECK_FALSE(cap.handleWin32Message(WM_KEYDOWN, VK_TAB, 0U, 0U, true));
    cap.setInteractiveOverlayOpen(false);

    // Ctrl+Shift+O releases all keys and opens the Command Overlay.
    keys.clear();
    CHECK(cap.handleWin32Message(WM_KEYDOWN, 'O', 0U,
                                 dish::proto7::kModLCtrl | dish::proto7::kModLShift, true));
    CHECK(overlayCount == 1);
    REQUIRE_FALSE(keys.empty());
    CHECK((keys.back().flags & dish::proto7::kKeyFlagReleaseAll) != 0U);
}
#endif

TEST_CASE("AspectFit computes exact letterbox/pillarbox videoRect for pointer normalization",
          "[input][letterbox]") {
    // 16:9 video inside 21:9 container (2560x1080) -> pillarboxed centered at 1920x1080 (x=320).
    const auto pillar = dish::screen::computeAspectFit(2560.0, 1080.0, 1920, 1080);
    CHECK(pillar.x == Catch::Approx(320.0));
    CHECK(pillar.y == Catch::Approx(0.0));
    CHECK(pillar.width == Catch::Approx(1920.0));
    CHECK(pillar.height == Catch::Approx(1080.0));

    // 16:9 video inside 4:3 container (1600x1200) -> letterboxed centered at 1600x900 (y=150).
    const auto letter = dish::screen::computeAspectFit(1600.0, 1200.0, 1920, 1080);
    CHECK(letter.x == Catch::Approx(0.0));
    CHECK(letter.y == Catch::Approx(150.0));
    CHECK(letter.width == Catch::Approx(1600.0));
    CHECK(letter.height == Catch::Approx(900.0));
}
