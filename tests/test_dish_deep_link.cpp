// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Allowlist deep-link parser and formatter tests (N-12). Verifies every
// allowed route, percent decoding, prefill-only custom-connection parsing,
// and strict rejection of malformed, traversal, control-char, or unknown URIs.

#include "core/net/DishDeepLink.h"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using dish::net::DeepLinkTarget;
using dish::net::DishDeepLink;
using dish::net::findDeepLinkArg;
using dish::net::formatDishDeepLink;
using dish::net::hasBackgroundArg;
using dish::net::parseDishDeepLink;

TEST_CASE("dish deep link: parses all canonical navigation routes", "[deeplink]") {
    const auto checkSimple = [](std::string_view uri, DeepLinkTarget expected) {
        const auto parsed = parseDishDeepLink(uri);
        REQUIRE(parsed.has_value());
        CHECK(parsed->target == expected);
    };

    checkSimple("dish://home", DeepLinkTarget::Home);
    checkSimple("DISH://HOME/", DeepLinkTarget::Home);
    checkSimple("dish://controllers", DeepLinkTarget::Controllers);
    checkSimple("dish://connections", DeepLinkTarget::Connections);
    checkSimple("dish://settings", DeepLinkTarget::Settings);
    checkSimple("dish://diagnostics", DeepLinkTarget::Diagnostics);
    checkSimple("dish://setup", DeepLinkTarget::Setup);
    checkSimple("dish://scan", DeepLinkTarget::Scan);
}

TEST_CASE("dish deep link: parses controller and pc detail routes with percent-decoding",
          "[deeplink]") {
    const auto ctrl = parseDishDeepLink("dish://controller/usb%3A054c%3A0ce6");
    REQUIRE(ctrl.has_value());
    CHECK(ctrl->target == DeepLinkTarget::ControllerDetail);
    CHECK(ctrl->id == "usb:054c:0ce6");

    const auto ctrlPlural = parseDishDeepLink("dish://controllers/usb%3A054c%3A0ce6");
    REQUIRE(ctrlPlural.has_value());
    CHECK(ctrlPlural->target == DeepLinkTarget::ControllerDetail);
    CHECK(ctrlPlural->id == "usb:054c:0ce6");

    const auto binding = parseDishDeepLink("dish://binding/usb%3A054c%3A0ce6");
    REQUIRE(binding.has_value());
    CHECK(binding->target == DeepLinkTarget::BindingDetail);
    CHECK(binding->id == "usb:054c:0ce6");

    const auto bindingPlural = parseDishDeepLink("dish://bindings/usb%3A054c%3A0ce6");
    REQUIRE(bindingPlural.has_value());
    CHECK(bindingPlural->target == DeepLinkTarget::BindingDetail);
    CHECK(bindingPlural->id == "usb:054c:0ce6");

    const auto pc = parseDishDeepLink("dish://pc/living%20room-1");
    REQUIRE(pc.has_value());
    CHECK(pc->target == DeepLinkTarget::PcDetail);
    CHECK(pc->id == "living room-1");

    const auto connPlural = parseDishDeepLink("dish://connections/living%20room-1");
    REQUIRE(connPlural.has_value());
    CHECK(connPlural->target == DeepLinkTarget::PcDetail);
    CHECK(connPlural->id == "living room-1");

    const auto setupSeeded = parseDishDeepLink("dish://setup?slot=pad-1");
    REQUIRE(setupSeeded.has_value());
    CHECK(setupSeeded->target == DeepLinkTarget::Setup);
    CHECK(setupSeeded->id == "pad-1");
}

