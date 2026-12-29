// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/moonlight/MoonlightControl.h"

#include "core/Bits.h"

#include <cstring>

namespace dish::moonlight {

namespace {

// The four magic framing constants Moonlight stamps into every CONTROLLER_MULTI
// packet, verified byte-exact against Wolf's input-data fixture. header = the
// struct length marker (0x1A), mid = 0x14, and the tail pair 0x9C / 0x55.
constexpr std::uint16_t kMultiHeader = 0x001A;
constexpr std::uint16_t kMultiMid = 0x0014;
constexpr std::uint16_t kMultiTailA = 0x009C;
constexpr std::uint16_t kMultiTailB = 0x0055;

// Little-endian writers into a byte buffer at a fixed offset.
// Writes the standard INPUT_DATA wrapper into `out` and returns the offset past
// it. `bodyLen` is the number of payload bytes that FOLLOW the wrapper (the
// input-type-specific struct, NOT counting the 4-byte input-type field).
// Layout: [0x0206 LE][packet_len LE][input size BE][input type LE].
//   packet_len = 4 (input size) + 4 (input type) + bodyLen
//   input size = 4 (input type) + bodyLen   (BIG-endian, per the spec)
std::size_t writeInputHeader(std::uint8_t* out, std::uint32_t inputType,
                             std::size_t bodyLen) noexcept {
    const auto packetLen = static_cast<std::uint16_t>(8 + bodyLen);
    const auto inputSize = static_cast<std::uint32_t>(4 + bodyLen);
    bits::storeLe16(out + 0, kCtrlInputData);
    bits::storeLe16(out + 2, packetLen);
    bits::storeBe32(out + 4, inputSize);
    bits::storeLe32(out + 8, inputType);
    return 12;
}

// A bare control packet header: [type LE][len LE][body...]. `len` is the byte
// count of everything AFTER these first 4 bytes.
std::size_t writeControlHeader(std::uint8_t* out, std::uint16_t type,
                               std::size_t bodyLen) noexcept {
    bits::storeLe16(out + 0, type);
    bits::storeLe16(out + 2, static_cast<std::uint16_t>(bodyLen));
    return 4;
}

// float -> 4 little-endian bytes (the netfloat wire form).
void putFloatLe(std::uint8_t* p, float v) noexcept {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    bits::storeLe32(p, bits);
}

} // namespace

std::size_t encodeControllerMulti(const ControllerState& s, std::uint8_t* out) noexcept {
    // 26-byte struct body follows the 4-byte input-type field.
    std::size_t off = writeInputHeader(out, kInputControllerMulti, 26);
    bits::storeLe16(out + off, kMultiHeader);
    off += 2;
    bits::storeLe16(out + off, s.controllerNumber);
    off += 2;
    bits::storeLe16(out + off, s.activeGamepadMask);
    off += 2;
    bits::storeLe16(out + off, kMultiMid);
    off += 2;
    bits::storeLe16(out + off, s.buttonFlags);
    off += 2;
    out[off++] = s.leftTrigger;
    out[off++] = s.rightTrigger;
    bits::storeLe16(out + off, static_cast<std::uint16_t>(s.leftStickX));
    off += 2;
    bits::storeLe16(out + off, static_cast<std::uint16_t>(s.leftStickY));
    off += 2;
    bits::storeLe16(out + off, static_cast<std::uint16_t>(s.rightStickX));
    off += 2;
    bits::storeLe16(out + off, static_cast<std::uint16_t>(s.rightStickY));
    off += 2;
    bits::storeLe16(out + off, kMultiTailA);
    off += 2;
    bits::storeLe16(out + off, s.buttonFlags2);
    off += 2;
    bits::storeLe16(out + off, kMultiTailB);
    off += 2;
    return off; // == kControllerMultiBytes
}

std::vector<std::uint8_t> encodeControllerMulti(const ControllerState& s) {
    std::vector<std::uint8_t> out(kControllerMultiBytes);
    encodeControllerMulti(s, out.data());
    return out;
}

std::size_t encodeControllerArrival(std::uint8_t controllerNumber, std::uint8_t controllerType,
                                    std::uint8_t capabilities, std::uint32_t supportedButtons,
                                    std::uint8_t* out) noexcept {
    // body: ctrl#(1) + type(1) + cap(1) + reserved(1) + supportedButtons(4) = 8.
    std::size_t off = writeInputHeader(out, kInputControllerArrival, kControllerArrivalBody);
    out[off++] = controllerNumber;
    out[off++] = controllerType;
    out[off++] = capabilities;
    out[off++] = 0;
    bits::storeLe32(out + off, supportedButtons);
    return off + 4;
}

std::vector<std::uint8_t> encodeControllerArrival(std::uint8_t controllerNumber,
                                                  std::uint8_t controllerType,
                                                  std::uint8_t capabilities,
                                                  std::uint32_t supportedButtons) {
    std::vector<std::uint8_t> out(kControllerArrivalBytes);
    encodeControllerArrival(controllerNumber, controllerType, capabilities, supportedButtons,
                            out.data());
    return out;
}

std::size_t encodeControllerTouch(std::uint8_t controllerNumber, std::uint8_t eventType,
                                  std::uint32_t pointerId, float x, float y, float pressure,
                                  std::uint8_t* out) noexcept {
    // body: ctrl#(1) + eventType(1) + zero(2) + pointerId(4) + 3 netfloats(12) = 20.
    std::size_t off = writeInputHeader(out, kInputControllerTouch, 20);
    out[off++] = controllerNumber;
    out[off++] = eventType;
    out[off++] = 0;
    out[off++] = 0;
    bits::storeLe32(out + off, pointerId);
    off += 4;
    putFloatLe(out + off, x);
    off += 4;
    putFloatLe(out + off, y);
    off += 4;
    putFloatLe(out + off, pressure);
    return off + 4;
}

std::vector<std::uint8_t> encodeControllerTouch(std::uint8_t controllerNumber,
                                                std::uint8_t eventType, std::uint32_t pointerId,
                                                float x, float y, float pressure) {
    std::vector<std::uint8_t> out(kControllerTouchBytes);
    encodeControllerTouch(controllerNumber, eventType, pointerId, x, y, pressure, out.data());
    return out;
}

std::size_t encodeControllerMotion(std::uint8_t controllerNumber, std::uint8_t motionType, float x,
                                   float y, float z, std::uint8_t* out) noexcept {
    // body: ctrl#(1) + motionType(1) + zero(2) + 3 netfloats(12) = 16.
    std::size_t off = writeInputHeader(out, kInputControllerMotion, 16);
    out[off++] = controllerNumber;
    out[off++] = motionType;
    out[off++] = 0;
    out[off++] = 0;
    putFloatLe(out + off, x);
    off += 4;
    putFloatLe(out + off, y);
    off += 4;
    putFloatLe(out + off, z);
    return off + 4;
}

std::vector<std::uint8_t> encodeControllerMotion(std::uint8_t controllerNumber,
                                                 std::uint8_t motionType, float x, float y,
                                                 float z) {
    std::vector<std::uint8_t> out(kControllerMotionBytes);
    encodeControllerMotion(controllerNumber, motionType, x, y, z, out.data());
    return out;
}

std::size_t encodeControllerBattery(std::uint8_t controllerNumber, std::uint8_t batteryState,
                                    std::uint8_t percentage, std::uint8_t* out) noexcept {
    // body: ctrl#(1) + state(1) + percentage(1) + zero(1) = 4.
    std::size_t off = writeInputHeader(out, kInputControllerBattery, 4);
    out[off++] = controllerNumber;
    out[off++] = batteryState;
    out[off++] = percentage;
    out[off++] = 0;
    return off;
}

std::vector<std::uint8_t> encodeControllerBattery(std::uint8_t controllerNumber,
                                                  std::uint8_t batteryState,
                                                  std::uint8_t percentage) {
    std::vector<std::uint8_t> out(kControllerBatteryBytes);
    encodeControllerBattery(controllerNumber, batteryState, percentage, out.data());
    return out;
}

std::uint16_t usbHidToWin32Vk(std::uint16_t hidUsage) noexcept {
    // Letters A..Z (HID 0x04..0x1D -> VK 0x41..0x5A)
    if (hidUsage >= 0x04U && hidUsage <= 0x1DU) {
        return static_cast<std::uint16_t>(0x8000U | (0x41U + (hidUsage - 0x04U)));
    }
    // Digits 1..9 (HID 0x1E..0x26 -> VK 0x31..0x39), 0 (0x27 -> 0x30)
    if (hidUsage >= 0x1EU && hidUsage <= 0x26U) {
        return static_cast<std::uint16_t>(0x8000U | (0x31U + (hidUsage - 0x1EU)));
    }
    if (hidUsage == 0x27U) { return 0x8030U; }
    // Function keys F1..F12 (HID 0x3A..0x45 -> VK 0x70..0x7B)
    if (hidUsage >= 0x3AU && hidUsage <= 0x45U) {
        return static_cast<std::uint16_t>(0x8000U | (0x70U + (hidUsage - 0x3AU)));
    }
    switch (hidUsage) {
    case 0x28U:
        return 0x800DU; // Enter
    case 0x29U:
        return 0x801BU; // Escape
    case 0x2AU:
        return 0x8008U; // Backspace
    case 0x2BU:
        return 0x8009U; // Tab
    case 0x2CU:
        return 0x8020U; // Space
    case 0x2DU:
        return 0x80BDU; // Minus
    case 0x2EU:
        return 0x80BBU; // Equal
    case 0x2FU:
        return 0x80DBU; // Left Bracket
    case 0x30U:
        return 0x80DDU; // Right Bracket
    case 0x31U:
        return 0x80DCU; // Backslash
    case 0x33U:
        return 0x80BAU; // Semicolon
    case 0x34U:
        return 0x80DEU; // Quote
    case 0x35U:
        return 0x80C0U; // Grave
    case 0x36U:
        return 0x80BCU; // Comma
    case 0x37U:
        return 0x80BEU; // Period
    case 0x38U:
        return 0x80BFU; // Slash
    case 0x39U:
        return 0x8014U; // CapsLock
    case 0x46U:
        return 0x802CU; // PrintScreen
    case 0x47U:
        return 0x8091U; // ScrollLock
    case 0x48U:
        return 0x8013U; // Pause
    case 0x49U:
        return 0x802DU; // Insert
    case 0x4AU:
        return 0x8024U; // Home
    case 0x4BU:
        return 0x8021U; // PageUp
    case 0x4CU:
        return 0x802EU; // Delete
    case 0x4DU:
        return 0x8023U; // End
    case 0x4EU:
        return 0x8022U; // PageDown
    case 0x4FU:
        return 0x8027U; // Right
    case 0x50U:
        return 0x8025U; // Left
    case 0x51U:
        return 0x8028U; // Down
    case 0x52U:
        return 0x8026U; // Up
    case 0x53U:
        return 0x8090U; // NumLock
    case 0xE0U:
        return 0x80A2U; // LCtrl
    case 0xE1U:
        return 0x80A0U; // LShift
    case 0xE2U:
        return 0x80A4U; // LAlt
    case 0xE3U:
        return 0x805BU; // LWin
    case 0xE4U:
        return 0x80A3U; // RCtrl
    case 0xE5U:
        return 0x80A1U; // RShift
    case 0xE6U:
        return 0x80A5U; // RAlt
    case 0xE7U:
        return 0x805CU; // RWin
    default:
        return 0U;
    }
}

std::size_t encodeMouseMoveRel(std::int16_t dx, std::int16_t dy, std::uint8_t* out) noexcept {
    // body: dx(2 BE) + dy(2 BE) = 4.
    const std::size_t off = writeInputHeader(out, kInputMouseMoveRel, 4);
    bits::storeBe16(out + off, bits::asUint16(dx));
    bits::storeBe16(out + off + 2, bits::asUint16(dy));
    return off + 4;
}

std::vector<std::uint8_t> encodeMouseMoveRel(std::int16_t dx, std::int16_t dy) {
    std::vector<std::uint8_t> out(kMouseMoveRelBytes);
    encodeMouseMoveRel(dx, dy, out.data());
    return out;
}

std::size_t encodeMouseMoveAbs(std::int16_t x, std::int16_t y, std::int16_t refWidth,
                               std::int16_t refHeight, std::uint8_t* out) noexcept {
    // body: x(2 BE) + y(2 BE) + unused(2) + refWidth(2 BE) + refHeight(2 BE) = 10.
    const std::size_t off = writeInputHeader(out, kInputMouseMoveAbs, 10);
    bits::storeBe16(out + off + 0, bits::asUint16(x));
    bits::storeBe16(out + off + 2, bits::asUint16(y));
    bits::storeBe16(out + off + 4, 0U);
    bits::storeBe16(out + off + 6, bits::asUint16(refWidth));
    bits::storeBe16(out + off + 8, bits::asUint16(refHeight));
    return off + 10;
}

std::size_t encodeMouseButton(bool down, std::uint8_t button, std::uint8_t* out) noexcept {
    const std::size_t off =
        writeInputHeader(out, down ? kInputMouseButtonDown : kInputMouseButtonUp, 1);
    out[off] = button;
    return off + 1;
}

std::size_t encodeMouseScrollV(std::int16_t scrollAmount, std::uint8_t* out) noexcept {
    // body: amount(2 BE) + amount(2 BE) + zero(2) = 6.
    const std::size_t off = writeInputHeader(out, kInputMouseScrollV, 6);
    bits::storeBe16(out + off + 0, bits::asUint16(scrollAmount));
    bits::storeBe16(out + off + 2, bits::asUint16(scrollAmount));
    bits::storeBe16(out + off + 4, 0U);
    return off + 6;
}

std::size_t encodeMouseScrollH(std::int16_t scrollAmount, std::uint8_t* out) noexcept {
    // body: amount(2 BE) = 2.
    const std::size_t off = writeInputHeader(out, kInputMouseScrollH, 2);
    bits::storeBe16(out + off + 0, bits::asUint16(scrollAmount));
    return off + 2;
}

std::size_t encodeKeyboardEvent(bool down, std::uint16_t keyCode, std::uint8_t modifiers,
                                std::uint8_t flags, std::uint8_t* out) noexcept {
    // Sunshine NV_KEYBOARD_PACKET body: flags(1) + keyCode(2 LE) + modifiers(1) + zero(2) = 6 B
    // (total 12 B input header + 6 B body = 18 B).
    const std::size_t off = writeInputHeader(out, down ? kInputKeyboardDown : kInputKeyboardUp, 6);
    std::memset(out + off, 0, 6);
    out[off + 0] = flags;
    bits::storeLe16(out + off + 1, keyCode);
    out[off + 3] = modifiers;
    return off + 6;
}

std::size_t encodeUtf8Text(const std::uint8_t* utf8, std::size_t len, std::uint8_t* out) noexcept {
    if (utf8 == nullptr || len == 0U || len > kUtf8TextMaxBytes) { return 0U; }
    const std::size_t off = writeInputHeader(out, kInputUtf8Text, len);
    std::memcpy(out + off, utf8, len);
    return off + len;
}

std::size_t encodeTouchInput(const TouchInputEvent& ev, std::uint8_t* out) noexcept {
    // body: eventType(1) + zero(1) + rotation(2 LE) + pointerId(4 LE) + 5 floats(20) + zero(4)
    // = 32.
    const std::size_t off = writeInputHeader(out, kInputTouch, 32);
    std::memset(out + off, 0, 32);
    out[off + 0] = ev.eventType;
    bits::storeLe16(out + off + 2, ev.rotation);
    bits::storeLe32(out + off + 4, ev.pointerId);
    putFloatLe(out + off + 8, ev.x);
    putFloatLe(out + off + 12, ev.y);
    putFloatLe(out + off + 16, ev.pressureOrDistance);
    putFloatLe(out + off + 20, ev.contactAreaMajor);
    putFloatLe(out + off + 24, ev.contactAreaMinor);
    return off + 32;
}

std::size_t encodePenInput(const PenInputEvent& ev, std::uint8_t* out) noexcept {
    // body:
    // eventType(1)+toolType(1)+penButtons(1)+zero(1)+x/y/pressure/areaMaj/areaMin(20)+rotation(2)+tilt(1)+zero(1)
    // = 28.
    const std::size_t off = writeInputHeader(out, kInputPen, 28);
    std::memset(out + off, 0, 28);
    out[off + 0] = ev.eventType;
    out[off + 1] = ev.toolType;
    out[off + 2] = ev.penButtons;
    putFloatLe(out + off + 4, ev.x);
    putFloatLe(out + off + 8, ev.y);
    putFloatLe(out + off + 12, ev.pressureOrDistance);
    putFloatLe(out + off + 16, ev.contactAreaMajor);
    putFloatLe(out + off + 20, ev.contactAreaMinor);
    bits::storeLe16(out + off + 24, ev.rotation);
    out[off + 26] = ev.tilt;
    return off + 28;
}

std::size_t encodeInvalidateRefFrames(std::uint64_t firstFrame, std::uint64_t lastFrame,
                                      std::uint8_t* out) noexcept {
    // Sunshine 0x0301: header(4) + firstFrame(8 LE) + lastFrame(8 LE) + zero(4) = 24 B (len = 20).
    const std::size_t off = writeControlHeader(out, kCtrlInvalidateRefFrames, 20);
    bits::storeLe32(out + off + 0, static_cast<std::uint32_t>(firstFrame & 0xFFFFFFFFULL));
    bits::storeLe32(out + off + 4, static_cast<std::uint32_t>(firstFrame >> 32U));
    bits::storeLe32(out + off + 8, static_cast<std::uint32_t>(lastFrame & 0xFFFFFFFFULL));
    bits::storeLe32(out + off + 12, static_cast<std::uint32_t>(lastFrame >> 32U));
    bits::storeLe32(out + off + 16, 0U);
    return off + 20;
}

std::size_t encodeRequestIdrFrame(std::uint8_t* out) noexcept {
    // Sunshine 0x0302: header(4) + zero(8) = 12 B (len = 8).
    const std::size_t off = writeControlHeader(out, kCtrlRequestIdrFrame, 8);
    std::memset(out + off, 0, 8);
    return off + 8;
}

std::size_t encodeFrameFecStatus(const FrameFecStatus& status, std::uint8_t* out) noexcept {
    // Sunshine 0x5502: header(4) + 28 B body (21 B fields + 7 B reserved zero pad) = 32 B.
    const std::size_t off = writeControlHeader(out, kCtrlFrameFecStatus, 28);
    std::memset(out + off, 0, 28);
    bits::storeLe32(out + off + 0, status.frameIndex);
    bits::storeLe16(out + off + 4, status.highestReceivedSeq);
    bits::storeLe16(out + off + 6, status.nextContiguousSeq);
    bits::storeLe16(out + off + 8, status.missingPacketsBeforeHighest);
    bits::storeLe16(out + off + 10, status.totalDataPackets);
    bits::storeLe16(out + off + 12, status.totalParityPackets);
    bits::storeLe16(out + off + 14, status.receivedDataPackets);
    bits::storeLe16(out + off + 16, status.receivedParityPackets);
    out[off + 18] = status.fecPercentage;
    out[off + 19] = status.multiFecBlockIndex;
    out[off + 20] = status.multiFecBlockCount;
    return off + 28;
}

namespace {
// The keepalive in the form Wolf captured from a real client: a four-byte word of 4 and four zero
// bytes behind the header. control-specs.adoc draws it with no body; the captured bytes are the
// ones a host has been seen to accept, and the three Dish clients send the same twelve.
constexpr std::uint16_t kPeriodicPingBody = 8;
constexpr std::uint32_t kPeriodicPingWord = 4;
} // namespace

std::size_t encodePeriodicPing(std::uint8_t* out) noexcept {
    const std::size_t off = writeControlHeader(out, kCtrlPeriodicPing, kPeriodicPingBody);
    bits::storeLe32(out + off, kPeriodicPingWord);
    bits::storeLe32(out + off + 4, 0);
    return off + kPeriodicPingBody;
}

std::vector<std::uint8_t> encodePeriodicPing() {
    std::vector<std::uint8_t> out(kPeriodicPingBytes);
    encodePeriodicPing(out.data());
    return out;
}

std::size_t encodeRtpPingInto(std::string_view pingPayload, std::uint32_t seq, std::uint8_t* out,
                              std::size_t capacity) noexcept {
    if (out == nullptr) { return 0U; }
    // A host that handed out a payload matches the ping by it, so a payload of
    // an unexpected length is sent padded or cut to the 16 bytes the form has
    // room for rather than dropped for the legacy 4-byte ping, which that host
    // would answer by never learning our media address. Only an absent payload
    // means the legacy form.
    if (!pingPayload.empty()) {
        if (capacity < kRtpPingMaxBytes) { return 0U; }
        std::memset(out, 0, kRtpPingMaxBytes);
        std::memcpy(out, pingPayload.data(), std::min<std::size_t>(16U, pingPayload.size()));
        bits::storeLe32(out + 16U, seq);
        return kRtpPingMaxBytes;
    }
    if (capacity < 4U) { return 0U; }
    out[0U] = 'P';
    out[1U] = 'I';
    out[2U] = 'N';
    out[3U] = 'G';
    return 4U;
}

std::vector<std::uint8_t> encodeRtpPing(const std::string& pingPayload, std::uint32_t seq) {
    std::array<std::uint8_t, kRtpPingMaxBytes> scratch{};
    const std::size_t len = encodeRtpPingInto(pingPayload, seq, scratch.data(), scratch.size());
    return {scratch.begin(), scratch.begin() + static_cast<std::ptrdiff_t>(len)};
}

std::size_t encodeTermination(std::uint8_t* out) noexcept {
    // Wolf's ControlTerminatePacket carries a 4-byte reason (graceful).
    const std::size_t off = writeControlHeader(out, kCtrlTermination, 4);
    // 0x80030023 big-endian (the "graceful" reason).
    bits::storeBe32(out + off, 0x80030023u);
    return off + 4;
}

std::vector<std::uint8_t> encodeTermination() {
    std::vector<std::uint8_t> out(kTerminationBytes);
    encodeTermination(out.data());
    return out;
}

// ONE FUNCTION ON PURPOSE, despite its length. Every arm is the same three lines - check the body
// is long enough for this event's fixed layout, then read its fields at their documented offsets -
// and the case label already names it. Splitting it would put five one-use functions between a
// reader and the layout table they are checking against, which is the only thing anyone opens this
// for. A short body is treated as an unknown event rather than a torn frame: the caller already
// validated the GCM tag, so the length is authoritative and a short body means a version we do not
// model.
std::optional<ServerEvent> decodeServerEvent(const std::uint8_t* buf, std::size_t len) {
    if (buf == nullptr || len < 4) { return std::nullopt; }
    ServerEvent ev;
    ev.rawType = bits::loadLe16(buf);
    const std::uint16_t bodyLen = bits::loadLe16(buf + 2);
    const std::uint8_t* body = buf + 4;
    const std::size_t avail = len - 4;
    const std::size_t bl = bodyLen <= avail ? bodyLen : avail;

    switch (ev.rawType) {
    case kCtrlTermination:
    case kCtrlTerminationLegacy:
        ev.type = ServerEventType::Termination;
        break;
    case kCtrlRumbleData:
        // unused(4) + ctrl(2) + low(2) + high(2)
        if (bl >= 10) {
            ev.type = ServerEventType::Rumble;
            ev.rumble.controllerNumber = bits::loadLe16(body + 4);
            ev.rumble.lowFreq = bits::loadLe16(body + 6);
            ev.rumble.highFreq = bits::loadLe16(body + 8);
        }
        break;
    case kCtrlRumbleTriggers:
        // ctrl(2) + left(2) + right(2)
        if (bl >= 6) {
            ev.type = ServerEventType::RumbleTriggers;
            ev.triggers.controllerNumber = bits::loadLe16(body + 0);
            ev.triggers.left = bits::loadLe16(body + 2);
            ev.triggers.right = bits::loadLe16(body + 4);
        }
        break;
    case kCtrlMotionEvent:
        // ctrl(2) + rate(2) + type(1)
        if (bl >= 5) {
            ev.type = ServerEventType::MotionEvent;
            ev.motion.controllerNumber = bits::loadLe16(body + 0);
            ev.motion.reportRateHz = bits::loadLe16(body + 2);
            ev.motion.motionType = body[4];
        }
        break;
    case kCtrlRgbLed:
        // ctrl(2) + r(1) + g(1) + b(1)
        if (bl >= 5) {
            ev.type = ServerEventType::RgbLed;
            ev.led.controllerNumber = bits::loadLe16(body + 0);
            ev.led.r = body[2];
            ev.led.g = body[3];
            ev.led.b = body[4];
        }
        break;
    case kCtrlAdaptiveTriggers:
        // ctrl(2) + eventFlags(1) + left(11) + right(11) = 25 bytes (or 24 with 10B blocks)
        if (bl >= 25) {
            ev.type = ServerEventType::AdaptiveTriggers;
            ev.adaptiveTriggers.controllerNumber = bits::loadLe16(body + 0);
            ev.adaptiveTriggers.eventFlags = body[2];
            std::memcpy(ev.adaptiveTriggers.left.data(), body + 3, 11);
            std::memcpy(ev.adaptiveTriggers.right.data(), body + 14, 11);
        } else if (bl >= 23) {
            ev.type = ServerEventType::AdaptiveTriggers;
            ev.adaptiveTriggers.controllerNumber = bits::loadLe16(body + 0);
            ev.adaptiveTriggers.eventFlags = body[2];
            std::memcpy(ev.adaptiveTriggers.left.data(), body + 3, 10);
            std::memcpy(ev.adaptiveTriggers.right.data(), body + 13, 10);
        }
        break;
    case kCtrlPlayerLeds:
        // ctrl(2) + ledMask(1)
        if (bl >= 3) {
            ev.type = ServerEventType::PlayerLeds;
            ev.playerLeds.controllerNumber = bits::loadLe16(body + 0);
            ev.playerLeds.ledMask = body[2];
        }
        break;
    case kCtrlHdrMode:
        // enabled(1) + optional SS_HDR_METADATA(24 bytes: 12 x u16 LE)
        if (bl >= 1) {
            ev.type = ServerEventType::HdrMode;
            ev.hdrMode.enabled = (body[0] != 0U);
            if (bl >= 25) {
                ev.hdrMode.hasMetadata = true;
                for (std::size_t i = 0U; i < 6U; ++i) {
                    ev.hdrMode.metadata.displayPrimaries[i] = bits::loadLe16(body + 1U + (i * 2U));
                }
                ev.hdrMode.metadata.whitePointX = bits::loadLe16(body + 13U);
                ev.hdrMode.metadata.whitePointY = bits::loadLe16(body + 15U);
                ev.hdrMode.metadata.maxDisplayLuminance = bits::loadLe16(body + 17U);
                ev.hdrMode.metadata.minDisplayLuminance = bits::loadLe16(body + 19U);
                ev.hdrMode.metadata.maxContentLightLevel = bits::loadLe16(body + 21U);
                ev.hdrMode.metadata.maxFrameAverageLightLevel = bits::loadLe16(body + 23U);
            }
        }
        break;
    default:
        // Unknown or unhandled type: leave ServerEventType::Unknown.
        break;
    }
    return ev;
}

} // namespace dish::moonlight
