// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// SlotMeter — Dish 1.0 adaptive PC slot occupancy meter (D-66, D-75).
// Uses discrete 6 px pips with 2 px gap when capacity <= 4 (Moonlight or
// 4-slot hosts) and a single contiguous 6 px proportional bar when
// capacity is 5..16 (Satellite up to 16 slots). Never names peer devices.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Dish.Chrome

ColumnLayout {
    id: meter

    property int yours: 0
    property int elsewhere: 0
    property int capacity: 16
    property bool showLabel: true

    readonly property int safeCapacity: Math.max(1, meter.capacity)
    readonly property int clampedYours: Math.max(0, Math.min(meter.yours, meter.safeCapacity))
    readonly property int clampedElsewhere: Math.max(0, Math.min(meter.elsewhere, meter.safeCapacity - meter.clampedYours))
    readonly property int totalUsed: meter.clampedYours + meter.clampedElsewhere
    readonly property bool discreteMode: meter.safeCapacity <= 4

    readonly property string summaryText: {
        if (meter.clampedElsewhere > 0 && meter.clampedYours > 0) {
            return qsTr("%1 of %2 · %3 yours · %4 elsewhere")
                .arg(meter.totalUsed)
                .arg(meter.safeCapacity)
                .arg(meter.clampedYours)
                .arg(meter.clampedElsewhere);
        }
        if (meter.clampedElsewhere > 0) {
            return qsTr("%1 of %2 · %3 elsewhere")
                .arg(meter.totalUsed)
                .arg(meter.safeCapacity)
                .arg(meter.clampedElsewhere);
        }
        return qsTr("%1 of %2 slots").arg(meter.totalUsed).arg(meter.safeCapacity);
    }

    spacing: Tokens.s2
    Accessible.role: Accessible.StaticText
    Accessible.name: meter.summaryText

    // Discrete 6 px pips (capacity <= 4)
    Row {
        visible: meter.discreteMode
        spacing: Tokens.s1
        Accessible.ignored: true

        Repeater {
            model: meter.safeCapacity
            delegate: Rectangle {
                id: pip
                required property int index
                readonly property bool isYours: pip.index < meter.clampedYours
                readonly property bool isElsewhere: !pip.isYours && pip.index < meter.totalUsed

                width: 14
                height: 6
                radius: Tokens.radiusBar
                color: pip.isYours
                     ? (Theme.contrastThemeActive ? Theme.primaryFill : Theme.primary)
                     : pip.isElsewhere
                         ? Theme.mutedStrong
                         : Theme.surfaceDim
                border.width: (!pip.isYours && !pip.isElsewhere) || Theme.contrastThemeActive ? 1 : 0
                border.color: Theme.contrastThemeActive ? Theme.onSurface : Theme.outline
            }
        }
    }

    // Proportional contiguous bar (capacity 5..16)
    Rectangle {
        visible: !meter.discreteMode
        Layout.fillWidth: true
        implicitHeight: 6
        radius: Tokens.radiusBar
        color: Theme.surfaceDim
        border.width: Theme.contrastThemeActive ? 1 : 0
        border.color: Theme.contrastThemeActive ? Theme.onSurface : Theme.outline
        clip: true
        Accessible.ignored: true

        Row {
            anchors.fill: parent
            spacing: 0

            Rectangle {
                visible: meter.clampedYours > 0
                width: Math.round(parent.width * (meter.clampedYours / meter.safeCapacity))
                height: parent.height
                color: Theme.contrastThemeActive ? Theme.primaryFill : Theme.primary
            }
            Rectangle {
                visible: meter.clampedElsewhere > 0
                width: Math.round(parent.width * (meter.clampedElsewhere / meter.safeCapacity))
                height: parent.height
                color: Theme.mutedStrong
            }
        }
    }

    Text {
        visible: meter.showLabel
        text: meter.summaryText
        font.pixelSize: Tokens.textDetail
        color: Theme.mutedStrong
        elide: Text.ElideRight
        Layout.fillWidth: true
    }
}
