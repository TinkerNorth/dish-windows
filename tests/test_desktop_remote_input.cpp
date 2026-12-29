// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/DesktopRemoteInputCoordinator.h"
#include "core/model/Protocol.h"
#include "core/moonlight/MoonlightControl.h"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <tuple>
#include <vector>

using dish::composer::DesktopRemoteInputCoordinator;
using dish::composer::RemoteInputTransport;

namespace {

struct RecordedTransport {
    bool moonlightActive = false;
    std::vector<std::tuple<bool, std::uint16_t, std::uint8_t>> mlKeys;
    std::vector<std::string> mlTexts;
    std::vector<std::tuple<std::int16_t, std::int16_t, std::int16_t, std::int16_t>> mlAbsMoves;
    std::vector<std::pair<bool, std::uint8_t>> mlButtons;
    std::vector<std::int16_t> mlScrollV;
    std::vector<std::int16_t> mlScrollH;

    std::vector<dish::proto7::KeyboardEvent> satKeys;
    std::vector<std::pair<std::uint16_t, std::string>> satTexts;
    std::vector<dish::proto7::PointerAbsEvent> satPointers;
    std::vector<std::pair<std::uint16_t, std::string>> satClips;

    RemoteInputTransport make() {
        RemoteInputTransport t;
        t.isMoonlightActive = [this] { return moonlightActive; };
        t.sendMoonlightKey = [this](bool down, std::uint16_t vk, std::uint8_t mods) {
            mlKeys.emplace_back(down, vk, mods);
        };
        t.sendMoonlightUtf8Text = [this](const std::uint8_t* data, std::size_t len) {
            mlTexts.emplace_back(reinterpret_cast<const char*>(data), len);
        };
        t.sendMoonlightMouseAbs = [this](std::int16_t x, std::int16_t y, std::int16_t rw,
                                         std::int16_t rh) {
            mlAbsMoves.emplace_back(x, y, rw, rh);
        };
        t.sendMoonlightMouseButton = [this](bool down, std::uint8_t btn) {
            mlButtons.emplace_back(down, btn);
        };
        t.sendMoonlightScrollV = [this](std::int16_t c) { mlScrollV.push_back(c); };
        t.sendMoonlightScrollH = [this](std::int16_t c) { mlScrollH.push_back(c); };
        t.sendSatelliteKey = [this](const dish::proto7::KeyboardEvent& ev) {
            satKeys.push_back(ev);
        };
        t.sendSatelliteText = [this](std::uint16_t seq, const std::uint8_t* data, std::size_t len) {
            satTexts.emplace_back(seq, std::string(reinterpret_cast<const char*>(data), len));
        };
        t.sendSatellitePointerAbs = [this](const dish::proto7::PointerAbsEvent& ev) {
            satPointers.push_back(ev);
        };
        t.sendSatelliteClipboard = [this](const dish::proto7::ClipboardChunk& ch) {
            satClips.emplace_back(ch.transferId,
                                  std::string(reinterpret_cast<const char*>(ch.bytes), ch.length));
        };
        return t;
    }
};

} // namespace

