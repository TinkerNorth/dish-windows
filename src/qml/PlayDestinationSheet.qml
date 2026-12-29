// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PlayDestinationSheet: Unified destination chooser ("This PC" vs discovered
// TV / Cast targets). Activates 2 s /api/screen/targets auto-polling strictly
// while open via App.play.setScreenTargetPickerOpen(pcId, true/false), deduplicates
// native "Dish on TV (Recommended)" over Chromecast via
// App.play.dedupedCastTargetsFor(pcId), and explains honestly when a Moonlight /
// Sunshine PC requires Dish Satellite to cast to a TV.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "kit" as Kit

Kit.ContentDialog {
    id: sheet

    property string pcId: ""
    property string pcLabel: qsTr("PC")
    property bool isMoonlight: false
    property string currentKind: "this_device"
    property string currentTargetId: ""
    property int revision: 0
    property bool pollingActive: false

    signal destinationSelected(string kind, string targetId, string label)

    readonly property var targets: {
        void sheet.revision;
        if (!sheet.visible || sheet.pcId.length === 0 || sheet.isMoonlight)
            return [];
        return App.play.dedupedCastTargetsFor(sheet.pcId);
    }

    eyebrow: qsTr("Play destination")
    heading: qsTr("Play %1 on").arg(sheet.pcLabel)
    preferredWidth: Tokens.sheetMaxWidth
    acceptText: ""
    rejectText: qsTr("Close")

    function openFor(targetPcId, targetPcLabel) {
        sheet.pcId = targetPcId || "";
        sheet.pcLabel = (targetPcLabel && targetPcLabel.length > 0) ? targetPcLabel : qsTr("PC");
        sheet.isMoonlight = sheet.pcId.length > 0 && App.connections.isMoonlightHost(sheet.pcId);
        const cur = sheet.pcId.length > 0 ? App.play.playDestinationFor(sheet.pcId) : ({});
        sheet.currentKind = String(cur.kind || "this_device");
        sheet.currentTargetId = String(cur.targetId || "");
        sheet.revision += 1;
        sheet.open();
    }

    onAboutToShow: {
        if (!sheet.isMoonlight && sheet.pcId.length > 0 && !sheet.pollingActive) {
            sheet.pollingActive = true;
            App.play.setScreenTargetPickerOpen(sheet.pcId, true);
        }
    }

    onOpened: {
        thisPcRow.forceActiveFocus(Qt.TabFocusReason);
    }

    onAboutToHide: {
        if (sheet.pollingActive && sheet.pcId.length > 0) {
            sheet.pollingActive = false;
            App.play.setScreenTargetPickerOpen(sheet.pcId, false);
        }
    }

    Component.onDestruction: {
        if (sheet.pollingActive && sheet.pcId.length > 0) {
            sheet.pollingActive = false;
            App.play.setScreenTargetPickerOpen(sheet.pcId, false);
        }
    }

    Connections {
        target: App.play
        enabled: sheet.visible
        function onScreenStateChanged() { sheet.revision += 1; }
        function onPlayDestinationChanged(changedPcId) {
            if (changedPcId === sheet.pcId) {
                const cur = App.play.playDestinationFor(sheet.pcId);
                sheet.currentKind = String(cur.kind || "this_device");
                sheet.currentTargetId = String(cur.targetId || "");
                sheet.revision += 1;
            }
        }
    }

    body: [
        Kit.SelectRow {
            id: thisPcRow
            objectName: "playDestinationThisPc"
            Layout.fillWidth: true
            selected: sheet.currentKind !== "cast"
            title: qsTr("This PC")
            subtitle: qsTr("Open the Play window on this display.")
            chipText: sheet.currentKind !== "cast" ? qsTr("Selected") : ""
            chipTone: Kit.CapabilityChip.Ok
            onPicked: {
                sheet.destinationSelected("this_device", "", qsTr("This PC"));
                sheet.close();
            }
        },

        Kit.Callout {
            visible: sheet.isMoonlight
            Layout.fillWidth: true
            tone: Kit.Callout.Info
            text: qsTr("TV casting requires Dish Satellite on %1. Sunshine and Moonlight hosts stream directly to this PC.").arg(sheet.pcLabel)
        },

        ColumnLayout {
            visible: !sheet.isMoonlight
            Layout.fillWidth: true
            spacing: Tokens.s3

            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s3

                Kit.Eyebrow {
                    mutedTone: true
                    text: qsTr("TVs and Cast devices")
                    Layout.fillWidth: true
                }

                Kit.LoadingSpinner {
                    running: sheet.visible && !sheet.isMoonlight
                    visible: running
                    text: ""
                }
            }

            Repeater {
                model: sheet.targets
                delegate: Kit.SelectRow {
                    id: targetRow
                    required property var modelData
                    readonly property string targetId: String(targetRow.modelData.id || "")
                    readonly property string targetName: String(targetRow.modelData.name || targetId)
                    readonly property bool isNativeDish: Boolean(targetRow.modelData.nativeDish)
                    readonly property string modelText: String(targetRow.modelData.model || "")

                    Layout.fillWidth: true
                    selected: sheet.currentKind === "cast" && sheet.currentTargetId === targetRow.targetId
                    title: targetRow.targetName
                    subtitle: targetRow.isNativeDish
                              ? (targetRow.modelText.length > 0
                                 ? qsTr("Dish on TV · %1").arg(targetRow.modelText)
                                 : qsTr("Dish on TV · direct low-latency stream"))
                              : (targetRow.modelText.length > 0
                                 ? qsTr("Chromecast · %1").arg(targetRow.modelText)
                                 : qsTr("Chromecast"))
                    chipText: targetRow.isNativeDish
                              ? qsTr("Dish on TV (Recommended)")
                              : qsTr("Chromecast")
                    chipTone: targetRow.isNativeDish
                              ? Kit.CapabilityChip.Ok
                              : Kit.CapabilityChip.Neutral
                    onPicked: {
                        sheet.destinationSelected("cast", targetRow.targetId, targetRow.targetName);
                        sheet.close();
                    }
                }
            }

            Label {
                visible: sheet.targets.length === 0
                Layout.fillWidth: true
                text: qsTr("Looking for Dish TV and Chromecast receivers on your local network…")
                color: Theme.muted
                font.pixelSize: Tokens.textDetail
                wrapMode: Text.WordWrap
            }
        }
    ]
}