TEST_CASE("dish deep link: custom-connection parses prefill fields safely", "[deeplink]") {
    const auto sat =
        parseDishDeepLink("dish://custom-connection?transport=satellite&address=192.168.1.50:9876"
                          "&name=Desk%20PC");
    REQUIRE(sat.has_value());
    CHECK(sat->target == DeepLinkTarget::CustomConnection);
    CHECK(sat->transport == "satellite");
    CHECK(sat->address == "192.168.1.50:9876");
    CHECK(sat->name == "Desk PC");

    const auto moon =
        parseDishDeepLink("dish://custom-connection?transport=moonlight&host=10.0.0.5&port=47989"
                          "&name=TV+Rig");
    REQUIRE(moon.has_value());
    CHECK(moon->target == DeepLinkTarget::CustomConnection);
    CHECK(moon->transport == "moonlight");
    CHECK(moon->address == "10.0.0.5:47989");
    CHECK(moon->name == "TV Rig");

    const auto protoAlias =
        parseDishDeepLink("dish://custom-connection?protocol=moonlight&host=10.0.0.9&name=Den");
    REQUIRE(protoAlias.has_value());
    CHECK(protoAlias->target == DeepLinkTarget::CustomConnection);
    CHECK(protoAlias->transport == "moonlight");
    CHECK(protoAlias->address == "10.0.0.9");
    CHECK(protoAlias->name == "Den");

    // Unknown transport falls back to satellite.
    const auto unknownTransport =
        parseDishDeepLink("dish://custom-connection?transport=ssh&address=10.0.0.1");
    REQUIRE(unknownTransport.has_value());
    CHECK(unknownTransport->transport == "satellite");
    CHECK(unknownTransport->udpPort == 0);

    // Optional Satellite UDP streaming port via `udp` or `udpport`.
    const auto satUdp = parseDishDeepLink(
        "dish://custom-connection?transport=satellite&address=100.64.0.10:9444&name=Tailscale%20PC"
        "&udp=9900");
    REQUIRE(satUdp.has_value());
    CHECK(satUdp->transport == "satellite");
    CHECK(satUdp->address == "100.64.0.10:9444");
    CHECK(satUdp->name == "Tailscale PC");
    CHECK(satUdp->udpPort == 9900);

    const auto satUdpAlias =
        parseDishDeepLink("dish://custom-connection?host=desk-pc.ts.net&port=9445&udpport=9901");
    REQUIRE(satUdpAlias.has_value());
    CHECK(satUdpAlias->transport == "satellite");
    CHECK(satUdpAlias->address == "desk-pc.ts.net:9445");
    CHECK(satUdpAlias->udpPort == 9901);

    // Out-of-range or malformed udp params are ignored (0 = default 9876).
    const auto udpZero = parseDishDeepLink("dish://custom-connection?address=10.0.0.1&udp=0");
    REQUIRE(udpZero.has_value());
    CHECK(udpZero->udpPort == 0);
    const auto udpHigh = parseDishDeepLink("dish://custom-connection?address=10.0.0.1&udp=65536");
    REQUIRE(udpHigh.has_value());
    CHECK(udpHigh->udpPort == 0);
    const auto udpAlpha = parseDishDeepLink("dish://custom-connection?address=10.0.0.1&udp=abc");
    REQUIRE(udpAlpha.has_value());
    CHECK(udpAlpha->udpPort == 0);

    // UDP port is omitted for Moonlight regardless of parameter order.
    const auto moonWithUdp =
        parseDishDeepLink("dish://custom-connection?udp=9900&transport=moonlight&address=10.0.0.5");
    REQUIRE(moonWithUdp.has_value());
    CHECK(moonWithUdp->transport == "moonlight");
    CHECK(moonWithUdp->udpPort == 0);

    // `port=` combines with `address=` (unless `address=` already carries an explicit port),
    // brackets bare IPv6 hosts, preserves bracketed IPv6 hosts, and ignores out-of-range ports.
    const auto addrWithPort = parseDishDeepLink(
        "dish://custom-connection?transport=satellite&address=100.80.1.2&port=9444");
    REQUIRE(addrWithPort.has_value());
    CHECK(addrWithPort->address == "100.80.1.2:9444");

    const auto addrAlreadyHasPort = parseDishDeepLink(
        "dish://custom-connection?transport=satellite&address=100.80.1.2:9445&port=9444");
    REQUIRE(addrAlreadyHasPort.has_value());
    CHECK(addrAlreadyHasPort->address == "100.80.1.2:9445");

    const auto bracketedIpv6WithPort = parseDishDeepLink(
        "dish://custom-connection?transport=moonlight&host=%5Bfe80%3A%3A1%5D&port=47989");
    REQUIRE(bracketedIpv6WithPort.has_value());
    CHECK(bracketedIpv6WithPort->address == "[fe80::1]:47989");

    const auto bareIpv6WithPort = parseDishDeepLink(
        "dish://custom-connection?transport=moonlight&host=fe80%3A%3A1&port=47989");
    REQUIRE(bareIpv6WithPort.has_value());
    CHECK(bareIpv6WithPort->address == "[fe80::1]:47989");

    const auto portZero = parseDishDeepLink("dish://custom-connection?host=10.0.0.5&port=0");
    REQUIRE(portZero.has_value());
    CHECK(portZero->address == "10.0.0.5");

    const auto portTooHigh = parseDishDeepLink("dish://custom-connection?host=10.0.0.5&port=65536");
    REQUIRE(portTooHigh.has_value());
    CHECK(portTooHigh->address == "10.0.0.5");
}

