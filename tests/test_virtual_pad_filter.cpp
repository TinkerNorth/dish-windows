// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/input/VirtualPadFilter.h"

#include <catch2/catch_test_macros.hpp>

using dish::input::evaluatePadAdmission;
using dish::input::isLoopbackOrVirtualPadName;
using dish::input::isPhysicalUsbHidAncestor;
using dish::input::isSteamVirtualGamepad;
using dish::input::isVirtualPnPDevicePath;
using dish::input::meetsRawJoystickCapabilityFloor;
using dish::input::PadAdmissionFacts;
using dish::input::PadAdmissionVerdict;

TEST_CASE("VirtualPadFilter rejects loopback/virtual driver names without blocking Steam Virtual "
          "Gamepad unconditionally (DESK-EDGE-01, ERR-WIRE-14)",
          "[input][virtual-pad]") {
    static_assert(noexcept(isSteamVirtualGamepad(0x28DE, 0x11FF, "Steam Virtual Gamepad")));
    static_assert(noexcept(isLoopbackOrVirtualPadName("ViGEm Bus")));
    CHECK(isLoopbackOrVirtualPadName("Dish Xbox"));
    CHECK(isLoopbackOrVirtualPadName("dish dualsense"));
    CHECK(isLoopbackOrVirtualPadName("Satellite Virtual DualSense"));
    CHECK(isLoopbackOrVirtualPadName("Satellite Virtual DualShock 4"));
    CHECK(isLoopbackOrVirtualPadName("Satellite Virtual Xbox 360 Pad"));
    CHECK(isLoopbackOrVirtualPadName("vJoy Device"));
    CHECK(isLoopbackOrVirtualPadName("ViGEm Bus"));
    CHECK(isLoopbackOrVirtualPadName("HIDMaestro Virtual DualSense"));

    // ERR-WIRE-14: Steam Virtual Gamepad is NEVER unconditionally rejected by name.
    CHECK_FALSE(isLoopbackOrVirtualPadName("Steam Virtual Gamepad"));
    CHECK(isSteamVirtualGamepad(0x28DE, 0x11FF));
    CHECK(isSteamVirtualGamepad(0, 0, "Steam Virtual Gamepad"));
    CHECK_FALSE(isSteamVirtualGamepad(0x28DE, 0x1205, "Steam Deck"));

    // Real controllers pass name filter.
    CHECK_FALSE(isLoopbackOrVirtualPadName("DualSense Wireless Controller"));
    CHECK_FALSE(isLoopbackOrVirtualPadName("Xbox Wireless Controller"));
    CHECK_FALSE(isLoopbackOrVirtualPadName("8BitDo Pro 2"));
}

TEST_CASE("VirtualPadFilter allowlists built-in handheld pads BEFORE generic SWD/ROOT PnP reject "
          "(ERR-WIRE-14)",
          "[input][virtual-pad]") {
    // Generic virtual PnP buses are rejected for ordinary controllers.
    CHECK(isVirtualPnPDevicePath(R"(ROOT\SYSTEM\0001)", 0x045E, 0x028E));
    CHECK(isVirtualPnPDevicePath(R"(SWD\VIGEMBUS\0000)", 0x045E, 0x028E));
    CHECK(isVirtualPnPDevicePath(R"(HID\HIDMAESTRO\1&2345)", 0x054C, 0x0CE6));
    CHECK(isVirtualPnPDevicePath(R"(SWD\HID\1234)", 0x054C, 0x0CE6));
    CHECK(isVirtualPnPDevicePath(R"(HID\VJOY\0001)", 0x1234, 0xBEAD));

    // Real physical paths pass.
    CHECK_FALSE(isVirtualPnPDevicePath(R"(USB\VID_054C&PID_0CE6\6&12345)", 0x054C, 0x0CE6));
    CHECK_FALSE(isVirtualPnPDevicePath(R"(BTHENUM\{00001124}\8&ABC)", 0x054C, 0x0CE6));

    // ERR-WIRE-14: ROG Ally, Legion Go, MSI Claw, GPD Win built-in pads MUST survive SWD\/ROOT\.
    CHECK_FALSE(isVirtualPnPDevicePath(R"(SWD\HID\VID_0B05&PID_1ABE)", 0x0B05, 0x1ABE));
    CHECK_FALSE(isVirtualPnPDevicePath(R"(ROOT\SYSTEM\0002)", 0x17EF, 0x6182));
    CHECK_FALSE(isVirtualPnPDevicePath(R"(SWD\CLAW\0001)", 0x0DB0, 0x1901));
    CHECK_FALSE(isVirtualPnPDevicePath(R"(SWD\GPD\0001)", 0x2F24, 0x0135));

    // Explicit virtual bus markers still reject even if VID:PID were spoofed.
    CHECK(isVirtualPnPDevicePath(R"(SWD\VIGEMBUS\VID_0B05&PID_1ABE)", 0x0B05, 0x1ABE));
    CHECK(isVirtualPnPDevicePath(R"(HID\HIDMAESTRO\VID_0B05&PID_1ABE)", 0x0B05, 0x1ABE));
}

