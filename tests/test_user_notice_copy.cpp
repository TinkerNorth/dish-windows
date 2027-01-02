// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Verifies the UI localization edge (UserNoticeCopy, DesktopShellCopy, and
// AppSettingsMaps) covers every UserNoticeKind, tray/taskbar copy surface,
// and built-in handheld controller display name cleanly across locales.

#include "InstalledCatalog.h"
#include "Models/Models.h"
#include "UI/DesktopShellCopy.h"
#include "core/model/UserNotice.h"
#include "qml/AppSettingsMaps.h"
#include "qml/UserNoticeCopy.h"

#include <catch2/catch_test_macros.hpp>

#include <QString>

using dish::models::BuiltInPadKind;
using dish::models::ControllerSlot;
using dish::models::UserNotice;
using dish::models::UserNoticeKind;
using dish::qml::formatUserNotice;
using dish::qml::slotDisplayName;

TEST_CASE("UserNoticeCopy formats every UserNoticeKind non-empty with expected substitutions",
          "[i18n][notices]") {
    CHECK(formatUserNotice({UserNoticeKind::None}).isEmpty());
    CHECK(formatUserNotice({UserNoticeKind::RawDetail, "custom text"}) ==
          QStringLiteral("custom text"));

    const UserNoticeKind simpleKinds[] = {
        UserNoticeKind::ServerUnreachable,
        UserNoticeKind::PcUnreachable,
        UserNoticeKind::SatelliteNotListening,
        UserNoticeKind::SatelliteTimedOut,
        UserNoticeKind::SatelliteTlsFailed,
        UserNoticeKind::SatelliteRePairNeeded,
        UserNoticeKind::ProtocolVersionMismatch,
        UserNoticeKind::ProtocolUpdateDish,
        UserNoticeKind::ProtocolUpdateSatellite,
        UserNoticeKind::SatelliteIdentityChanged,
        UserNoticeKind::WrongPin,
        UserNoticeKind::PairPending,
        UserNoticeKind::ReversePairingDeclined,
        UserNoticeKind::ReversePairingTimedOut,
        UserNoticeKind::InvalidSatelliteAddress,
        UserNoticeKind::InvalidUdpPort,
        UserNoticeKind::WireLinkFailed,
        UserNoticeKind::PcBusy,
        UserNoticeKind::InvalidMoonlightAddress,
        UserNoticeKind::SatelliteRejectedController,
        UserNoticeKind::InstallIdentityRenewed,
        UserNoticeKind::InstallIdentityResetIncomplete,
    };
    for (const UserNoticeKind kind : simpleKinds) {
        CAPTURE(static_cast<int>(kind));
        CHECK_FALSE(formatUserNotice({kind}).isEmpty());
    }

    CHECK(formatUserNotice({UserNoticeKind::ReversePairingRateLimited, {}, 12}).contains("12"));
    CHECK_FALSE(formatUserNotice({UserNoticeKind::ReversePairingRateLimited, {}, 0}).isEmpty());
    CHECK(formatUserNotice({UserNoticeKind::PinBurnedRateLimited, {}, 30}).contains("30"));
    CHECK_FALSE(formatUserNotice({UserNoticeKind::PinBurnedRateLimited, {}, 0}).isEmpty());
    CHECK(formatUserNotice({UserNoticeKind::NonLocalAddress, "8.8.8.8"}).contains("8.8.8.8"));
    CHECK(formatUserNotice({UserNoticeKind::Ipv6NotSupported, "fe80::1"}).contains("fe80::1"));
    CHECK(formatUserNotice({UserNoticeKind::Ipv6OnlyHost, "pc.local"}).contains("pc.local"));
    CHECK(formatUserNotice({UserNoticeKind::HostResolveFailed, "pc.local"}).contains("pc.local"));
    CHECK(formatUserNotice({UserNoticeKind::DisconnectedOnHost, "Desk PC"}).contains("Desk PC"));
    const QString mlUnreach =
        formatUserNotice({UserNoticeKind::MoonlightHostUnreachable, "10.0.0.9", 47989});
    CHECK(mlUnreach.contains("10.0.0.9"));
    CHECK(mlUnreach.contains("47989"));

    for (const UserNoticeKind usbKind :
         {UserNoticeKind::UsbSwitchToDirectFailed, UserNoticeKind::UsbNeedsReplug,
          UserNoticeKind::UsbRolledBackToDirect, UserNoticeKind::UsbRestoreFailed}) {
        CHECK(formatUserNotice({usbKind, "DualSense"}).contains("DualSense"));
        CHECK(formatUserNotice({usbKind, ""}).contains("Controller"));
    }

    CHECK_FALSE(formatUserNotice({UserNoticeKind::ControllerDisconnectedUnbound, ""}).isEmpty());
    CHECK(formatUserNotice({UserNoticeKind::ControllerDisconnectedUnbound, "Desk PC"})
              .contains("Desk PC"));
}

