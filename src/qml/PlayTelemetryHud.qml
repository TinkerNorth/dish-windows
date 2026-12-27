// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PlayTelemetryHud — D-96 opt-in 2 Hz live stream telemetry capsule anchored
// top-left over the Play surface. Strictly pointer-passthrough, non-focusable,
// and non-interactive; shifts below the top title bar whenever the command
// overlay is visible.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Dish.Chrome

Item {
    id: hud

    property bool hudEnabled: false
    property string hudMode: "full" // off | compact | full
    property bool overlayVisible: false
    property var stateMap: ({})

    property string displayCompact: ""
    property string displayLine1: ""
    property string displayLine2: ""
    property string displayLine3: ""
    property string displayLine4: ""

    readonly property bool isCompact: hud.hudMode === "compact"
    readonly property bool activeVisible: hud.hudEnabled && hud.hudMode !== "off"
    readonly property bool hasContent: hud.displayCompact.length > 0
                                       || hud.displayLine1.length > 0
                                       || hud.displayLine2.length > 0
                                       || hud.displayLine3.length > 0
                                       || hud.displayLine4.length > 0

    function sampleNow() {
        const s = hud.stateMap || ({});
        hud.displayCompact = String(s.telemetryCompact || s.telemetryLine1 || "");
        hud.displayLine1 = String(s.telemetryLine1 || "");
        hud.displayLine2 = String(s.telemetryLine2 || "");
        hud.displayLine3 = String(s.telemetryLine3 || "");
        hud.displayLine4 = String(s.telemetryLine4 || "");
    }

    // D-96: strictly non-interactive, pointer-passthrough, and non-focusable.
    enabled: false
    focus: false
    activeFocusOnTab: false
    Accessible.ignored: true

    visible: hud.activeVisible && hud.hasContent
    implicitWidth: capsule.implicitWidth
    implicitHeight: capsule.implicitHeight

    onHudEnabledChanged: {
        if (hud.activeVisible)
            hud.sampleNow();
    }
    onHudModeChanged: {
        if (hud.activeVisible)
            hud.sampleNow();
    }
    Component.onCompleted: {
        if (hud.activeVisible)
            hud.sampleNow();
    }

    // 2 Hz (500 ms) tabular telemetry sampling per D-96 / D-101 contract.
    Timer {
        id: refreshTimer
        interval: 500
        repeat: true
        running: hud.activeVisible
        onTriggered: hud.sampleNow()
    }

    Rectangle {
        id: capsule
        implicitWidth: linesCol.implicitWidth + Tokens.s5 * 2
        implicitHeight: linesCol.implicitHeight + Tokens.s4 * 2
        radius: Tokens.radiusTile
        color: Theme.playTelemetrySurface
        border.width: 1
        border.color: Theme.playTelemetryBorder

        ColumnLayout {
            id: linesCol
            anchors.centerIn: parent
            spacing: Tokens.s1

            Text {
                visible: hud.isCompact && hud.displayCompact.length > 0
                text: hud.displayCompact
                font.family: Tokens.monoFamily
                font.pixelSize: Tokens.textMonoDetail
                font.weight: Font.DemiBold
                color: Theme.playPillText
            }

            Text {
                visible: !hud.isCompact && hud.displayLine1.length > 0
                text: hud.displayLine1
                font.family: Tokens.monoFamily
                font.pixelSize: Tokens.textMonoDetail
                font.weight: Font.DemiBold
                color: Theme.playPillText
            }

            Text {
                visible: !hud.isCompact && hud.displayLine2.length > 0
                text: hud.displayLine2
                font.family: Tokens.monoFamily
                font.pixelSize: Tokens.textMonoDetail
                color: Theme.playPillMuted
            }

            Text {
                visible: !hud.isCompact && hud.displayLine3.length > 0
                text: hud.displayLine3
                font.family: Tokens.monoFamily
                font.pixelSize: Tokens.textMonoDetail
                color: Theme.playPillText
            }

            Text {
                visible: !hud.isCompact && hud.displayLine4.length > 0
                text: hud.displayLine4
                font.family: Tokens.monoFamily
                font.pixelSize: Tokens.textMonoDetail
                color: Theme.playPillMuted
            }
        }
    }
}
