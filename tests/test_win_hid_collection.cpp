// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Exhaustive pure unit tests for core/input/WinHidCollection.h (WIN-13).

#include "core/input/WinHidCollection.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <utility>
#include <vector>

namespace wh = dish::input::winhid;
namespace usbparse = dish::input::usbparse;
namespace usbhid = dish::input::usbhid;
namespace layout = dish::input::layout;
namespace reducer = dish::reducer;
namespace cdb = dish::controllerdb;

TEST_CASE("WinHidCollection: Microsoft VID filter rejects Xbox HID collections", "[winhid][core]") {
    CHECK(wh::isMicrosoftHidVendor(0x045E));
    CHECK_FALSE(wh::isMicrosoftHidVendor(0x054C));
    CHECK_FALSE(wh::isMicrosoftHidVendor(0x28DE));
    CHECK_FALSE(wh::isMicrosoftHidVendor(0x0000));
}

TEST_CASE("WinHidCollection: collectionMatchesParser enforces family usage page and usage",
          "[winhid][core]") {
    // 2015 Steam Controller: strictly vendor page 0xFF00.
    CHECK(wh::collectionMatchesParser(0xFF00, 0x01, usbparse::HidParser::SteamController));
    CHECK_FALSE(wh::collectionMatchesParser(0xFF01, 0x01, usbparse::HidParser::SteamController));
    CHECK_FALSE(wh::collectionMatchesParser(0x01, 0x05, usbparse::HidParser::SteamController));

    // 2026 Steam Triton: any vendor page >= 0xFF00.
    CHECK(wh::collectionMatchesParser(0xFF00, 0x01, usbparse::HidParser::SteamTriton));
    CHECK(wh::collectionMatchesParser(0xFFFF, 0x02, usbparse::HidParser::SteamTriton));
    CHECK_FALSE(wh::collectionMatchesParser(0xFEFF, 0x01, usbparse::HidParser::SteamTriton));
    CHECK_FALSE(wh::collectionMatchesParser(0x01, 0x05, usbparse::HidParser::SteamTriton));

    // All other families: Generic Desktop (0x01) Gamepad (0x05) or Joystick (0x04).
    for (const auto p : {usbparse::HidParser::DualSense, usbparse::HidParser::DualShock4,
                         usbparse::HidParser::SwitchProUsb, usbparse::HidParser::GenericHid,
                         usbparse::HidParser::None}) {
        CHECK(wh::collectionMatchesParser(0x01, 0x05, p));
        CHECK(wh::collectionMatchesParser(0x01, 0x04, p));
        CHECK_FALSE(wh::collectionMatchesParser(0x01, 0x02, p)); // Mouse
        CHECK_FALSE(wh::collectionMatchesParser(0x01, 0x06, p)); // Keyboard
        CHECK_FALSE(wh::collectionMatchesParser(0xFF00, 0x05, p));
    }
}

TEST_CASE("WinHidCollection: pathCarriesPad filters receiver non-slot interfaces",
          "[winhid][core]") {
    cdb::PadModel plain{};
    CHECK_FALSE(plain.isReceiver());
    CHECK(wh::pathCarriesPad(R"(\\?\hid#vid_054c&pid_0ce6#7&123#)", plain));
    CHECK(wh::pathCarriesPad("", plain));

    cdb::PadModel receiver{};
    receiver.receiverFirstSlot = 1;
    receiver.receiverLastSlot = 4;
    REQUIRE(receiver.isReceiver());
    CHECK(wh::pathCarriesPad(R"(\\?\hid#vid_28de&pid_1142&mi_01#7&123#)", receiver));
    CHECK(wh::pathCarriesPad(R"(\\?\hid#vid_28de&pid_1142&mi_04#7&123#)", receiver));
    CHECK_FALSE(wh::pathCarriesPad(R"(\\?\hid#vid_28de&pid_1142&mi_00#7&123#)", receiver));
    CHECK_FALSE(wh::pathCarriesPad(R"(\\?\hid#vid_28de&pid_1142&mi_05#7&123#)", receiver));
    CHECK_FALSE(wh::pathCarriesPad(R"(\\?\hid#vid_28de&pid_1142#7&123#)", receiver));
}

