// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The RTSP handshake over real sockets. The messages themselves are
// core/moonlight/MoonlightRtsp's (test_moonlight_rtsp.cpp).

#include "Network/MoonlightRtspClient.h"

#include "ProxyInForce.h"

#include <catch2/catch_test_macros.hpp>

using dish::net::MoonlightRtspClient;

TEST_CASE("rtsp client: a host in the house is dialled without a proxy",
          "[moonlight][rtsp][proxy]") {
    dish::test::ProxyInForce proxy;
    MoonlightRtspClient client("192.0.2.1", 48010, 100);
    CHECK_FALSE(client.handshake(1920, 1080, 60).has_value());
    CHECK_FALSE(proxy.wasAsked());
}
