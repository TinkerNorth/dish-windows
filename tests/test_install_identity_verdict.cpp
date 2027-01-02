// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Exhaustive pure-core table tests for InstallIdentityVerdict (X-1 / WIN-10).
// Compiled into BOTH DishCoreTests (zero Qt) and DishTests.

#include "core/reducer/InstallIdentityVerdict.h"

#include <catch2/catch_test_macros.hpp>

#include <string>

using dish::reducer::AnchorRead;
using dish::reducer::AnchorReadStatus;
using dish::reducer::computeInstallMachineMark;
using dish::reducer::InstallIdentitySnapshot;
using dish::reducer::InstallIdentityVerdict;
using dish::reducer::isValidAnchorToken;
using dish::reducer::isValidDeviceId;
using dish::reducer::isValidMoonlightUniqueId;
using dish::reducer::isValidSha256Hex;
using dish::reducer::normalizeMachineGuid;
using dish::reducer::resolveInstallIdentityVerdict;

namespace {

constexpr const char* kGuidA = "8f9a0c1e-51d2-4b6e-9a57-0d1f2e3a4b5c";
constexpr const char* kGuidB = "1b2c3d4e-6f70-4812-b3c4-d5e6f7089abc";
constexpr const char* kAnchorA = "0123456789abcdef0123456789abcdef";
constexpr const char* kAnchorB = "fedcba9876543210fedcba9876543210";

} // namespace

TEST_CASE("InstallIdentityVerdict: GUID normalization and hash determinism", "[identity][pure]") {
    CHECK(normalizeMachineGuid("  {8f9a0c1e-51d2-4b6e-9a57-0d1f2e3a4b5c}\r\n") ==
          "8F9A0C1E-51D2-4B6E-9A57-0D1F2E3A4B5C");
    CHECK(normalizeMachineGuid("8F9A0C1E-51D2-4B6E-9A57-0D1F2E3A4B5C") ==
          "8F9A0C1E-51D2-4B6E-9A57-0D1F2E3A4B5C");
    CHECK(normalizeMachineGuid("   ").empty());

    const std::string markLower = computeInstallMachineMark(kGuidA, kAnchorA);
    const std::string markBraced = computeInstallMachineMark(
        "{8F9A0C1E-51D2-4B6E-9A57-0D1F2E3A4B5C}", "0123456789ABCDEF0123456789ABCDEF");
    CHECK(isValidSha256Hex(markLower));
    CHECK(markLower == markBraced);
    CHECK(markLower.find("8f9a") == std::string::npos);
    CHECK(markLower != computeInstallMachineMark(kGuidB, kAnchorA));
    CHECK(markLower != computeInstallMachineMark(kGuidA, kAnchorB));
}

TEST_CASE("InstallIdentityVerdict: token and identifier validators", "[identity][pure]") {
    CHECK(isValidSha256Hex(std::string(64, 'a')));
    CHECK_FALSE(isValidSha256Hex(std::string(63, 'a')));
    CHECK_FALSE(isValidSha256Hex(std::string(64, 'g')));

    CHECK(isValidAnchorToken(kAnchorA));
    CHECK(isValidAnchorToken(std::string(64, 'F')));
    CHECK_FALSE(isValidAnchorToken(std::string(31, 'a')));
    CHECK_FALSE(isValidAnchorToken(std::string(65, 'a')));
    CHECK_FALSE(isValidAnchorToken("0123456789abcdef0123456789abcde!"));

    CHECK(isValidDeviceId("0123456789abcdef0123456789abcdef"));
    CHECK_FALSE(isValidDeviceId("short"));
    CHECK_FALSE(isValidDeviceId("zzzzzzzzzzzzzzzz"));

    CHECK(isValidMoonlightUniqueId("0123456789ABCDEF"));
    CHECK_FALSE(isValidMoonlightUniqueId("0123456789ABCDE"));
    CHECK_FALSE(isValidMoonlightUniqueId("0123456789ABCDEF0"));
}

TEST_CASE("InstallIdentityVerdict: Case 1 (first run) mints fresh identity", "[identity][pure]") {
    InstallIdentitySnapshot snap;
    snap.machineGuid = {AnchorReadStatus::Ok, kGuidA};
    snap.localAnchor = {AnchorReadStatus::Missing, {}};
    CHECK(resolveInstallIdentityVerdict(snap) == InstallIdentityVerdict::MintFresh);

    // Even if a leftover anchor file exists on disk with an empty registry, fresh install mints.
    snap.localAnchor = {AnchorReadStatus::Ok, kAnchorA};
    CHECK(resolveInstallIdentityVerdict(snap) == InstallIdentityVerdict::MintFresh);
}