TEST_CASE("slotDisplayName formats built-in handheld labels and preserves normal pad names",
          "[i18n][notices]") {
    ControllerSlot pad;
    pad.name = QStringLiteral("DualSense");
    CHECK(slotDisplayName(pad) == QStringLiteral("DualSense"));

    pad.hostBuiltIn = true;
    pad.builtInKind = BuiltInPadKind::SteamDeck;
    CHECK(slotDisplayName(pad) == QStringLiteral("This Steam Deck's controls"));

    pad.builtInKind = BuiltInPadKind::Handheld;
    CHECK(slotDisplayName(pad) == QStringLiteral("This handheld's controls"));
    CHECK(slotDisplayName(QStringLiteral("Steam Virtual Gamepad"), BuiltInPadKind::SteamDeck) ==
          QStringLiteral("This Steam Deck's controls"));
    CHECK(slotDisplayName(QStringLiteral("Xbox 360 Controller"), BuiltInPadKind::Handheld) ==
          QStringLiteral("This handheld's controls"));
    CHECK(slotDisplayName(QStringLiteral("DualSense"), BuiltInPadKind::None) ==
          QStringLiteral("DualSense"));
}

TEST_CASE("DesktopShellCopy provides complete localized tray and taskbar copy", "[i18n][shell]") {
    const auto tray = dish::ui::DesktopShellCopy::trayCopy();
    CHECK_FALSE(tray.showDish.isEmpty());
    CHECK_FALSE(tray.stopStreaming.isEmpty());
    CHECK_FALSE(tray.stopSound.isEmpty());
    CHECK_FALSE(tray.muteMic.isEmpty());
    CHECK_FALSE(tray.unmuteMic.isEmpty());
    CHECK_FALSE(tray.scanningForPcs.isEmpty());
    CHECK_FALSE(tray.scanForPcs.isEmpty());
    CHECK_FALSE(tray.diagnostics.isEmpty());
    CHECK_FALSE(tray.settings.isEmpty());
    CHECK_FALSE(tray.quit.isEmpty());
    REQUIRE(tray.soundOnPc);
    CHECK(tray.soundOnPc(QStringLiteral("Desk")).contains("Desk"));

    const auto taskbar = dish::ui::DesktopShellCopy::taskbarCopy();
    CHECK_FALSE(taskbar.pairedPcsCategory.isEmpty());
    CHECK_FALSE(taskbar.scanForPcsTask.isEmpty());
    CHECK_FALSE(taskbar.setupControllerTask.isEmpty());
    CHECK_FALSE(taskbar.diagnosticsTask.isEmpty());
    CHECK_FALSE(taskbar.settingsTask.isEmpty());
    REQUIRE(taskbar.streamingOverlayDescription);
    CHECK(taskbar.streamingOverlayDescription(2).contains("2"));
}

TEST_CASE("UserNoticeCopy and DesktopShellCopy translate under German catalog", "[i18n][notices]") {
    if (!dish::test::catalogsBuilt()) { SKIP("built without Qt LinguistTools"); }
    const dish::test::InstalledCatalog german(QStringLiteral("de_DE"));
    REQUIRE(german.loaded);
    CHECK(
        formatUserNotice({UserNoticeKind::WrongPin}) !=
        QStringLiteral("That PIN wasn't accepted. Check the code on the satellite and try again."));
    CHECK(formatUserNotice({UserNoticeKind::InstallIdentityRenewed}) !=
          QStringLiteral("This PC was set up as a new device so it won’t conflict with another PC. "
                         "Pair your PCs again."));
    CHECK(formatUserNotice({UserNoticeKind::InstallIdentityResetIncomplete}) !=
          QStringLiteral("Dish couldn’t finish resetting this PC’s device identity. Restart Dish "
                         "before pairing PCs."));
    CHECK(dish::ui::DesktopShellCopy::taskbarCopy().settingsTask != QStringLiteral("Settings"));
}