TEST_CASE("dish deep link: rejects non-allowlisted, mutating, traversal, and malformed URIs",
          "[deeplink]") {
    CHECK_FALSE(parseDishDeepLink("").has_value());
    CHECK_FALSE(parseDishDeepLink("https://dish.tinkernorth.com").has_value());
    CHECK_FALSE(parseDishDeepLink("dish://").has_value());
    CHECK_FALSE(parseDishDeepLink("dish://unknown").has_value());
    CHECK_FALSE(parseDishDeepLink("dish://unbind/pad-1").has_value());
    CHECK_FALSE(parseDishDeepLink("dish://forget/pc-1").has_value());
    CHECK_FALSE(parseDishDeepLink("dish://pair/pc-1").has_value());
    CHECK_FALSE(parseDishDeepLink("dish://connect/pc-1").has_value());
    CHECK_FALSE(parseDishDeepLink("dish://controller/").has_value());
    CHECK_FALSE(parseDishDeepLink("dish://controller/..").has_value());
    CHECK_FALSE(parseDishDeepLink("dish://binding/").has_value());
    CHECK_FALSE(parseDishDeepLink("dish://binding/..").has_value());
    CHECK_FALSE(parseDishDeepLink("dish://binding/a%2Fb").has_value());
    CHECK_FALSE(parseDishDeepLink("dish://binding/id/extra").has_value());
    CHECK_FALSE(parseDishDeepLink("dish://pc/a%2Fb").has_value());
    CHECK_FALSE(parseDishDeepLink("dish://pc/a%00b").has_value());
    CHECK_FALSE(parseDishDeepLink("dish://pc/bad%ZZ").has_value());
    CHECK_FALSE(parseDishDeepLink("dish://home/extra").has_value());
    CHECK_FALSE(parseDishDeepLink("dish://pc/id/extra").has_value());
    CHECK_FALSE(parseDishDeepLink("dish://home\nmalicious").has_value());

    const std::string huge = "dish://pc/" + std::string(3000U, 'a');
    CHECK_FALSE(parseDishDeepLink(huge).has_value());
}

TEST_CASE("dish deep link: formatDishDeepLink round-trips through parseDishDeepLink",
          "[deeplink]") {
    DishDeepLink pcLink;
    pcLink.target = DeepLinkTarget::PcDetail;
    pcLink.id = "pc:abc 123";
    const std::string formatted = formatDishDeepLink(pcLink);
    CHECK(formatted == "dish://pc/pc%3Aabc%20123");
    const auto reparsed = parseDishDeepLink(formatted);
    REQUIRE(reparsed.has_value());
    CHECK(*reparsed == pcLink);

    DishDeepLink bindingLink;
    bindingLink.target = DeepLinkTarget::BindingDetail;
    bindingLink.id = "usb:054c:0ce6";
    const std::string bindingFormatted = formatDishDeepLink(bindingLink);
    CHECK(bindingFormatted == "dish://binding/usb%3A054c%3A0ce6");
    const auto bindingReparsed = parseDishDeepLink(bindingFormatted);
    REQUIRE(bindingReparsed.has_value());
    CHECK(*bindingReparsed == bindingLink);

    DishDeepLink scan;
    scan.target = DeepLinkTarget::Scan;
    CHECK(formatDishDeepLink(scan) == "dish://scan");

    DishDeepLink customSat;
    customSat.target = DeepLinkTarget::CustomConnection;
    customSat.transport = "satellite";
    customSat.address = "100.64.0.10:9444";
    customSat.name = "Tailscale PC";
    customSat.udpPort = 9900;
    const std::string customFormatted = formatDishDeepLink(customSat);
    CHECK(customFormatted.find("&udp=9900") != std::string::npos);
    const auto customReparsed = parseDishDeepLink(customFormatted);
    REQUIRE(customReparsed.has_value());
    CHECK(*customReparsed == customSat);
}

TEST_CASE("dish deep link: CLI argument helpers locate deep links and --background", "[deeplink]") {
    const std::vector<std::string> args{"dish.exe", "--background", "dish://diagnostics"};
    CHECK(hasBackgroundArg(args));
    const auto found = findDeepLinkArg(args);
    REQUIRE(found.has_value());
    CHECK(*found == "dish://diagnostics");

    const std::vector<std::string> plain{"dish.exe", "--unknown"};
    CHECK_FALSE(hasBackgroundArg(plain));
    CHECK_FALSE(findDeepLinkArg(plain).has_value());
}
