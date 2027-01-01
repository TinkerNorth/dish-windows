// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// What a pad's GUID and path say about how SDL reaches it, for every driver SDL
// 2.32.10 has on Windows, and which way its rumble goes.

#include "core/input/PadTransport.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <optional>
#include <string_view>

using dish::input::directRumbleSlot;
using dish::input::PadDriver;
using dish::input::PadTransport;
using dish::input::padTransportOf;

namespace {

constexpr std::string_view kHidPath =
    R"(\\?\hid#vid_054c&pid_0ce6&mi_03#8&2b1cd9a&0&0000#{4d1e55b2-f16f-11cf-88cb-001111000030})";

} // namespace

TEST_CASE("pad transport: only a pad on XInput is vibrated without SDL, and only itself",
          "[input][pad-transport]") {
    struct Row {
        const char* what;
        std::uint8_t signature;
        std::string_view path;
        PadDriver driver;
        std::optional<std::uint8_t> directSlot;
    };
    const Row rows[] = {
        {"XInput, first pad", 'x', "XInput#0", PadDriver::XInput, std::uint8_t{0}},
        {"XInput, fourth pad", 'x', "XInput#3", PadDriver::XInput, std::uint8_t{3}},
        // SDL gives a pad on this driver no path. It may sit beside a pad on XInput.
        {"Windows.Gaming.Input", 'w', "", PadDriver::WindowsGamingInput, std::nullopt},
        {"HIDAPI", 'h', kHidPath, PadDriver::HidApi, std::nullopt},
        {"RawInput", 'r', kHidPath, PadDriver::RawInput, std::nullopt},
        {"DirectInput", 0, kHidPath, PadDriver::DirectInput, std::nullopt},
        {"SDL's virtual pad", 'v', "", PadDriver::Virtual, std::nullopt},
        // No vendor id: SDL writes the name into the GUID, and its 11th letter lands on the
        // signature.
        {"DirectInput, a name with an x there", 'x', kHidPath, PadDriver::XInput, std::nullopt},
        {"DirectInput, a name with another letter there", 'e', kHidPath, PadDriver::DirectInput,
         std::nullopt},
        // XInput has four pads, and SDL names no other.
        {"a fifth pad", 'x', "XInput#4", PadDriver::XInput, std::nullopt},
        {"no number", 'x', "XInput#", PadDriver::XInput, std::nullopt},
        {"two digits", 'x', "XInput#01", PadDriver::XInput, std::nullopt},
        {"no digit", 'x', "XInput#-", PadDriver::XInput, std::nullopt},
        {"another name of the same length", 'x', "HidPad#0", PadDriver::XInput, std::nullopt},
    };
    for (const Row& row : rows) {
        CAPTURE(row.what);
        const PadTransport transport = padTransportOf(row.signature, row.path);
        CHECK(transport == PadTransport{row.driver, row.directSlot});
        CHECK(directRumbleSlot(transport) == row.directSlot);
        CHECK_FALSE(dish::input::padDriverName(transport.driver).empty());
    }
    CHECK(dish::input::padDriverName(PadDriver::XInput) == "xinput");
    CHECK(dish::input::padDriverName(PadDriver::WindowsGamingInput) == "wgi");
    CHECK(dish::input::padDriverName(PadDriver::HidApi) == "hidapi");
    CHECK(dish::input::padDriverName(PadDriver::RawInput) == "rawinput");
    CHECK(dish::input::padDriverName(PadDriver::DirectInput) == "dinput");
    CHECK(dish::input::padDriverName(PadDriver::Virtual) == "virtual");
}
