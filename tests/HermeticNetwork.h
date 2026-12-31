// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// What becomes of a packet a test sends, by its address alone, and of a library a test executable
// imports, by its name; and what a test's own sockets asked for. HermeticNetwork.cpp holds every
// call and every import to it.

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

// Whether the code asked to hear every address of this PC when it last took `port`. The guard keeps
// each socket to loopback, so nothing a test could send would show it.
bool askedForEveryAddress(std::uint16_t port);

enum class Library : std::uint8_t {
    Watched,  // each call into it is judged
    Harmless, // no host is reached through it
    Unjudged, // nobody has said which of the two: it ends the run before the first test
};
Library judgementOf(const char* library);

// What the last refusal said, which it also wrote to stderr.
const wchar_t* lastRefusal();

} // namespace dish::test
