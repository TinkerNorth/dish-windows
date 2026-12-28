// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Cross-repo canonical Protocol v7 golden byte vectors (Round 2 Errata):
// verifies exact byte-for-byte wire encoding/decoding for all 8 Protocol v7
// UDP 9876 frames (0x0019..0x0020) and all 3 MediaKind::Cursor (0x07) packets,
// plus 32-byte HKDF sessionSalt derivation and Sunshine Moonlight control sizes.

#include "core/Bits.h"
#include "core/model/Protocol.h"
#include "core/model/Protocol7Wire.h"
#include "core/moonlight/MoonlightControl.h"
#include "core/screen/ScreenWire.h"
#include "core/wire/SessionCrypto.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

namespace {

std::vector<std::uint8_t> frameUdpMessage(std::uint16_t type, const std::uint8_t* payload,
                                          std::size_t payloadLen) {
    std::vector<std::uint8_t> out(4U + payloadLen, 0U);
    dish::bits::storeBe16(out.data() + 0, type);
    dish::bits::storeBe16(out.data() + 2, static_cast<std::uint16_t>(payloadLen));
    if (payloadLen > 0U && payload != nullptr) { std::memcpy(out.data() + 4, payload, payloadLen); }
    return out;
}

} // namespace

TEST_CASE("Protocol v7 golden vectors: 0x0019..0x0020 match exact wire bytes",
          "[protocol][v7][vectors]") {
    // 1. 0x0019 MSG_KEYBOARD (14 B)
    {
        dish::proto7::KeyboardEvent ev{};
        ev.hidUsage = 0x0006U;
        ev.flags = dish::proto7::kKeyFlagDown;
        ev.modifiers = dish::proto7::kModLCtrl;
        ev.seq = 42U;
        ev.eventTimeUs = 0x01020304U;
        const auto body = dish::proto7::encodeKeyboard(ev);
        const auto framed = frameUdpMessage(dish::proto::kMsgKeyboard, body.data(), body.size());
        const std::vector<std::uint8_t> expected{0x00, 0x19, 0x00, 0x0A, 0x06, 0x00, 0x01,
                                                 0x01, 0x2A, 0x00, 0x04, 0x03, 0x02, 0x01};
        CHECK(framed == expected);
        const auto decoded = dish::proto7::decodeKeyboard(body.data(), body.size());
        REQUIRE(decoded.has_value());
        CHECK(decoded->hidUsage == 0x0006U);
        CHECK(decoded->flags == dish::proto7::kKeyFlagDown);
        CHECK(decoded->modifiers == dish::proto7::kModLCtrl);
        CHECK(decoded->seq == 42U);
        CHECK(decoded->eventTimeUs == 0x01020304U);
    }

    // 2. 0x001A MSG_TEXT (10 B)
    {
        const std::array<std::uint8_t, 2> text{'H', 'i'};
        std::array<std::uint8_t, 32> body{};
        const std::size_t n =
            dish::proto7::encodeText(7U, text.data(), text.size(), body.data(), body.size());
        REQUIRE(n == 6U);
        const auto framed = frameUdpMessage(dish::proto::kMsgText, body.data(), n);
        const std::vector<std::uint8_t> expected{0x00, 0x1A, 0x00, 0x06, 0x07,
                                                 0x00, 0x02, 0x00, 0x48, 0x69};
        CHECK(framed == expected);
    }

    // 3. 0x001B MSG_POINTER_ABS (20 B)
    {
        dish::proto7::PointerAbsEvent ev{};
        ev.normX = 0x8000U;
        ev.normY = 0x4000U;
        ev.buttons = dish::proto7::kPtrBtnLeft;
        ev.flags = dish::proto7::kPtrAbsFlagHasMove | dish::proto7::kPtrAbsFlagHasButtons |
                   dish::proto7::kPtrAbsFlagHasScroll;
        ev.wheelV = -120;
        ev.wheelH = 60;
        ev.seq = 5U;
        ev.eventTimeUs = 100'000U;
        const auto body = dish::proto7::encodePointerAbs(ev);
        const auto framed = frameUdpMessage(dish::proto::kMsgPointerAbs, body.data(), body.size());
        const std::vector<std::uint8_t> expected{0x00, 0x1B, 0x00, 0x10, 0x00, 0x80, 0x00,
                                                 0x40, 0x01, 0x07, 0x88, 0xFF, 0x3C, 0x00,
                                                 0x05, 0x00, 0xA0, 0x86, 0x01, 0x00};
        CHECK(framed == expected);
        const auto decoded = dish::proto7::decodePointerAbs(body.data(), body.size());
        REQUIRE(decoded.has_value());
        CHECK(decoded->normX == 0x8000U);
        CHECK(decoded->normY == 0x4000U);
        CHECK(decoded->wheelV == -120);
        CHECK(decoded->wheelH == 60);
        CHECK(decoded->eventTimeUs == 100'000U);
    }

    // 4. 0x001C MSG_POINTER_REL (18 B)
    {
        dish::proto7::PointerRelEvent ev{};
        ev.dx = -15;
        ev.dy = 24;
        ev.buttons = dish::proto7::kPtrBtnRight;
        ev.flags = dish::proto7::kPtrRelFlagRawGameDelta | dish::proto7::kPtrRelFlagHasButtons;
        ev.wheelV = 120;
        ev.wheelH = -60;
        ev.eventTimeUs = 1'000'000U;
        const auto body = dish::proto7::encodePointerRel(ev);
        const auto framed = frameUdpMessage(dish::proto::kMsgPointerRel, body.data(), body.size());
        const std::vector<std::uint8_t> expected{0x00, 0x1C, 0x00, 0x0E, 0xF1, 0xFF,
                                                 0x18, 0x00, 0x02, 0x03, 0x78, 0x00,
                                                 0xC4, 0xFF, 0x40, 0x42, 0x0F, 0x00};
        CHECK(framed == expected);
        const auto decoded = dish::proto7::decodePointerRel(body.data(), body.size());
        REQUIRE(decoded.has_value());
        CHECK(decoded->dx == -15);
        CHECK(decoded->dy == 24);
        CHECK(decoded->wheelV == 120);
        CHECK(decoded->wheelH == -60);
    }

    // 5. 0x001D MSG_TOUCH (22 B)
    {
        dish::proto7::TouchContact c{};
        c.pointerId = 1U;
        c.eventType = 1U;
        c.rotationDeg = 0xFFU;
        c.normX = 0x4000U;
        c.normY = 0x8000U;
        c.pressure = 0xFFFFU;
        c.contactRadius = 20U;
        std::array<std::uint8_t, 64> body{};
        const std::size_t n = dish::proto7::encodeTouch(&c, 1U, 0U, body.data(), body.size());
        REQUIRE(n == 18U);
        const auto framed = frameUdpMessage(dish::proto::kMsgTouch, body.data(), n);
        const std::vector<std::uint8_t> expected{0x00, 0x1D, 0x00, 0x12, 0x01, 0x00, 0x00, 0x00,
                                                 0x01, 0x00, 0x00, 0x00, 0x01, 0xFF, 0x00, 0x40,
                                                 0x00, 0x80, 0xFF, 0xFF, 0x14, 0x00};
        CHECK(framed == expected);
    }

    // 6. 0x001E MSG_PEN (22 B)
    {
        dish::proto7::PenEvent ev{};
        ev.eventType = 2U;
        ev.toolAndButtons = 0x11U;
        ev.normX = 0x2000U;
        ev.normY = 0x6000U;
        ev.pressure = 0x8000U;
        ev.tiltXDeg = -30;
        ev.tiltYDeg = 45;
        ev.rotationDeg = 180U;
        ev.eventTimeUs = 1000U;
        const auto body = dish::proto7::encodePen(ev);
        const auto framed = frameUdpMessage(dish::proto::kMsgPen, body.data(), body.size());
        const std::vector<std::uint8_t> expected{0x00, 0x1E, 0x00, 0x12, 0x02, 0x11, 0x00, 0x20,
                                                 0x00, 0x60, 0x00, 0x80, 0xE2, 0xFF, 0x2D, 0x00,
                                                 0xB4, 0x00, 0xE8, 0x03, 0x00, 0x00};
        CHECK(framed == expected);
    }

    // 7. 0x001F MSG_CLIPBOARD (16 B)
    {
        const std::array<std::uint8_t, 2> clipBytes{'O', 'K'};
        dish::proto7::ClipboardChunk chunk{};
        chunk.transferId = 0x11223344U;
        chunk.chunkIdx = 0U;
        chunk.chunkTotal = 1U;
        chunk.flags = 0U;
        chunk.mimeType = 0U;
        chunk.bytes = clipBytes.data();
        chunk.length = clipBytes.size();
        std::array<std::uint8_t, 64> body{};
        const std::size_t n = dish::proto7::encodeClipboardChunk(chunk, body.data(), body.size());
        REQUIRE(n == 12U);
        const auto framed = frameUdpMessage(dish::proto::kMsgClipboard, body.data(), n);
        const std::vector<std::uint8_t> expected{0x00, 0x1F, 0x00, 0x0C, 0x11, 0x22, 0x33, 0x44,
                                                 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x4F, 0x4B};
        CHECK(framed == expected);
        const auto decoded = dish::proto7::decodeClipboardChunk(body.data(), n);
        REQUIRE(decoded.has_value());
        CHECK(decoded->transferId == 0x11223344U);
        CHECK(decoded->chunkTotal == 1U);
        CHECK(decoded->length == 2U);
    }

    // 8. 0x0020 MSG_SESSION_MODE (12 B)
    {
        dish::proto7::SessionModeMessage msg{};
        msg.mode = dish::proto7::SessionModeWire::Game;
        msg.reason = dish::proto7::SessionModeReason::GameLaunched;
        msg.flags =
            dish::proto7::kSessionModeFlagCursorSeparate | dish::proto7::kSessionModeFlagHdrActive;
        msg.screenEpoch = 42U;
        const auto body = dish::proto7::encodeSessionMode(msg);
        const auto framed = frameUdpMessage(dish::proto::kMsgSessionMode, body.data(), body.size());
        const std::vector<std::uint8_t> expected{0x00, 0x20, 0x00, 0x08, 0x01, 0x02,
                                                 0x00, 0x03, 0x00, 0x00, 0x00, 0x2A};
        CHECK(framed == expected);
        const auto decoded = dish::proto7::decodeSessionMode(body.data(), body.size());
        REQUIRE(decoded.has_value());
        CHECK(decoded->mode == dish::proto7::SessionModeWire::Game);
        CHECK(decoded->reason == dish::proto7::SessionModeReason::GameLaunched);
        CHECK(decoded->flags == 0x0003U);
        CHECK(decoded->screenEpoch == 42U);
    }
}

TEST_CASE("Protocol v7 golden vectors: MediaKind::Cursor 0x07 Pos, Std, and Shape",
          "[protocol][v7][cursor][vectors]") {
    // 9. Cursor Pos (12 B)
    {
        dish::screen::CursorHeader cur{};
        cur.visible = true;
        cur.shapeGen = 3U;
        cur.x = 960;
        cur.y = 540;
        std::array<std::uint8_t, 32> buf{};
        const std::size_t n = dish::screen::encodeCursor(buf.data(), cur);
        REQUIRE(n == 12U);
        const std::vector<std::uint8_t> actual(buf.begin(), buf.begin() + 12);
        const std::vector<std::uint8_t> expected{0x07, 0x01, 0x00, 0x03, 0x03, 0xC0,
                                                 0x02, 0x1C, 0x00, 0x00, 0x00, 0x00};
        CHECK(actual == expected);
        dish::screen::CursorHeader decoded{};
        REQUIRE(dish::screen::decodeCursor(actual.data(), actual.size(), decoded));
        CHECK(decoded.visible);
        CHECK_FALSE(decoded.hasShape);
        CHECK_FALSE(decoded.hasStandardShape);
        CHECK(decoded.shapeGen == 3U);
        CHECK(decoded.x == 960);
        CHECK(decoded.y == 540);
    }

    // 10. Cursor Std (13 B)
    {
        dish::screen::CursorHeader cur{};
        cur.visible = true;
        cur.hasStandardShape = true;
        cur.shapeGen = 4U;
        cur.x = -10;
        cur.y = 20;
        cur.hotspotX = 4U;
        cur.hotspotY = 8U;
        cur.standardShapeId = 2U;
        std::array<std::uint8_t, 32> buf{};
        const std::size_t n = dish::screen::encodeCursor(buf.data(), cur);
        REQUIRE(n == 13U);
        const std::vector<std::uint8_t> actual(buf.begin(), buf.begin() + 13);
        const std::vector<std::uint8_t> expected{0x07, 0x05, 0x00, 0x04, 0xFF, 0xF6, 0x00,
                                                 0x14, 0x00, 0x04, 0x00, 0x08, 0x02};
        CHECK(actual == expected);
        dish::screen::CursorHeader decoded{};
        REQUIRE(dish::screen::decodeCursor(actual.data(), actual.size(), decoded));
        CHECK(decoded.visible);
        CHECK(decoded.hasStandardShape);
        CHECK(decoded.x == -10);
        CHECK(decoded.y == 20);
        CHECK(decoded.standardShapeId == 2U);
    }

    // 11. Cursor Shape (22 B)
    {
        const std::array<std::uint8_t, 4> pixel{0x4F, 0xE3, 0xFF, 0xFF};
        dish::screen::CursorHeader cur{};
        cur.visible = true;
        cur.hasShape = true;
        cur.shapeGen = 5U;
        cur.x = 100;
        cur.y = 200;
        cur.width = 1U;
        cur.height = 1U;
        cur.chunkIdx = 0U;
        cur.chunkTotal = 1U;
        cur.shapeData = pixel.data();
        cur.shapeDataBytes = pixel.size();
        std::array<std::uint8_t, 64> buf{};
        const std::size_t n = dish::screen::encodeCursor(buf.data(), cur);
        REQUIRE(n == 22U);
        const std::vector<std::uint8_t> actual(buf.begin(), buf.begin() + 22);
        const std::vector<std::uint8_t> expected{0x07, 0x03, 0x00, 0x05, 0x00, 0x64, 0x00, 0xC8,
                                                 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01,
                                                 0x00, 0x01, 0x4F, 0xE3, 0xFF, 0xFF};
        CHECK(actual == expected);
        dish::screen::CursorHeader decoded{};
        REQUIRE(dish::screen::decodeCursor(actual.data(), actual.size(), decoded));
        CHECK(decoded.visible);
        CHECK(decoded.hasShape);
        CHECK(decoded.width == 1U);
        CHECK(decoded.height == 1U);
        REQUIRE(decoded.shapeDataBytes == 4U);
        CHECK(std::memcmp(decoded.shapeData, pixel.data(), 4U) == 0);
    }
}

TEST_CASE("Sunshine Moonlight control packet sizes match wire contract exactly",
          "[moonlight][control][vectors]") {
    std::array<std::uint8_t, dish::moonlight::kMaxControlPlaintextBytes> buf{};
    CHECK(dish::moonlight::encodeKeyboardEvent(true, 0x8041U, 0x01U, 0x00U, buf.data()) == 18U);
    CHECK(dish::moonlight::encodeRequestIdrFrame(buf.data()) == 12U);
    CHECK(dish::moonlight::encodeInvalidateRefFrames(10ULL, 12ULL, buf.data()) == 24U);
    dish::moonlight::FrameFecStatus st{};
    st.frameIndex = 7U;
    CHECK(dish::moonlight::encodeFrameFecStatus(st, buf.data()) == 32U);

    // 32-byte HKDF sessionSalt accepted cleanly alongside legacy 8-byte salts.
    const std::array<std::uint8_t, dish::wire::kCryptoKeySize> key{};
    std::array<std::uint8_t, dish::wire::kSessionSaltSizeV7> salt32{};
    salt32.fill(0xA5U);
    std::array<std::uint8_t, dish::wire::kCryptoKeySize> out32{};
    std::array<std::uint8_t, dish::wire::kCryptoKeySize> out8{};
    dish::wire::deriveSessionKeyEx(key.data(), salt32.data(), salt32.size(), 0x11223344U,
                                   out32.data());
    dish::wire::deriveSessionKey(key.data(), salt32.data(), 0x11223344U, out8.data());
    CHECK(out32 != out8);
}