TEST_CASE("DesktopRemoteInputCoordinator dispatches Satellite special keys, text, abs pointer, "
          "and clipboard",
          "[composer][remote_input]") {
    RecordedTransport rec;
    DesktopRemoteInputCoordinator coord(rec.make());

    CHECK_FALSE(coord.sendSpecialKey(QStringLiteral("bogus")));
    CHECK(rec.satKeys.empty());

    REQUIRE(coord.sendSpecialKey(QStringLiteral("altTab")));
    REQUIRE(rec.satKeys.size() == 2U);
    CHECK(rec.satKeys[0].seq == 1U);
    CHECK(rec.satKeys[0].hidUsage == 0x2BU);
    CHECK(rec.satKeys[0].modifiers == dish::proto7::kModLAlt);
    CHECK(rec.satKeys[0].flags == dish::proto7::kKeyFlagDown);
    CHECK(rec.satKeys[1].seq == 2U);
    CHECK(rec.satKeys[1].modifiers == 0U);
    CHECK(rec.satKeys[1].flags == 0U);

    coord.sendVirtualKeyboardText(QString());
    CHECK(rec.satTexts.empty());
    coord.sendVirtualKeyboardText(QStringLiteral("hello"));
    REQUIRE(rec.satTexts.size() == 1U);
    CHECK(rec.satTexts[0].first == 3U);
    CHECK(rec.satTexts[0].second == "hello");

    coord.sendDesktopPointerAbs(1.5, -0.5, 0xFF, 40000, -40000, true, true, true);
    REQUIRE(rec.satPointers.size() == 1U);
    CHECK(rec.satPointers[0].seq == 1U);
    CHECK(rec.satPointers[0].normX == 65535U);
    CHECK(rec.satPointers[0].normY == 0U);
    CHECK(rec.satPointers[0].buttons == 0x1FU);
    CHECK(rec.satPointers[0].wheelV == 32767);
    CHECK(rec.satPointers[0].wheelH == -32768);

    coord.sendClipboardText(QString());
    CHECK(rec.satClips.empty());
    coord.sendClipboardText(QStringLiteral("clip-data"));
    REQUIRE(rec.satClips.size() == 1U);
    CHECK(rec.satClips[0].first == 4U);
    CHECK(rec.satClips[0].second == "clip-data");
}

TEST_CASE("DesktopRemoteInputCoordinator dispatches Moonlight keys, chunked UTF-8 text, and "
          "button edge diffs",
          "[composer][remote_input]") {
    RecordedTransport rec;
    rec.moonlightActive = true;
    DesktopRemoteInputCoordinator coord(rec.make());

    REQUIRE(coord.sendSpecialKey(QStringLiteral("ctrlAltDel")));
    REQUIRE(rec.mlKeys.size() == 2U);
    CHECK(std::get<0>(rec.mlKeys[0]) == true);
    CHECK(std::get<1>(rec.mlKeys[0]) == dish::moonlight::usbHidToWin32Vk(0x4CU));
    CHECK(std::get<2>(rec.mlKeys[0]) ==
          static_cast<std::uint8_t>(dish::moonlight::kModCtrl | dish::moonlight::kModAlt));
    CHECK(std::get<0>(rec.mlKeys[1]) == false);
    CHECK(std::get<2>(rec.mlKeys[1]) == 0U);

    // Chunk text larger than kUtf8TextMaxBytes into multiple packets.
    const QString longText(static_cast<qsizetype>(dish::moonlight::kUtf8TextMaxBytes + 5U),
                           QLatin1Char('x'));
    coord.sendVirtualKeyboardText(longText);
    REQUIRE(rec.mlTexts.size() == 2U);
    CHECK(rec.mlTexts[0].size() == dish::moonlight::kUtf8TextMaxBytes);
    CHECK(rec.mlTexts[1].size() == 5U);

    coord.sendDesktopPointerAbs(0.5, 1.0, dish::proto7::kPtrBtnLeft, 120, -60, true, true, true);
    REQUIRE(rec.mlAbsMoves.size() == 1U);
    CHECK(std::get<0>(rec.mlAbsMoves[0]) == 16384);
    CHECK(std::get<1>(rec.mlAbsMoves[0]) == 32767);
    REQUIRE(rec.mlButtons.size() == 1U);
    CHECK(rec.mlButtons[0] == std::pair<bool, std::uint8_t>{true, dish::moonlight::kMouseBtnLeft});
    REQUIRE(rec.mlScrollV.size() == 1U);
    CHECK(rec.mlScrollV[0] == 120);
    REQUIRE(rec.mlScrollH.size() == 1U);
    CHECK(rec.mlScrollH[0] == -60);

    // Repeating same button state emits no extra button event until reset or release.
    coord.sendDesktopPointerAbs(0.5, 1.0, dish::proto7::kPtrBtnLeft, 0, 0, false, true, false);
    CHECK(rec.mlButtons.size() == 1U);
    coord.resetMoonlightButtons();
    coord.sendDesktopPointerAbs(0.5, 1.0, dish::proto7::kPtrBtnLeft, 0, 0, false, true, false);
    CHECK(rec.mlButtons.size() == 2U);
}