TEST_CASE("WinHidCollection: classifyClaimFailure distinguishes PermissionDenied from Busy",
          "[winhid][core]") {
    CHECK(wh::classifyClaimFailure(true, true) == reducer::DirectClaimFailure::PermissionDenied);
    CHECK(wh::classifyClaimFailure(true, false) == reducer::DirectClaimFailure::Busy);
    CHECK(wh::classifyClaimFailure(false, true) == reducer::DirectClaimFailure::Busy);
    CHECK(wh::classifyClaimFailure(false, false) == reducer::DirectClaimFailure::Busy);
}

TEST_CASE("WinHidCollection: stripPrependedReportId strips leading 0x00 only when len > 1",
          "[winhid][core]") {
    const std::array<std::uint8_t, 4> prefixed{0x00, 0x01, 0xAA, 0xBB};
    const std::uint8_t* ptr = prefixed.data();
    std::size_t len = prefixed.size();
    wh::stripPrependedReportId(ptr, len);
    CHECK(ptr == prefixed.data() + 1);
    CHECK(len == 3U);

    // Non-zero leading byte stays intact.
    const std::array<std::uint8_t, 3> realId{0x01, 0xAA, 0xBB};
    ptr = realId.data();
    len = realId.size();
    wh::stripPrependedReportId(ptr, len);
    CHECK(ptr == realId.data());
    CHECK(len == 3U);

    // Single 0x00 byte or empty/null is untouched.
    const std::array<std::uint8_t, 1> singleZero{0x00};
    ptr = singleZero.data();
    len = 1U;
    wh::stripPrependedReportId(ptr, len);
    CHECK(ptr == singleZero.data());
    CHECK(len == 1U);

    ptr = nullptr;
    len = 4U;
    wh::stripPrependedReportId(ptr, len);
    CHECK(ptr == nullptr);
    CHECK(len == 4U);
}

TEST_CASE("WinHidCollection: inputCapsHaveNoReportId checks every value and button cap",
          "[winhid][core]") {
    const std::array<std::uint8_t, 0> none{};
    const std::array<std::uint8_t, 2> allZero{0, 0};
    const std::array<std::uint8_t, 2> hasOne{0, 1};

    CHECK_FALSE(wh::inputCapsHaveNoReportId(none, none));
    CHECK(wh::inputCapsHaveNoReportId(allZero, none));
    CHECK(wh::inputCapsHaveNoReportId(none, allZero));
    CHECK(wh::inputCapsHaveNoReportId(allZero, allZero));
    CHECK_FALSE(wh::inputCapsHaveNoReportId(hasOne, allZero));
    CHECK_FALSE(wh::inputCapsHaveNoReportId(allZero, hasOne));
}

