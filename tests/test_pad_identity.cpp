// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// What a saved binding knows a pad by: itself, or for a pad on XInput its model
// and its place, also in the records Dish 2.9.0 left. The GUIDs are SDL
// 2.32.10's for one Xbox 360 pad, on XInput's first place and on its second.

#include "core/input/PadIdentity.h"

#include <catch2/catch_test_macros.hpp>

#include <optional>
#include <string>

using dish::input::currentPadIdentity;
using dish::input::xboxControllerOf;
using dish::input::xinputPadIdentity;

namespace {

const std::string kFirst = "0300fa675e0400008e02000014017801";
const std::string kSecond = "0300ba665e0400008e02000014017801";

const std::string kSavedFirst = "guid:030000005e0400008e02000000007801/xinput:0";
const std::string kSavedSecond = "guid:030000005e0400008e02000000007801/xinput:1";

} // namespace

TEST_CASE("pad identity: a pad on XInput is its model and its place", "[input][pad-identity]") {
    CHECK(xinputPadIdentity(kFirst, 0) == kSavedFirst);
    CHECK(xinputPadIdentity(kSecond, 1) == kSavedSecond);
    CHECK(xboxControllerOf(kSavedFirst) == 1);
    CHECK(xboxControllerOf(xinputPadIdentity(kFirst, 3)) == 4);

    const std::string newFirmware = "0300fa675e0400008e02000021017801";
    CHECK(xinputPadIdentity(newFirmware, 0) == kSavedFirst);
    const std::string anotherModel = "0300fa675e040000ea02000001037801";
    CHECK(xinputPadIdentity(anotherModel, 0) != kSavedFirst);
}

TEST_CASE("pad identity: what 2.9.0 saved for a pad on XInput is the same pad today",
          "[input][pad-identity]") {
    CHECK(currentPadIdentity("guid:" + kFirst + "/path:XInput#0") == kSavedFirst);
    CHECK(currentPadIdentity("guid:" + kSecond + "/path:XInput#1") == kSavedSecond);
    CHECK(currentPadIdentity(kSavedFirst) == kSavedFirst);
}

TEST_CASE("pad identity: a pad that is known by itself is nobody's place",
          "[input][pad-identity]") {
    const std::string guid = "guid:0300509d4c050000e60c000000016800";
    for (const std::string& identity : {
             guid + "/serial:7c-66-ef-01-02-03",
             guid + R"(/path:\\?\hid#vid_054c&pid_0ce6#7&2b1cd9a&0&0000)",
             guid,
             std::string{},
             std::string{"guid:"},
             std::string{"guid:0300/path:XInput#0"},
             // XInput has four places, and this is not one of them.
             "guid:" + kFirst + "/path:XInput#4",
             "guid:" + kFirst + "/xinput:",
             "usb:" + kFirst + "/xinput:0",
             "port:" + kFirst + "/xinput:0",
             "guid:" + kFirst + "/serial:0",
         }) {
        CAPTURE(identity);
        CHECK(currentPadIdentity(identity) == identity);
        CHECK(xboxControllerOf(identity) == std::nullopt);
    }
}
