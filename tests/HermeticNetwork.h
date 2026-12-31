// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// What becomes of a packet a test sends, by its address alone. HermeticNetwork.cpp holds every call
// that names an address to it.

#pragma once

#include <cstdint>

struct sockaddr;

namespace dish::test {

enum class Reach : std::uint8_t {
    OwnListener,  // loopback, on a port Windows hands out for port 0: it goes through
    NeverAnswers, // a documentation address (RFC 5737): it is swallowed
    OffLimits,    // anybody else: it ends the run
};

// Null on a connected socket, whose connect was already judged.
Reach reachOf(const sockaddr* to);

} // namespace dish::test