TEST_CASE("WinHidCollection: GenericHidFieldMap builds and decodes full gamepad layout",
          "[winhid][core]") {
    // Range covering X(0x30), Y(0x31), Z(0x32), Rx(0x33), Ry(0x34), Rz(0x35),
    // plus a hat switch, plus duplicate usages (first declaration must win),
    // plus an inverted range and unrelated pages that must be ignored.
    const std::vector<wh::GenericHidValueCap> values{
        {0x01, 0x30, 0x35, true, 8, 0, 255},     // X, Y, Z, Rx, Ry, Rz
        {0x01, 0x30, 0x30, false, 16, 0, 65535}, // Duplicate X: ignored
        {0x01, 0x39, 0x39, false, 4, 0, 7},      // Hat switch
        {0x01, 0x39, 0x39, false, 4, 1, 8},      // Duplicate hat: ignored
        {0x01, 0x36, 0x36, false, 8, 0, 255},    // Slider (unmapped)
        {0x01, 0x35, 0x30, true, 8, 0, 255},     // Inverted range: ignored
        {0x02, 0xC4, 0xC5, true, 8, 0, 255},     // Simulation Brake/Accel (already bound)
        {0x02, 0xBB, 0xBB, false, 8, 0, 255},    // Unknown sim usage
        {0xFF00, 0x01, 0x01, false, 8, 0, 255},  // Unknown page
    };
    const std::vector<wh::GenericHidButtonCap> buttons{
        {0x05, 1, 4, true},  // Non-button page: ignored
        {0x09, 1, 16, true}, // Button page 1..16
        {0x09, 5, 8, true},  // Second button group: ignored
    };

    wh::GenericHidFieldMap map;
    map.build(values, buttons, usbhid::ButtonOrder::Western);
    REQUIRE(map.valid);
    CHECK(map.lx.present);
    CHECK(map.lx.scale.bitSize == 8);
    CHECK(map.ly.present);
    CHECK(map.rx.present);
    CHECK(map.ry.present);
    CHECK(map.lt.present);
    CHECK(map.rt.present);
    CHECK(map.hasHat);
    CHECK(map.hatLogicalMin == 0);
    CHECK(map.hasButtons);
    CHECK(map.buttonUsageMin == 1);

    const std::map<std::pair<std::uint16_t, std::uint16_t>, std::uint32_t> vals{
        {{0x01, 0x30}, 255}, // LX full right
        {{0x01, 0x31}, 0},   // LY full up (inverted -> +32767)
        {{0x01, 0x32}, 0},   // RX full left
        {{0x01, 0x35}, 255}, // RY full down (inverted -> -32767)
        {{0x01, 0x33}, 128}, // LT half
        {{0x01, 0x34}, 255}, // RT full
        {{0x01, 0x39}, 2},   // Hat East (DpadRight)
    };
    const auto readVal = [&](std::uint16_t page, std::uint16_t usage, std::uint32_t& out) {
        const auto it = vals.find({page, usage});
        if (it == vals.end()) { return false; }
        out = it->second;
        return true;
    };
    const auto readBtns = [](std::uint16_t page, std::span<std::uint16_t> out, std::size_t& count) {
        CHECK(page == 0x09);
        out[0] = 0;  // Below buttonUsageMin -> skipped
        out[1] = 1;  // Button 0 (Western A)
        out[2] = 64; // >= kMaxButtons -> skipped
        count = 3;
        return true;
    };

    usbparse::ParsedReport parsed{};
    REQUIRE(map.decode(readVal, readBtns, parsed));
    CHECK(parsed.lx > 30000);
    CHECK(parsed.ly > 30000);
    CHECK(parsed.rx < -30000);
    CHECK(parsed.ry < -30000);
    CHECK(parsed.lt == 128);
    CHECK(parsed.rt == 255);
    CHECK((parsed.wButtons & layout::kXusbDpadRight) != 0);
    CHECK((parsed.wButtons & layout::kXusbA) != 0);
}

