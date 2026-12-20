// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// BatteryIndicator — compact pure readout for controller battery level & charge state.

import QtQuick
import Dish.Chrome

Row {
    id: battery

    // 0..100, or 255 / < 0 for unknown.
    property int level: 255
    // 0 unknown, 1 discharging, 2 charging, 3 full, 4 wired
    property int status: 0

    readonly property bool known: battery.level >= 0 && battery.level <= 100
    readonly property bool charging: battery.status === 2
    readonly property bool wired: battery.status === 4
    readonly property bool low: battery.known && !battery.charging && !battery.wired && battery.level <= 15
    readonly property bool warn: battery.known && !battery.charging && !battery.wired && battery.level > 15 && battery.level <= 25

    visible: battery.known || battery.wired
    spacing: Tokens.s1

    Accessible.role: Accessible.StaticText
    Accessible.name: battery.wired
        ? qsTr("Wired power")
        : battery.charging
            ? qsTr("Battery %1%, charging").arg(battery.level)
            : qsTr("Battery %1%").arg(battery.level)

    Text {
        text: battery.wired
            ? qsTr("Wired")
            : battery.charging
                ? qsTr("%1% ⚡").arg(battery.level)
                : qsTr("%1%").arg(battery.level)
        font.family: Tokens.monoFamily
        font.pixelSize: Tokens.textMonoDetail
        color: Theme.contrastThemeActive ? Theme.onSurface
             : battery.low ? Theme.error
             : battery.warn ? Theme.warning
             : Theme.mutedStrong
    }
}