TEST_CASE("WinHidGateway ancestor validation requires real physical USB/BT devnode",
          "[input][virtual-pad][usb]") {
    CHECK(isPhysicalUsbHidAncestor(R"(USB\VID_054C&PID_0CE6\6&112233)",
                                   R"(HID\VID_054C&PID_0CE6\7&445566)", 0x054C, 0x0CE6));
    CHECK_FALSE(isPhysicalUsbHidAncestor("", R"(HID\VID_054C&PID_0CE6\7&445566)", 0x054C, 0x0CE6));
    CHECK_FALSE(
        isPhysicalUsbHidAncestor(R"(ROOT\SYSTEM\0001)", R"(HID\VIGEMBUS\1)", 0x054C, 0x0CE6));
    CHECK_FALSE(isPhysicalUsbHidAncestor(R"(USB\VID_054C&PID_0CE6\6&1)", R"(HID\HIDMAESTRO\1)",
                                         0x054C, 0x0CE6));
    CHECK(
        isPhysicalUsbHidAncestor(R"(SWD\ASUS\0001)", R"(HID\VID_0B05&PID_1ABE\1)", 0x0B05, 0x1ABE));
}

TEST_CASE("Raw joystick capability floor rejects sensors while keeping retro & arcade pads "
          "(DESK-EDGE-03)",
          "[input][virtual-pad]") {
    CHECK_FALSE(meetsRawJoystickCapabilityFloor(0, 3, 0, false)); // 3-axis accelerometer
    CHECK_FALSE(meetsRawJoystickCapabilityFloor(2, 2, 0, false)); // < 4 buttons
    CHECK_FALSE(meetsRawJoystickCapabilityFloor(8, 1, 0, false)); // < 2 axes and 0 hats
    CHECK_FALSE(meetsRawJoystickCapabilityFloor(12, 4, 1, true)); // sensor/touchpad
    CHECK(meetsRawJoystickCapabilityFloor(8, 0, 1, false));       // 8BitDo retro D-pad
    CHECK(meetsRawJoystickCapabilityFloor(6, 2, 0, false));       // arcade/flight stick
}

TEST_CASE("evaluatePadAdmission handles Steam Virtual Gamepad dedup and SDL virtual flag",
          "[input][virtual-pad]") {
    PadAdmissionFacts steamSolo{};
    steamSolo.name = "Steam Virtual Gamepad";
    steamSolo.vendorId = 0x28DE;
    steamSolo.productId = 0x11FF;
    steamSolo.hasOtherPhysicalOrBuiltInOpen = false;
    CHECK(evaluatePadAdmission(steamSolo) == PadAdmissionVerdict::Accept);

    PadAdmissionFacts steamDup = steamSolo;
    steamDup.hasOtherPhysicalOrBuiltInOpen = true;
    CHECK(evaluatePadAdmission(steamDup) == PadAdmissionVerdict::SuppressSteamVirtualDuplicate);

    PadAdmissionFacts sdlVirt{};
    sdlVirt.name = "DualSense Wireless Controller";
    sdlVirt.sdlIsVirtual = true;
    CHECK(evaluatePadAdmission(sdlVirt) == PadAdmissionVerdict::RejectVirtualFlag);
}
