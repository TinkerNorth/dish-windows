// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/UserNoticeCopy.h"

namespace dish::qml {

QString UserNoticeCopy::format(const models::UserNotice& notice) {
    using K = models::UserNoticeKind;
    QString arg1 = QString::fromStdString(notice.arg1);
    const auto controllerName = [&arg1]() { return arg1.isEmpty() ? tr("Controller") : arg1; };

    switch (notice.kind) {
    case K::None:
        return {};
    case K::RawDetail:
        return arg1;
    case K::ServerUnreachable:
        return tr("Server unreachable");
    case K::PcUnreachable:
        return tr("PC unreachable. Check that it is powered on and on the same network.");
    case K::SatelliteNotListening:
        return tr("That machine is reachable, but no satellite is listening on it. "
                  "Start Satellite there, then try again.");
    case K::SatelliteTimedOut:
        return tr("The satellite stopped responding. It may have gone to sleep or left "
                  "the network.");
    case K::SatelliteTlsFailed:
        return tr("Could not set up a secure connection to the satellite.");
    case K::SatelliteRePairNeeded:
        return tr("This satellite no longer recognizes this device. Re-pair needed.");
    case K::ProtocolVersionMismatch:
        return tr("This app and the satellite speak different protocol versions.");
    case K::ProtocolUpdateDish:
        return tr("This satellite needs a newer version of Dish. Update the app and retry.");
    case K::ProtocolUpdateSatellite:
        return tr("This satellite is too old for this version of Dish. Update the satellite.");
    case K::SatelliteIdentityChanged:
        return tr("This satellite's security identity changed. If it was reinstalled, "
                  "forget it here and pair again.");
    case K::WrongPin:
        return tr("That PIN wasn't accepted. Check the code on the satellite and try again.");
    case K::PairPending:
        return tr("The satellite hasn't confirmed pairing yet. Try again in a moment.");
    case K::ReversePairingDeclined:
        return tr("The satellite declined this device. Pairing was not approved.");
    case K::ReversePairingTimedOut:
        return tr("Timed out waiting for approval on the satellite. Try again.");
    case K::ReversePairingRateLimited:
        if (notice.intArg > 0) {
            return tr("Too many pairing attempts. Wait %1 seconds, then try again.")
                .arg(notice.intArg);
        }
        return tr("Too many pairing attempts. Wait a moment, then try again.");
    case K::PinBurnedRateLimited:
        if (notice.intArg > 0) {
            return tr("Too many pairing attempts. Generate a fresh code on your PC and "
                      "try again in %1 seconds.")
                .arg(notice.intArg);
        }
        return tr("Too many pairing attempts. Generate a fresh code on your PC and "
                  "try again.");
    case K::NonLocalAddress:
        return tr("Refusing to connect to a non-local address (%1).").arg(arg1);
    case K::Ipv6NotSupported:
        return tr("Satellite can only be reached over IPv4, and this address (%1) is IPv6. "
                  "Scan again to find its IPv4 address.")
            .arg(arg1);
    case K::Ipv6OnlyHost:
        return tr("Satellite can only be reached over IPv4, and %1 only resolved to IPv6.")
            .arg(arg1);
    case K::HostResolveFailed:
        return tr("Could not find %1 on your network.").arg(arg1);
    case K::InvalidSatelliteAddress:
        return tr("Enter a valid address or hostname, such as 192.168.1.50.");
    case K::InvalidUdpPort:
        return tr("Enter a valid UDP port between 1 and 65535.");
    case K::WireLinkFailed:
        return tr("The satellite accepted, but the controller link would not open. Try again.");
    case K::PcBusy:
        return tr("PC is busy. Try again in a moment.");
    case K::DisconnectedOnHost:
        return tr("Disconnected on %1.").arg(arg1);
    case K::MoonlightHostUnreachable:
        return tr("Could not reach a Moonlight host at %1:%2. Check the address and try again.")
            .arg(arg1)
            .arg(notice.intArg);
    case K::InvalidMoonlightAddress:
        return tr("Enter a valid address or hostname, such as 192.168.1.20.");
    case K::SatelliteRejectedController:
        return tr("The satellite wouldn’t accept that controller. Binding undone.");
    case K::UsbSwitchToDirectFailed:
        return tr("Couldn’t switch %1 to Direct mode. Keeping it on Standard.")
            .arg(controllerName());
    case K::UsbNeedsReplug:
        return tr("%1 needs to be unplugged and reconnected.").arg(controllerName());
    case K::UsbRolledBackToDirect:
        return tr("%1 stayed on Direct mode.").arg(controllerName());
    case K::UsbRestoreFailed:
        return tr("Couldn’t return %1 to Standard mode.").arg(controllerName());
    case K::ControllerDisconnectedUnbound:
        return arg1.isEmpty() ? tr("Controller disconnected. Binding removed.")
                              : tr("Controller disconnected. Unbound from %1.").arg(arg1);
    case K::InstallIdentityRenewed:
        return tr("This PC was set up as a new device so it won’t conflict with another PC. "
                  "Pair your PCs again.");
    case K::InstallIdentityResetIncomplete:
        return tr("Dish couldn’t finish resetting this PC’s device identity. Restart Dish "
                  "before pairing PCs.");
    }
    return {};
}

QString UserNoticeCopy::slotDisplayName(const models::ControllerSlot& slot) {
    return slotDisplayName(slot.name, slot.builtInKind);
}

QString UserNoticeCopy::slotDisplayName(const QString& rawName,
                                        models::BuiltInPadKind builtInKind) {
    switch (builtInKind) {
    case models::BuiltInPadKind::SteamDeck:
        return tr("This Steam Deck's controls");
    case models::BuiltInPadKind::Handheld:
        return tr("This handheld's controls");
    case models::BuiltInPadKind::None:
        break;
    }
    return rawName;
}

} // namespace dish::qml
