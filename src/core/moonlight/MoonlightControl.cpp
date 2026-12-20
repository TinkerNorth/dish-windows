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

std::vector<std::uint8_t> encodeMouseMoveRel(std::int16_t dx, std::int16_t dy) {
    // body: dx(2 BE) + dy(2 BE) = 4.
    std::vector<std::uint8_t> out(12 + 4);
    std::size_t off = writeInputHeader(out.data(), kInputMouseMoveRel, 4);
    bits::storeBe16(out.data() + off, bits::asUint16(dx));
    bits::storeBe16(out.data() + off + 2, bits::asUint16(dy));
    return out;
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

std::vector<std::uint8_t> encodeRtpPing(const std::string& pingPayload, std::uint32_t seq) {
    // A host that handed out a payload matches the ping by it, so a payload of
    // an unexpected length is sent padded or cut to the 16 bytes the form has
    // room for rather than dropped for the legacy 4-byte ping, which that host
    // would answer by never learning our media address. Only an absent payload
    // means the legacy form.
    if (!pingPayload.empty()) {
        std::vector<std::uint8_t> out(20, 0);
        std::memcpy(out.data(), pingPayload.data(), std::min<std::size_t>(16, pingPayload.size()));
        bits::storeLe32(out.data() + 16, seq);
        return out;
    }
    return {'P', 'I', 'N', 'G'};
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
    default:
        // Unknown or unhandled type: leave ServerEventType::Unknown.
        break;
    }
    return ev;
}

} // namespace dish::moonlight
