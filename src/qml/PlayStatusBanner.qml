// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PlayStatusBanner — D-96 transient, non-blocking top-center status capsule
// shown strictly for abnormal or in-flight conditions over live video. Draws
// zero chrome at rest when video is streaming cleanly.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Effects
import QtQuick.Layouts
import Dish.Chrome
import "kit" as Kit

Item {
    id: banner

    property string appName: ""
    property bool appStarting: false
    property bool hasFirstFrame: false
    property bool viewerStalled: false
    property bool cannotCapture: false
    property bool closingApp: false
    property bool appStillRunning: false
    property string stillRunningAppName: ""
    property bool soundFailedTransient: false
    property bool soundOffTransient: false
    property bool applyingSettings: false
    property bool switchingSettings: false
    property string reconfigureNotice: ""

    signal forceCloseRequested()
    signal dismissStillRunningRequested()

    // Strict D-96 7-level banner priority (contracts/play-overlay.json).
    readonly property string statusKey: {
        if (banner.appStarting || !banner.hasFirstFrame)
            return "starting";
        if (banner.viewerStalled)
            return "stoppedResponding";
        if (banner.cannotCapture)
            return "screenNotAvailable";
        if (banner.closingApp)
            return "closing";
        if (banner.switchingSettings)
            return "switchingSettings";
        if (banner.applyingSettings)
            return "applyingSettings";
        if (banner.appStillRunning)
            return "stillRunning";
        if (banner.soundFailedTransient)
            return "couldNotPlaySound";
        if (banner.soundOffTransient)
            return "soundOff";
        if (banner.reconfigureNotice.length > 0)
            return "reconfigureNotice";
        return "idle";
    }

    readonly property bool hasStatus: banner.statusKey !== "idle"
    readonly property bool isStillRunning: banner.statusKey === "stillRunning"

    readonly property string effectiveAppName: {
        if (banner.stillRunningAppName.length > 0)
            return banner.stillRunningAppName;
        if (banner.appName.length > 0)
            return banner.appName;
        return qsTr("App");
    }

    readonly property string statusText: {
        if (banner.statusKey === "starting")
            return qsTr("Starting…");
        if (banner.statusKey === "stoppedResponding")
            return qsTr("Stopped responding");
        if (banner.statusKey === "screenNotAvailable")
            return qsTr("Screen not available");
        if (banner.statusKey === "closing")
            return qsTr("Closing…");
        if (banner.statusKey === "switchingSettings")
            return qsTr("Switching…");
        if (banner.statusKey === "applyingSettings")
            return qsTr("Applying…");
        if (banner.statusKey === "stillRunning")
            return qsTr("%1 is still running.").arg(banner.effectiveAppName);
        if (banner.statusKey === "couldNotPlaySound")
            return qsTr("Couldn't play the sound");
        if (banner.statusKey === "soundOff")
            return qsTr("Sound off");
        if (banner.statusKey === "reconfigureNotice")
            return banner.reconfigureNotice;
        return "";
    }

    readonly property string statusMarkToken: {
        if (banner.statusKey === "starting"
                || banner.statusKey === "closing"
                || banner.statusKey === "applyingSettings"
                || banner.statusKey === "switchingSettings")
            return "connecting";
        if (banner.statusKey === "stoppedResponding"
                || banner.statusKey === "screenNotAvailable"
                || banner.statusKey === "stillRunning")
            return "warning";
        return "muted";
    }

    readonly property color statusTextColor: {
        if (banner.statusKey === "stoppedResponding"
                || banner.statusKey === "screenNotAvailable"
                || banner.statusKey === "stillRunning")
            return Theme.playPillWarning;
        if (banner.statusKey === "couldNotPlaySound" || banner.statusKey === "soundOff")
            return Theme.playPillMuted;
        return Theme.playPillText;
    }

    implicitWidth: capsule.implicitWidth
    implicitHeight: capsule.implicitHeight

    opacity: banner.hasStatus ? 1.0 : 0.0
    visible: opacity > 0.0
    // Non-blocking except when the inline Force close / dismiss controls are up.
    enabled: banner.isStillRunning

    Behavior on opacity {
        NumberAnimation {
            duration: Tokens.reducedMotion ? 0 : Tokens.durFast
            easing.type: Easing.OutCubic
        }
    }

    Accessible.role: Accessible.AlertMessage
    Accessible.name: banner.statusText

    Rectangle {
        id: capsule
        anchors.centerIn: parent
        implicitWidth: contentRow.implicitWidth + Tokens.s8
        implicitHeight: Math.max(Tokens.minTouch, contentRow.implicitHeight + Tokens.s4)
        radius: Tokens.radiusPill
        color: Theme.playPillSurface
        border.width: Theme.contrastThemeActive ? 2 : 1
        border.color: Theme.playPillBorder

        layer.enabled: banner.hasStatus && !Theme.contrastThemeActive
        layer.effect: MultiEffect {
            shadowEnabled: true
            shadowBlur: Theme.contrastThemeActive ? 0.0 : Math.min(1.0, Theme.shadowFloatingBlur / 64.0)
            shadowVerticalOffset: Theme.shadowFloatingY
            shadowColor: Theme.shadowFloatingColor
        }

        RowLayout {
            id: contentRow
            anchors.centerIn: parent
            spacing: Tokens.s3

            Kit.StatusMark {
                stateToken: banner.statusMarkToken
                Layout.alignment: Qt.AlignVCenter
            }

            Text {
                text: banner.statusText
                font.pixelSize: Tokens.textDetail
                font.weight: Font.DemiBold
                color: banner.statusTextColor
                elide: Text.ElideRight
                Layout.maximumWidth: Tokens.cardWidth
                Layout.alignment: Qt.AlignVCenter
            }

            Kit.DarkCinemaButton {
                id: forceCloseBtn
                visible: banner.isStillRunning
                destructive: true
                topPadding: Tokens.s1
                bottomPadding: Tokens.s1
                implicitHeight: Tokens.minTouch - Tokens.s2
                text: qsTr("Force close")
                onClicked: banner.forceCloseRequested()
            }

            Kit.DarkCinemaButton {
                id: dismissBtn
                visible: banner.isStillRunning
                surface: "ghost"
                cornerRadius: Tokens.radiusChip
                leftPadding: Tokens.s0
                rightPadding: Tokens.s0
                topPadding: Tokens.s0
                bottomPadding: Tokens.s0
                implicitWidth: Tokens.minTouch - Tokens.s2
                implicitHeight: Tokens.minTouch - Tokens.s2
                labelPixelSize: Tokens.textBody
                boldLabel: false
                mutedLabel: true
                text: "×"
                Accessible.name: qsTr("Dismiss")
                onClicked: banner.dismissStillRunningRequested()
            }
        }
    }
}
