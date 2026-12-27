// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure, zero-allocation Protocol 7 UDP 9876 payload encoders and decoders for
// 0x0016 (24 B v7 extension) and 0x0019..0x0020 (keyboard, UTF-8 text, abs/rel
// pointer, touch, pen, opt-in clipboard, and Game/Desktop session mode sync).

#pragma once

#include "core/Bits.h"
#include "core/model/Protocol.h"
#include "core/reducer/TouchpadRouting.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>

namespace dish::proto7 {

// ── 0x0016 MSG_POINTER v7 extension (24 B) ──────────────────────────────────
inline std::array<std::uint8_t, proto::kSessionPointerV7PayloadBytes>
encodeSessionPointerV7(const reducer::TouchpadForward& f, std::int16_t scrollH,
                       std::uint32_t eventTimeUs) noexcept {
    std::array<std::uint8_t, proto::kSessionPointerV7PayloadBytes> out{};
    std::uint8_t fingerFlags = 0U;
    if (f.finger0Active) { fingerFlags |= proto::kPointerFinger0Active; }
    if (f.finger1Active) { fingerFlags |= proto::kPointerFinger1Active; }
    std::uint8_t buttons = 0U;
    if (f.buttonPressed) { buttons |= proto::kPointerButtonLeft; }
    if (f.rightPressed) { buttons |= proto::kPointerButtonRight; }
    if (f.middlePressed) { buttons |= proto::kPointerButtonMiddle; }
    out[0] = fingerFlags;
    out[1] = buttons;
    out[2] = f.finger0Id;
    bits::storeLe16(out.data() + 3, bits::asUint16(f.finger0X));
    bits::storeLe16(out.data() + 5, bits::asUint16(f.finger0Y));
    out[7] = f.finger1Id;
    bits::storeLe16(out.data() + 8, bits::asUint16(f.finger1X));
    bits::storeLe16(out.data() + 10, bits::asUint16(f.finger1Y));
    bits::storeLe32(out.data() + 12, f.eventTimeMs);
    bits::storeLe16(out.data() + 16, bits::asUint16(f.scrollV));
    bits::storeLe16(out.data() + 18, bits::asUint16(scrollH));
    bits::storeLe32(out.data() + 20, eventTimeUs);
    return out;
}

// ── 0x0019 MSG_KEYBOARD (10 B) ──────────────────────────────────────────────
inline constexpr std::uint8_t kKeyFlagDown = 0x01U;
inline constexpr std::uint8_t kKeyFlagAutoRepeat = 0x02U;
inline constexpr std::uint8_t kKeyFlagReleaseAll = 0x04U;
inline constexpr std::uint8_t kModLCtrl = 0x01U;
inline constexpr std::uint8_t kModLShift = 0x02U;
inline constexpr std::uint8_t kModLAlt = 0x04U;
inline constexpr std::uint8_t kModLMeta = 0x08U;
inline constexpr std::uint8_t kModRCtrl = 0x10U;
inline constexpr std::uint8_t kModRShift = 0x20U;
inline constexpr std::uint8_t kModRAlt = 0x40U;
inline constexpr std::uint8_t kModRMeta = 0x80U;

struct KeyboardEvent {
    std::uint16_t hidUsage = 0U;
    std::uint8_t flags = 0U;
    std::uint8_t modifiers = 0U;
    std::uint16_t seq = 0U;
    std::uint32_t eventTimeUs = 0U;
};

inline std::array<std::uint8_t, proto::kKeyboardPayloadBytes>
encodeKeyboard(const KeyboardEvent& ev) noexcept {
    std::array<std::uint8_t, proto::kKeyboardPayloadBytes> out{};
    bits::storeLe16(out.data() + 0, ev.hidUsage);
    out[2] = ev.flags;
    out[3] = ev.modifiers;
    bits::storeLe16(out.data() + 4, ev.seq);
    bits::storeLe32(out.data() + 6, ev.eventTimeUs);
    return out;
}

inline std::optional<KeyboardEvent> decodeKeyboard(const std::uint8_t* data,
                                                   std::size_t len) noexcept {
    if (data == nullptr || len < proto::kKeyboardPayloadBytes) { return std::nullopt; }
    KeyboardEvent ev{};
    ev.hidUsage = bits::loadLe16(data + 0);
    ev.flags = data[2];
    ev.modifiers = data[3];
    ev.seq = bits::loadLe16(data + 4);
    ev.eventTimeUs = bits::loadLe32(data + 6);
    return ev;
}

// ── 0x001A MSG_TEXT (4 + 1..256 B) ──────────────────────────────────────────
inline std::size_t encodeText(std::uint16_t seq, const std::uint8_t* utf8, std::size_t utf8Len,
                              std::uint8_t* out, std::size_t outCap) noexcept {
    if (utf8 == nullptr || out == nullptr || utf8Len == 0U ||
        utf8Len > static_cast<std::size_t>(proto::kTextMaxUtf8Bytes) ||
        outCap < static_cast<std::size_t>(proto::kTextHeaderBytes) + utf8Len) {
        return 0U;
    }
    bits::storeLe16(out + 0, seq);
    bits::storeLe16(out + 2, static_cast<std::uint16_t>(utf8Len));
    std::memcpy(out + 4, utf8, utf8Len);
    return static_cast<std::size_t>(proto::kTextHeaderBytes) + utf8Len;
}

// ── 0x001B MSG_POINTER_ABS (16 B) ───────────────────────────────────────────
inline constexpr std::uint8_t kPtrBtnLeft = 0x01U;
inline constexpr std::uint8_t kPtrBtnRight = 0x02U;
inline constexpr std::uint8_t kPtrBtnMiddle = 0x04U;
inline constexpr std::uint8_t kPtrBtnX1 = 0x08U;
inline constexpr std::uint8_t kPtrBtnX2 = 0x10U;

inline constexpr std::uint8_t kPtrAbsFlagHasMove = 0x01U;
inline constexpr std::uint8_t kPtrAbsFlagHasButtons = 0x02U;
inline constexpr std::uint8_t kPtrAbsFlagHasScroll = 0x04U;

struct PointerAbsEvent {
    std::uint16_t normX = 0U;
    std::uint16_t normY = 0U;
    std::uint8_t buttons = 0U;
    std::uint8_t flags = 0U;
    std::int16_t wheelV = 0;
    std::int16_t wheelH = 0;
    std::uint16_t seq = 0U;
    std::uint32_t eventTimeUs = 0U;
};

inline std::array<std::uint8_t, proto::kPointerAbsPayloadBytes>
encodePointerAbs(const PointerAbsEvent& ev) noexcept {
    std::array<std::uint8_t, proto::kPointerAbsPayloadBytes> out{};
    bits::storeLe16(out.data() + 0, ev.normX);
    bits::storeLe16(out.data() + 2, ev.normY);
    out[4] = ev.buttons;
    out[5] = ev.flags;
    bits::storeLe16(out.data() + 6, bits::asUint16(ev.wheelV));
    bits::storeLe16(out.data() + 8, bits::asUint16(ev.wheelH));
    bits::storeLe16(out.data() + 10, ev.seq);
    bits::storeLe32(out.data() + 12, ev.eventTimeUs);
    return out;
}

inline std::optional<PointerAbsEvent> decodePointerAbs(const std::uint8_t* data,
                                                       std::size_t len) noexcept {
    if (data == nullptr || len < proto::kPointerAbsPayloadBytes) { return std::nullopt; }
    PointerAbsEvent ev{};
    ev.normX = bits::loadLe16(data + 0);
    ev.normY = bits::loadLe16(data + 2);
    ev.buttons = data[4];
    ev.flags = data[5];
    ev.wheelV = static_cast<std::int16_t>(bits::loadLe16(data + 6));
    ev.wheelH = static_cast<std::int16_t>(bits::loadLe16(data + 8));
    ev.seq = bits::loadLe16(data + 10);
    ev.eventTimeUs = bits::loadLe32(data + 12);
    return ev;
}

// ── 0x001C MSG_POINTER_REL (14 B) ───────────────────────────────────────────
inline constexpr std::uint8_t kPtrRelFlagRawGameDelta = 0x01U;
inline constexpr std::uint8_t kPtrRelFlagHasButtons = 0x02U;

struct PointerRelEvent {
    std::int16_t dx = 0;
    std::int16_t dy = 0;
    std::uint8_t buttons = 0U;
    std::uint8_t flags = 0U;
    std::int16_t wheelV = 0;
    std::int16_t wheelH = 0;
    std::uint32_t eventTimeUs = 0U;
};

inline std::array<std::uint8_t, proto::kPointerRelPayloadBytes>
encodePointerRel(const PointerRelEvent& ev) noexcept {
    std::array<std::uint8_t, proto::kPointerRelPayloadBytes> out{};
    bits::storeLe16(out.data() + 0, bits::asUint16(ev.dx));
    bits::storeLe16(out.data() + 2, bits::asUint16(ev.dy));
    out[4] = ev.buttons;
    out[5] = ev.flags;
    bits::storeLe16(out.data() + 6, bits::asUint16(ev.wheelV));
    bits::storeLe16(out.data() + 8, bits::asUint16(ev.wheelH));
    bits::storeLe32(out.data() + 10, ev.eventTimeUs);
    return out;
}

inline std::optional<PointerRelEvent> decodePointerRel(const std::uint8_t* data,
                                                       std::size_t len) noexcept {
    if (data == nullptr || len < proto::kPointerRelPayloadBytes) { return std::nullopt; }
    PointerRelEvent ev{};
    ev.dx = static_cast<std::int16_t>(bits::loadLe16(data + 0));
    ev.dy = static_cast<std::int16_t>(bits::loadLe16(data + 2));
    ev.buttons = data[4];
    ev.flags = data[5];
    ev.wheelV = static_cast<std::int16_t>(bits::loadLe16(data + 6));
    ev.wheelH = static_cast<std::int16_t>(bits::loadLe16(data + 8));
    ev.eventTimeUs = bits::loadLe32(data + 10);
    return ev;
}

// ── 0x001D MSG_TOUCH (4 + 14 * N B) ─────────────────────────────────────────
struct TouchContact {
    std::uint32_t pointerId = 0U;
    std::uint8_t eventType = 0U; // 1=down,2=move,3=up,4=cancel,5=hover
    std::uint8_t rotationDeg = 0xFFU;
    std::uint16_t normX = 0U;
    std::uint16_t normY = 0U;
    std::uint16_t pressure = 0U;
    std::uint16_t contactRadius = 0U;
};

inline std::size_t encodeTouch(const TouchContact* contacts, std::size_t count,
                               std::uint8_t displayTarget, std::uint8_t* out,
                               std::size_t outCap) noexcept {
    if (contacts == nullptr || out == nullptr || count == 0U ||
        count > static_cast<std::size_t>(proto::kTouchMaxContacts)) {
        return 0U;
    }
    const std::size_t need = static_cast<std::size_t>(proto::kTouchHeaderBytes) +
                             (count * static_cast<std::size_t>(proto::kTouchContactBytes));
    if (outCap < need) { return 0U; }
    out[0] = static_cast<std::uint8_t>(count);
    out[1] = static_cast<std::uint8_t>(displayTarget & 0x0FU);
    out[2] = 0U;
    out[3] = 0U;
    for (std::size_t i = 0U; i < count; ++i) {
        std::uint8_t* p = out + 4U + (i * static_cast<std::size_t>(proto::kTouchContactBytes));
        bits::storeLe32(p + 0, contacts[i].pointerId);
        p[4] = contacts[i].eventType;
        p[5] = contacts[i].rotationDeg;
        bits::storeLe16(p + 6, contacts[i].normX);
        bits::storeLe16(p + 8, contacts[i].normY);
        bits::storeLe16(p + 10, contacts[i].pressure);
        bits::storeLe16(p + 12, contacts[i].contactRadius);
    }
    return need;
}

// ── 0x001E MSG_PEN (18 B) ───────────────────────────────────────────────────
struct PenEvent {
    std::uint8_t eventType = 0U;
    std::uint8_t toolAndButtons = 1U;
    std::uint16_t normX = 0U;
    std::uint16_t normY = 0U;
    std::uint16_t pressure = 0U;
    std::int16_t tiltXDeg = 0x7FFF;
    std::int16_t tiltYDeg = 0x7FFF;
    std::uint16_t rotationDeg = 0xFFFFU;
    std::uint32_t eventTimeUs = 0U;
};

inline std::array<std::uint8_t, proto::kPenPayloadBytes> encodePen(const PenEvent& ev) noexcept {
    std::array<std::uint8_t, proto::kPenPayloadBytes> out{};
    out[0] = ev.eventType;
    out[1] = ev.toolAndButtons;
    bits::storeLe16(out.data() + 2, ev.normX);
    bits::storeLe16(out.data() + 4, ev.normY);
    bits::storeLe16(out.data() + 6, ev.pressure);
    bits::storeLe16(out.data() + 8, bits::asUint16(ev.tiltXDeg));
    bits::storeLe16(out.data() + 10, bits::asUint16(ev.tiltYDeg));
    bits::storeLe16(out.data() + 12, ev.rotationDeg);
    bits::storeLe32(out.data() + 14, ev.eventTimeUs);
    return out;
}

// ── 0x001F MSG_CLIPBOARD (10 + 0..1400 B) ───────────────────────────────────
inline constexpr std::uint8_t kClipboardFlagRequestSync = 0x01U;
inline constexpr std::uint8_t kClipboardFlagAck = 0x02U;

struct ClipboardChunk {
    std::uint32_t transferId = 0U;
    std::uint16_t chunkIdx = 0U;
    std::uint16_t chunkTotal = 0U;
    std::uint8_t flags = 0U;
    std::uint8_t mimeType = 0U;
    const std::uint8_t* bytes = nullptr;
    std::size_t length = 0U;
};

inline std::size_t encodeClipboardChunk(const ClipboardChunk& chunk, std::uint8_t* out,
                                        std::size_t outCap) noexcept {
    if (out == nullptr || chunk.length > static_cast<std::size_t>(proto::kClipboardMaxChunkBytes) ||
        outCap < static_cast<std::size_t>(proto::kClipboardHeaderBytes) + chunk.length) {
        return 0U;
    }
    bits::storeBe32(out + 0, chunk.transferId);
    bits::storeBe16(out + 4, chunk.chunkIdx);
    bits::storeBe16(out + 6, chunk.chunkTotal);
    out[8] = chunk.flags;
    out[9] = chunk.mimeType;
    if (chunk.length > 0U && chunk.bytes != nullptr) {
        std::memcpy(out + 10, chunk.bytes, chunk.length);
    }
    return static_cast<std::size_t>(proto::kClipboardHeaderBytes) + chunk.length;
}

inline std::optional<ClipboardChunk> decodeClipboardChunk(const std::uint8_t* data,
                                                          std::size_t len) noexcept {
    if (data == nullptr || len < static_cast<std::size_t>(proto::kClipboardHeaderBytes)) {
        return std::nullopt;
    }
    const std::size_t bodyLen = len - static_cast<std::size_t>(proto::kClipboardHeaderBytes);
    if (bodyLen > static_cast<std::size_t>(proto::kClipboardMaxChunkBytes)) { return std::nullopt; }
    ClipboardChunk c{};
    c.transferId = bits::loadBe32(data + 0);
    c.chunkIdx = bits::loadBe16(data + 4);
    c.chunkTotal = bits::loadBe16(data + 6);
    c.flags = data[8];
    c.mimeType = data[9];
    c.bytes = bodyLen > 0U ? (data + 10) : nullptr;
    c.length = bodyLen;
    return c;
}

// ── 0x0020 MSG_SESSION_MODE (8 B) ───────────────────────────────────────────
enum class SessionModeWire : std::uint8_t {
    Desktop = 0U,
    Game = 1U,
};

enum class SessionModeReason : std::uint8_t {
    AutoApp = 0U,
    UserOverride = 1U,
    GameLaunched = 2U,
    GameExited = 3U,
};

inline constexpr std::uint16_t kSessionModeFlagCursorSeparate = 0x0001U;
inline constexpr std::uint16_t kSessionModeFlagHdrActive = 0x0002U;

struct SessionModeMessage {
    SessionModeWire mode = SessionModeWire::Game;
    SessionModeReason reason = SessionModeReason::AutoApp;
    std::uint16_t flags = 0U;
    std::uint32_t screenEpoch = 0U;
};

inline std::array<std::uint8_t, proto::kSessionModePayloadBytes>
encodeSessionMode(const SessionModeMessage& msg) noexcept {
    std::array<std::uint8_t, proto::kSessionModePayloadBytes> out{};
    out[0] = static_cast<std::uint8_t>(msg.mode);
    out[1] = static_cast<std::uint8_t>(msg.reason);
    bits::storeBe16(out.data() + 2, msg.flags);
    bits::storeBe32(out.data() + 4, msg.screenEpoch);
    return out;
}

inline std::optional<SessionModeMessage> decodeSessionMode(const std::uint8_t* data,
                                                           std::size_t len) noexcept {
    if (data == nullptr || len < static_cast<std::size_t>(proto::kSessionModePayloadBytes)) {
        return std::nullopt;
    }
    if (data[0] > 1U || data[1] > 3U) { return std::nullopt; }
    SessionModeMessage msg{};
    msg.mode = data[0] == 1U ? SessionModeWire::Game : SessionModeWire::Desktop;
    msg.reason = static_cast<SessionModeReason>(data[1]);
    msg.flags = bits::loadBe16(data + 2);
    msg.screenEpoch = bits::loadBe32(data + 4);
    return msg;
}

} // namespace dish::proto7
