// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Dead zones & motion detail, one card per device.
//
// The sliders PRESENT percentages of full axis travel while the persisted values
// stay in the raw units the input processor consumes (stick flat 0..32767,
// trigger flat 0..255) — the mapping lives here so neither the store schema nor
// the hot path changes.
//
// A drag must not hammer the repository: `moved` keeps the tuning live but
// rate-limited to one push per Tokens.durNormal; `committed` (release) is the
// authoritative write.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

Kit.Page {
    id: deadzonePage

    readonly property string headerTitle: qsTr("Dead zones & motion")
    readonly property string headerSub: qsTr("Per-device tuning · applied live")

    readonly property real stickRange: 32767
    readonly property real triggerRange: 255
    readonly property int percentMax: 30

    readonly property int bodyWidth: Tokens.contentMaxReading

    function toPercent(raw, range) { return Math.round(raw / range * 100); }
    function fromPercent(pct, range) { return Math.round(pct / 100 * range); }

    ListModel { id: deviceListModel }

    function syncDevices() {
        const next = App.controllers.deadzoneDevices();
        const alive = {};
        for (let i = 0; i < next.length; ++i)
            alive[String(next[i].id || "")] = true;

        for (let r = deviceListModel.count - 1; r >= 0; --r) {
            if (!alive[deviceListModel.get(r).deviceId])
                deviceListModel.remove(r);
        }
        for (let i = 0; i < next.length; ++i) {
            const raw = next[i];
            const row = {
                deviceId: String(raw.id || ""),
                name: String(raw.name || ""),
                hasGyro: raw.hasGyro === true,
                stickFlat: Number(raw.stickFlat || 0),
                triggerFlat: Number(raw.triggerFlat || 0),
                forwardMotion: raw.forwardMotion === true
            };
            if (i >= deviceListModel.count || deviceListModel.get(i).deviceId !== row.deviceId) {
                let existing = -1;
                for (let j = i + 1; j < deviceListModel.count; ++j) {
                    if (deviceListModel.get(j).deviceId === row.deviceId) {
                        existing = j;
                        break;
                    }
                }
                if (existing >= 0) {
                    deviceListModel.move(existing, i, 1);
                } else {
                    deviceListModel.insert(i, row);
                    continue;
                }
            }
            const cur = deviceListModel.get(i);
            for (const k in row) {
                if (cur[k] !== row[k])
                    deviceListModel.setProperty(i, k, row[k]);
            }
        }
    }

    Component.onCompleted: deadzonePage.syncDevices()

    // The gesture in flight. Only one slider can be dragged at a time, so one
    // pending triple is enough.
    property string pendingDeviceId: ""
    property int pendingStick: 0
    property int pendingTrigger: 0

    Timer {
        id: livePush
        interval: Tokens.durNormal
        repeat: false
        onTriggered: deadzonePage.flush()
    }

    function pushLive(deviceId, stickPct, triggerPct) {
        deadzonePage.pendingDeviceId = deviceId;
        deadzonePage.pendingStick = stickPct;
        deadzonePage.pendingTrigger = triggerPct;
        if (!livePush.running) {
            livePush.start();
        }
    }

    // Supersedes any pending live push so the gesture ends on exactly one value.
    function commit(deviceId, stickPct, triggerPct) {
        livePush.stop();
        deadzonePage.pendingDeviceId = deviceId;
        deadzonePage.pendingStick = stickPct;
        deadzonePage.pendingTrigger = triggerPct;
        deadzonePage.flush();
    }

    function flush() {
        if (deadzonePage.pendingDeviceId.length === 0) {
            return;
        }
        App.controllers.setDeadzones(deadzonePage.pendingDeviceId,
                         deadzonePage.fromPercent(deadzonePage.pendingStick,
                                                  deadzonePage.stickRange),
                         deadzonePage.fromPercent(deadzonePage.pendingTrigger,
                                                  deadzonePage.triggerRange));
    }

    Connections {
        target: App.controllers
        function onDeadzonesChanged() { deadzonePage.syncDevices(); }
    }

    ColumnLayout {
        id: deadzoneBody
        width: Math.min(deadzonePage.bodyWidth, parent ? parent.width : deadzonePage.bodyWidth)
        spacing: Tokens.s6

        Kit.EmptyState {
            visible: deviceListModel.count === 0
            Layout.fillWidth: true
            glyph: "dish-off"
            title: qsTr("No controllers connected")
            body: qsTr("Connect a controller to adjust its dead zones.")
        }

        Repeater {
            model: deviceListModel

            delegate: Kit.Card {
                id: deviceCard
                required property string deviceId
                required property string name
                required property bool hasGyro
                required property int stickFlat
                required property int triggerFlat
                required property bool forwardMotion

                readonly property int stickPct: deadzonePage.toPercent(
                    deviceCard.stickFlat, deadzonePage.stickRange)
                readonly property int triggerPct: deadzonePage.toPercent(
                    deviceCard.triggerFlat, deadzonePage.triggerRange)

                Layout.fillWidth: true

                contentItem: ColumnLayout {
                    spacing: Tokens.s3

                    GridLayout {
                        Layout.fillWidth: true
                        columns: deviceCard.availableWidth < Math.round(460 * Tokens.textScale) ? 1 : 2
                        columnSpacing: Tokens.s5
                        rowSpacing: Tokens.s2

                        Label {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            text: deviceCard.name.length > 0
                                  ? deviceCard.name : deviceCard.deviceId
                            color: Theme.onSurface
                            font.pixelSize: Tokens.textBase
                            font.weight: Font.DemiBold
                            elide: Text.ElideRight
                        }

                        Flow {
                            Layout.fillWidth: deviceCard.availableWidth < Math.round(460 * Tokens.textScale)
                            Layout.alignment: Qt.AlignVCenter
                            spacing: Tokens.s4

                            Kit.CapabilityChip {
                                tone: deviceCard.hasGyro ? Kit.CapabilityChip.Present
                                                         : Kit.CapabilityChip.Absent
                                text: deviceCard.hasGyro ? qsTr("Gyro") : qsTr("No gyro")
                            }
                            // The repository's own default is a zero flat on both axes.
                            Kit.DishButton {
                                size: Kit.DishButton.Small
                                text: qsTr("Reset")
                                Accessible.name: qsTr("Reset dead zones for %1")
                                                 .arg(deviceCard.name)
                                onClicked: deadzonePage.commit(deviceCard.deviceId, 0, 0)
                            }
                        }
                    }

                    GridLayout {
                        id: tuningGrid
                        Layout.fillWidth: true
                        Layout.topMargin: Tokens.s3
                        readonly property bool twoColumns:
                            deadzoneBody.width >= Math.round(600 * Math.min(Tokens.textScale, 1.5))
                        columns: tuningGrid.twoColumns ? 2 : 1
                        columnSpacing: Tokens.s10
                        rowSpacing: Tokens.s5

                        // Layouts split surplus from the PREFERRED widths, so
                        // without an equal preference the column boundary would
                        // follow the label lengths, then twitch as the live %
                        // readout changes width.
                        readonly property int cellWidth: tuningGrid.twoColumns
                            ? Math.max(180, Math.floor((deviceCard.availableWidth - tuningGrid.columnSpacing) / 2))
                            : -1

                        Kit.SliderRow {
                            Layout.fillWidth: true
                            Layout.preferredWidth: tuningGrid.cellWidth
                            label: qsTr("Stick dead zone")
                            maxValue: deadzonePage.percentMax
                            value: deviceCard.stickPct
                            onMoved: pct => deadzonePage.pushLive(deviceCard.deviceId, pct,
                                                                  deviceCard.triggerPct)
                            onCommitted: pct => deadzonePage.commit(deviceCard.deviceId, pct,
                                                                    deviceCard.triggerPct)
                        }
                        Kit.SliderRow {
                            Layout.fillWidth: true
                            Layout.preferredWidth: tuningGrid.cellWidth
                            label: qsTr("Trigger dead zone")
                            maxValue: deadzonePage.percentMax
                            value: deviceCard.triggerPct
                            onMoved: pct => deadzonePage.pushLive(deviceCard.deviceId,
                                                                  deviceCard.stickPct, pct)
                            onCommitted: pct => deadzonePage.commit(deviceCard.deviceId,
                                                                    deviceCard.stickPct, pct)
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.topMargin: Tokens.s3
                        implicitHeight: 1
                        color: Theme.outline
                    }

                    Kit.LabeledSwitch {
                        Layout.fillWidth: true
                        visible: deviceCard.hasGyro
                        label: qsTr("Forward motion (gyro)")
                        description: qsTr("Send gyroscope and accelerometer readings to the host.")
                        checked: deviceCard.forwardMotion
                        onToggled: checked => App.controllers.setMotionEnabled(deviceCard.deviceId, checked)
                    }
                    Label {
                        Layout.fillWidth: true
                        Layout.topMargin: Tokens.s2
                        Layout.bottomMargin: Tokens.s2
                        visible: !deviceCard.hasGyro
                        text: qsTr("Motion forwarding unavailable. This device has no gyroscope.")
                        color: Theme.mutedStrong
                        font.pixelSize: Tokens.textDetail
                        wrapMode: Text.WordWrap
                    }
                }
            }
        }

        Label {
            Layout.fillWidth: true
            text: qsTr("Overrides are stored per device and take effect immediately.")
            color: Theme.muted
            font.pixelSize: Tokens.textDetail
            wrapMode: Text.WordWrap
        }
    }
}
