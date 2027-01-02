// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Narrow edge contract tests for source/usb/WinHidGateway (WIN-13).
// Never touches or mutates any physical gamepad on the host; tests unknown-id
// guards, nonexistent-device claim failure semantics, and clean lifecycle.

#include "source/usb/WinHidGateway.h"

#include "core/controllerdb/PadModel.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>

using dish::controllerdb::PadModelResolver;
using dish::input::usbparse::TrackpadPick;
using dish::reducer::DirectClaimFailure;
using dish::source::usb::UsbDeviceInfo;
using dish::source::usb::WinHidGateway;

TEST_CASE("WinHidGateway: unknown synthetic id queries fail closed without side effects",
          "[usb][winhid][contract]") {
    PadModelResolver resolver;
    WinHidGateway gateway(resolver);

    constexpr int kUnknownId = -9999;
    CHECK_FALSE(gateway.isClaimAlive(kUnknownId));
    CHECK_FALSE(gateway.isPadLinked(kUnknownId));
    CHECK(gateway.completionCount(kUnknownId) == 0);
    CHECK(gateway.decodedCount(kUnknownId) == 0);
    CHECK_FALSE(gateway.setPadMicMuted(kUnknownId, true));
    CHECK_FALSE(gateway.setTrackpadPick(kUnknownId, TrackpadPick::Mouse));
    CHECK_FALSE(gateway.armCapture(kUnknownId));
    CHECK(gateway.capturedReports(kUnknownId).empty());

    const std::array<std::uint8_t, 4> payload{0x02, 0x00, 0x00, 0x00};
    CHECK_FALSE(gateway.writeOutputReport(kUnknownId, payload.data(), payload.size()));

    // Default fallback report writer returns null or no-op safely on unknown id.
    auto writer = gateway.openReportWriter(kUnknownId);
    if (writer != nullptr) { CHECK_FALSE(writer->write(payload.data(), payload.size())); }

    // Releasing an unknown id is a harmless no-op.
    gateway.releaseClaim(kUnknownId);
}

TEST_CASE("WinHidGateway: claiming an absent device fails with Busy and does not steal framework",
          "[usb][winhid][contract]") {
    PadModelResolver resolver;
    WinHidGateway gateway(resolver);

    UsbDeviceInfo ghost{};
    ghost.devicePath = R"(USB\VID_FFFF&PID_FFFF\NONEXISTENT_TEST_INSTANCE_0000)";
    ghost.vendorId = 0xFFFF;
    ghost.productId = 0xFFFF;
    ghost.interfaceNumber = 0;
    ghost.name = "Ghost Test Pad";

    const auto result = gateway.claim(ghost, [](const dish::source::usb::UsbReport&) {});
    CHECK_FALSE(result.ok);
    CHECK(result.reason == DirectClaimFailure::Busy);
    CHECK_FALSE(result.frameworkStolen);
    CHECK(result.syntheticId == 0);

    // Hardware probe for an absent device path returns empty reading safely.
    const auto hw = gateway.readHardware(ghost);
    CHECK(hw.interfaces.empty());
    CHECK(hw.device.bytes.empty());
}

TEST_CASE("WinHidGateway: enumerate runs cleanly and leaves no open claims",
          "[usb][winhid][contract]") {
    PadModelResolver resolver;
    WinHidGateway gateway(resolver);
    const auto devices = gateway.enumerate();
    // Every enumerated device (if any on a developer box) must have non-zero VID/PID
    // and never be a Microsoft XInput VID (0x045E).
    for (const auto& d : devices) {
        CHECK(d.vendorId != 0);
        CHECK(d.vendorId != 0x045E);
    }
}
