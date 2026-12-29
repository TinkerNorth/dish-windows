// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// MultiStreamJoinDialog: Protocol v8 multi-stream join chooser shown when
// another device is already viewing a Satellite PC. Offers "Join stream",
// unused secondary physical monitor(s), "Start new screen" (virtual display,
// enabled strictly when canCreateVirtualDisplay && activeVirtualDisplays <
// maxVirtualDisplays, otherwise calm honest disabled explanation for
// snake_case virtualDisplayUnavailableReason), and Admin "Take over".

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "kit" as Kit

Kit.ContentDialog {
    id: dialog

    property string pcId: ""
    property string pcLabel: qsTr("PC")
    property string appId: ""
    property int revision: 0

    readonly property var info: {
        void dialog.revision;
        return dialog.pcId.length > 0 ? App.play.multiStreamInfoFor(dialog.pcId) : ({});
    }
    readonly property string otherViewerName: String(dialog.info.otherActiveViewerName || "")
    readonly property string otherStreamId: String(dialog.info.otherActiveStreamId || "")
    readonly property bool isAdmin: String(dialog.info.myRole || "guest") === "admin"
    readonly property int activeStreams: Number(dialog.info.activeStreams || 1)
    readonly property int maxStreams: Math.max(1, Number(dialog.info.maxStreams || 1))
    readonly property int maxVirtualDisplays: Number(dialog.info.maxVirtualDisplays || 0)
    readonly property int activeVirtualDisplays: Number(dialog.info.activeVirtualDisplays || 0)
    readonly property bool canCreateVirtualDisplay: Boolean(dialog.info.canCreateVirtualDisplay)
                                                    && (dialog.maxVirtualDisplays <= 0
                                                        || dialog.activeVirtualDisplays < dialog.maxVirtualDisplays)
    readonly property string virtualUnavailableReason: String(dialog.info.virtualDisplayUnavailableReason
                                                              || dialog.info.separateScreenReason || "")
    readonly property var unusedPhysicalDisplays: {
        const list = dialog.info.displays || [];
        const out = [];
        for (let i = 0; i < list.length; ++i) {
            const d = list[i];
            if (d && !Boolean(d.isVirtual) && Number(d.attachCount || 0) === 0
                    && String(d.id || "").length > 0) {
                out.push(d);
            }
        }
        return out;
    }

    readonly property string virtualScreenDescription: {
        if (dialog.canCreateVirtualDisplay)
            return qsTr("Start a separate virtual display on %1 for this device.").arg(dialog.pcLabel);
        const r = dialog.virtualUnavailableReason;
        if (r === "driver_not_installed")
            return qsTr("Install the Dish Virtual Display Driver in Satellite on %1 to start a separate screen.").arg(dialog.pcLabel);
        if (r === "driver_outdated")
            return qsTr("Update the Dish Virtual Display Driver in Satellite on %1 to start a separate screen.").arg(dialog.pcLabel);
        if (r === "driver_unhealthy")
            return qsTr("The virtual display driver on %1 needs attention in Satellite.").arg(dialog.pcLabel);
        if (r === "limit_reached")
            return qsTr("All virtual display slots on %1 are in use.").arg(dialog.pcLabel);
        if (r === "os_unsupported")
            return qsTr("Separate virtual displays require Windows 10 or 11 on %1.").arg(dialog.pcLabel);
        return qsTr("Separate virtual screens aren't available on %1 right now.").arg(dialog.pcLabel);
    }

    eyebrow: qsTr("Active session")
    heading: dialog.otherViewerName.length > 0
             ? qsTr("%1 is watching %2").arg(dialog.otherViewerName).arg(dialog.pcLabel)
             : qsTr("%1 is active on another device").arg(dialog.pcLabel)
    preferredWidth: Tokens.sheetMaxWidth
    acceptText: ""
    rejectText: qsTr("Cancel")

    function openFor(targetPcId, targetPcLabel, targetAppId) {
        dialog.pcId = targetPcId || "";
        dialog.pcLabel = (targetPcLabel && targetPcLabel.length > 0) ? targetPcLabel : qsTr("PC");
        dialog.appId = targetAppId || "";
        dialog.revision += 1;
        if (dialog.pcId.length > 0)
            App.play.refreshDisplays(dialog.pcId);
        dialog.open();
    }

    onOpened: joinTogetherBtn.forceActiveFocus(Qt.TabFocusReason)

    Connections {
        target: App.play
        enabled: dialog.visible
        function onScreenStateChanged() { dialog.revision += 1; }
    }

    body: [
        Label {
            Layout.fillWidth: true
            text: qsTr("Choose how to open %1 without interrupting other viewers.").arg(dialog.pcLabel)
            color: Theme.muted
            font.pixelSize: Tokens.textSummary
            wrapMode: Text.WordWrap
        },

        Kit.OptionCard {
            id: joinTogetherBtn
            objectName: "multiStreamJoinTogetherOption"
            Layout.fillWidth: true
            title: qsTr("Join stream")
            body: qsTr("Watch or play together on %1's active screen.").arg(dialog.pcLabel)
            onClicked: {
                const targetPc = dialog.pcId;
                const targetStream = dialog.otherStreamId;
                dialog.close();
                App.play.joinSharedStream(targetPc, targetStream, "");
            }
        },

        Repeater {
            model: dialog.unusedPhysicalDisplays
            delegate: Kit.OptionCard {
                id: physCard
                required property var modelData
                readonly property string dispId: String(physCard.modelData.id || "")
                readonly property string dispLabel: String(physCard.modelData.label || qsTr("Monitor"))
                Layout.fillWidth: true
                title: qsTr("Start new screen on %1").arg(physCard.dispLabel)
                body: qsTr("Stream this unused physical monitor on %1 independently.").arg(dialog.pcLabel)
                onClicked: {
                    const targetPc = dialog.pcId;
                    const targetDisp = physCard.dispId;
                    const targetApp = dialog.appId;
                    dialog.close();
                    App.play.startPhysicalDisplayStream(targetPc, targetDisp, targetApp);
                }
            }
        },

        Kit.OptionCard {
            id: virtualScreenBtn
            objectName: "multiStreamVirtualScreenOption"
            Layout.fillWidth: true
            enabled: dialog.canCreateVirtualDisplay && dialog.activeStreams < dialog.maxStreams
            title: qsTr("Start new screen")
            body: dialog.virtualScreenDescription
            onClicked: {
                const targetPc = dialog.pcId;
                const targetApp = dialog.appId;
                dialog.close();
                App.play.startVirtualDisplayStream(targetPc, targetApp);
            }
        },

        Kit.Callout {
            visible: dialog.canCreateVirtualDisplay
            Layout.fillWidth: true
            tone: Kit.Callout.Info
            text: qsTr("Windows shares active window focus across displays when using virtual screens.")
        },

        Kit.OptionCard {
            id: takeoverBtn
            objectName: "multiStreamTakeoverOption"
            visible: dialog.isAdmin
            Layout.fillWidth: true
            title: qsTr("Take over")
            body: qsTr("Move the active session to this PC and end the other device's picture.")
            onClicked: {
                const targetPc = dialog.pcId;
                const targetApp = dialog.appId;
                dialog.close();
                App.play.takeoverStreamAdmin(targetPc, targetApp);
            }
        }
    ]
}
