// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Wake-on-LAN (AMD Magic Packet) MAC parser, 102-byte packet builder,
// directed-broadcast address calculator, and Wake-and-Play 90 s state constants
// (D-101, D-116). Zero locks, zero Qt, zero sockets.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace dish::net {

inline constexpr std::size_t kMacAddressBytes = 6U;
inline constexpr std::size_t kWolMagicPacketBytes = 102U;
inline constexpr std::uint16_t kWolPrimaryPort = 9U;
inline constexpr std::uint16_t kWolFallbackPort = 7U;
// D-116 canonical Wake-on-LAN timing contract (contracts/multiprotocol-and-latency.json).
inline constexpr int kWakePollTimeoutMs = 90'000;
inline constexpr int kWakePollIntervalMs = 1'000;
inline constexpr int kWakeStillWaitingAfterMs = 15'000;

using MacBytes = std::array<std::uint8_t, kMacAddressBytes>;
using WolMagicPacket = std::array<std::uint8_t, kWolMagicPacketBytes>;

// Parses a MAC address in colon ("AA:BB:CC:DD:EE:FF"), hyphen, or bare 12-hex
// format. Rejects all-zero and broadcast (FF:FF:FF:FF:FF:FF) addresses.
std::optional<MacBytes> parseMacAddress(std::string_view text) noexcept;

// Formats 6 MAC bytes as canonical uppercase colon-separated "AA:BB:CC:DD:EE:FF".
std::string formatMacAddress(const MacBytes& mac);

// Builds the standard 102-byte Wake-on-LAN Magic Packet:
//   6 x 0xFF followed by 16 repetitions of the 6-byte target MAC.
WolMagicPacket buildWolMagicPacket(const MacBytes& mac) noexcept;

// Computes a /24 directed broadcast literal (e.g. "192.168.1.42" -> "192.168.1.255")
// for reliable LAN routing alongside 255.255.255.255.
std::string directedBroadcastForIpv4(std::string_view ipv4);

} // namespace dish::net
