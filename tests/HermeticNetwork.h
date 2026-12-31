// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// What becomes of a packet a test sends, by its address alone, and of a library a test executable
// imports, by its name. HermeticNetwork.cpp holds every call and every import to it.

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

enum class Library : std::uint8_t {
    Watched,  // each call into it is judged
    Harmless, // no host is reached through it
    Unjudged, // nobody has said which of the two: it ends the run before the first test
};
Library judgementOf(const char* library);

// What the last refusal said, which it also wrote to stderr.
const wchar_t* lastRefusal();

} // namespace dish::test