TEST_CASE("WinHidCollection: GenericHidFieldMap handles simulation triggers, direction axes, and "
          "digital triggers",
          "[winhid][core]") {
    // Direction-axis pad (logicalMin=0, logicalMax=2 -> axisIsDirection == true)
    // plus Simulation page Brake (LT) & Accelerator (RT) and Sony-order digital triggers.
    const std::vector<wh::GenericHidValueCap> values{
        {0x01, 0x30, 0x30, false, 2, 0, 2},   // Direction LX
        {0x01, 0x31, 0x31, false, 2, 0, 2},   // Direction LY
        {0x02, 0xC5, 0xC5, false, 8, 0, 255}, // Simulation Brake -> LT
        {0x02, 0xC4, 0xC4, false, 8, 0, 255}, // Simulation Accelerator -> RT
    };
    const std::vector<wh::GenericHidButtonCap> buttons{
        {0x09, 1, 12, true},
    };
    wh::GenericHidFieldMap map;
    map.build(values, buttons, usbhid::ButtonOrder::PlayStationClassic);
    REQUIRE(map.valid);
    CHECK(map.lt.page == 0x02);
    CHECK(map.rt.page == 0x02);

    const auto& psMap = usbhid::buttonOrderMap(usbhid::ButtonOrder::PlayStationClassic);
    REQUIRE(psMap.leftTriggerIndex != usbhid::kNoDigitalTrigger);
    REQUIRE(psMap.rightTriggerIndex != usbhid::kNoDigitalTrigger);

    const auto readVal = [](std::uint16_t page, std::uint16_t usage, std::uint32_t& out) {
        if (page == 0x01 && usage == 0x30) {
            out = 0; // Left
            return true;
        }
        if (page == 0x01 && usage == 0x31) {
            out = 2; // Down
            return true;
        }
        if (page == 0x02) {
            out = 42; // Will be overridden by digital triggers
            return true;
        }
        return false;
    };
    const auto readBtns = [&](std::uint16_t, std::span<std::uint16_t> out, std::size_t& count) {
        out[0] = static_cast<std::uint16_t>(1 + psMap.leftTriggerIndex);
        out[1] = static_cast<std::uint16_t>(1 + psMap.rightTriggerIndex);
        count = 2;
        return true;
    };

    usbparse::ParsedReport parsed{};
    REQUIRE(map.decode(readVal, readBtns, parsed));
    CHECK((parsed.wButtons & layout::kXusbDpadLeft) != 0);
    CHECK((parsed.wButtons & layout::kXusbDpadDown) != 0);
    CHECK(parsed.lt == 255);
    CHECK(parsed.rt == 255);
}

TEST_CASE("WinHidCollection: GenericHidFieldMap rejects empty layout and handles failed reads",
          "[winhid][core]") {
    wh::GenericHidFieldMap empty;
    empty.build({}, {}, usbhid::ButtonOrder::Western);
    CHECK_FALSE(empty.valid);
    usbparse::ParsedReport parsed{};
    CHECK_FALSE(empty.decode(
        [](std::uint16_t, std::uint16_t, std::uint32_t&) { return false; },
        [](std::uint16_t, std::span<std::uint16_t>, std::size_t&) { return false; }, parsed));

    // Adversarial INT32_MIN/INT32_MAX hat bounds must not trigger signed overflow UB.
    const std::vector<wh::GenericHidValueCap> extremeHat{
        {0x01, 0x39, 0x39, false, 32, std::numeric_limits<std::int32_t>::min(),
         std::numeric_limits<std::int32_t>::max()},
    };
    wh::GenericHidFieldMap hatMap;
    hatMap.build(extremeHat, {}, usbhid::ButtonOrder::Western);
    REQUIRE(hatMap.valid);
    usbparse::ParsedReport out{};
    REQUIRE(hatMap.decode(
        [](std::uint16_t, std::uint16_t, std::uint32_t& raw) {
            raw = 0xFFFFFFFFU;
            return true;
        },
        [](std::uint16_t, std::span<std::uint16_t>, std::size_t&) { return false; }, out));
    CHECK(out.wButtons == 0U);

    // Hat-only valid map with out-of-range hat and failing button read.
    const std::vector<wh::GenericHidValueCap> hatOnly{
        {0x01, 0x39, 0x39, false, 4, 1, 8},
    };
    const std::vector<wh::GenericHidButtonCap> btns{{0x09, 1, 4, false}};
    wh::GenericHidFieldMap map;
    map.build(hatOnly, btns, usbhid::ButtonOrder::Western);
    REQUIRE(map.valid);
    CHECK(map.decode(
        [](std::uint16_t, std::uint16_t, std::uint32_t& out) {
            out = 0; // Below hatLogicalMin(1) -> neutral
            return true;
        },
        [](std::uint16_t, std::span<std::uint16_t>, std::size_t&) { return false; }, parsed));
    CHECK(parsed.wButtons == 0);

    // Oversized count returned by readButtons is safely clamped to buffer capacity.
    CHECK(map.decode([](std::uint16_t, std::uint16_t, std::uint32_t&) { return false; },
                     [](std::uint16_t, std::span<std::uint16_t> out, std::size_t& count) {
                         out[0] = 1;
                         count = 1000;
                         return true;
                     },
                     parsed));
}