TEST_CASE("InstallIdentityVerdict: Case 2 (same device & pre-anchor upgrade) preserves identity",
          "[identity][pure]") {
    const std::string mark = computeInstallMachineMark(kGuidA, kAnchorA);

    SECTION("normal same-device launch returns Keep") {
        InstallIdentitySnapshot snap;
        snap.recordedMark = mark;
        snap.machineGuid = {AnchorReadStatus::Ok, kGuidA};
        snap.localAnchor = {AnchorReadStatus::Ok, kAnchorA};
        snap.hasExistingDeviceId = true;
        CHECK(resolveInstallIdentityVerdict(snap) == InstallIdentityVerdict::Keep);
    }

    SECTION("case-insensitive hex match on recorded mark still returns Keep") {
        std::string upperMark = mark;
        for (char& c : upperMark) {
            if (c >= 'a' && c <= 'f') { c = static_cast<char>(c - 'a' + 'A'); }
        }
        InstallIdentitySnapshot snap;
        snap.recordedMark = upperMark;
        snap.machineGuid = {AnchorReadStatus::Ok, "{8F9A0C1E-51D2-4B6E-9A57-0D1F2E3A4B5C}"};
        snap.localAnchor = {AnchorReadStatus::Ok, kAnchorA};
        CHECK(resolveInstallIdentityVerdict(snap) == InstallIdentityVerdict::Keep);
    }

    SECTION("pre-anchor install with existing deviceId / moonlightId / secrets adopts in place") {
        for (const int which : {0, 1, 2}) {
            InstallIdentitySnapshot snap;
            snap.machineGuid = {AnchorReadStatus::Ok, kGuidA};
            snap.localAnchor = {AnchorReadStatus::Missing, {}};
            snap.hasExistingDeviceId = (which == 0);
            snap.hasExistingMoonlightId = (which == 1);
            snap.hasExistingSecrets = (which == 2);
            CHECK(resolveInstallIdentityVerdict(snap) == InstallIdentityVerdict::Adopt);
        }
    }
}

TEST_CASE("InstallIdentityVerdict: Case 3 (copied / cloned install) renews identity",
          "[identity][pure]") {
    const std::string markOnPcA = computeInstallMachineMark(kGuidA, kAnchorA);

    SECTION("roamed HKCU with missing local anchor on another PC") {
        InstallIdentitySnapshot snap;
        snap.recordedMark = markOnPcA;
        snap.machineGuid = {AnchorReadStatus::Ok, kGuidB};
        snap.localAnchor = {AnchorReadStatus::Missing, {}};
        CHECK(resolveInstallIdentityVerdict(snap) == InstallIdentityVerdict::Renew);
    }

    SECTION("roamed HKCU copied to another Windows user on the same PC (missing local anchor)") {
        InstallIdentitySnapshot snap;
        snap.recordedMark = markOnPcA;
        snap.machineGuid = {AnchorReadStatus::Ok, kGuidA};
        snap.localAnchor = {AnchorReadStatus::Missing, {}};
        CHECK(resolveInstallIdentityVerdict(snap) == InstallIdentityVerdict::Renew);
    }

    SECTION("full profile backup (HKCU + LocalAppData) copied onto another PC (different GUID)") {
        InstallIdentitySnapshot snap;
        snap.recordedMark = markOnPcA;
        snap.machineGuid = {AnchorReadStatus::Ok, kGuidB};
        snap.localAnchor = {AnchorReadStatus::Ok, kAnchorA};
        CHECK(resolveInstallIdentityVerdict(snap) == InstallIdentityVerdict::Renew);
    }

    SECTION("mismatched local anchor on same PC") {
        InstallIdentitySnapshot snap;
        snap.recordedMark = markOnPcA;
        snap.machineGuid = {AnchorReadStatus::Ok, kGuidA};
        snap.localAnchor = {AnchorReadStatus::Ok, kAnchorB};
        CHECK(resolveInstallIdentityVerdict(snap) == InstallIdentityVerdict::Renew);
    }
}

TEST_CASE("InstallIdentityVerdict: Case 4 (transient unreadable / corrupt) never wipes pairings",
          "[identity][pure][x15]") {
    const std::string markOnPcA = computeInstallMachineMark(kGuidA, kAnchorA);

    SECTION("unreadable settings store") {
        InstallIdentitySnapshot snap;
        snap.settingsUnreadable = true;
        snap.recordedMark = markOnPcA;
        snap.machineGuid = {AnchorReadStatus::Ok, kGuidB};
        snap.localAnchor = {AnchorReadStatus::Missing, {}};
        CHECK(resolveInstallIdentityVerdict(snap) == InstallIdentityVerdict::DeferUnreadable);
    }

    SECTION("missing, unreadable, or blank MachineGuid") {
        for (const AnchorRead guid : {AnchorRead{AnchorReadStatus::Missing, {}},
                                      AnchorRead{AnchorReadStatus::Unreadable, {}},
                                      AnchorRead{AnchorReadStatus::Ok, "   "}}) {
            InstallIdentitySnapshot snap;
            snap.recordedMark = markOnPcA;
            snap.machineGuid = guid;
            snap.localAnchor = {AnchorReadStatus::Missing, {}};
            CHECK(resolveInstallIdentityVerdict(snap) == InstallIdentityVerdict::DeferUnreadable);
        }
    }

    SECTION("unreadable or corrupt local anchor file") {
        for (const AnchorRead local : {AnchorRead{AnchorReadStatus::Unreadable, {}},
                                       AnchorRead{AnchorReadStatus::Ok, "not-hex-corrupt"}}) {
            InstallIdentitySnapshot snap;
            snap.recordedMark = markOnPcA;
            snap.machineGuid = {AnchorReadStatus::Ok, kGuidB};
            snap.localAnchor = local;
            CHECK(resolveInstallIdentityVerdict(snap) == InstallIdentityVerdict::DeferUnreadable);
        }
    }

    SECTION("corrupt non-SHA256 recorded mark in registry") {
        InstallIdentitySnapshot snap;
        snap.recordedMark = "corrupt-mark-value";
        snap.machineGuid = {AnchorReadStatus::Ok, kGuidA};
        snap.localAnchor = {AnchorReadStatus::Ok, kAnchorA};
        CHECK(resolveInstallIdentityVerdict(snap) == InstallIdentityVerdict::DeferUnreadable);
    }
}
