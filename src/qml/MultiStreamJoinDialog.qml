// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// MultiStreamJoinDialog: Protocol v8 multi-stream join chooser shown when
// another device is already viewing a Satellite PC. Offers "Watch or play
// together", "My own virtual screen" (when host supports virtual displays),
// honest Windows shared-focus disclosure, and Admin "Take over".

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
    property string otherViewerName: ""
    property string otherStreamId: ""
    property bool supportsVirtualDisplays: false
    property bool isAdmin: false
    property int activeStreams: 1
    property int maxStreams: 1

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
        const info = dialog.pcId.length > 0 ? App.multiStreamInfoFor(dialog.pcId) : ({});
        dialog.otherViewerName = String(info.otherActiveViewerName || "");
        dialog.otherStreamId = String(info.otherActiveStreamId || "");
        dialog.supportsVirtualDisplays = Boolean(info.supportsVirtualDisplays);
        dialog.isAdmin = String(info.myRole || "admin") === "admin";
        dialog.activeStreams = Number(info.activeStreams || 1);
        dialog.maxStreams = Math.max(1, Number(info.maxStreams || 1));
        if (dialog.pcId.length > 0)
            App.refreshDisplays(dialog.pcId);
        dialog.open();
    }

    onOpened: joinTogetherBtn.forceActiveFocus(Qt.TabFocusReason)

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
            title: qsTr("Watch or play together")
            body: qsTr("Join the active screen on %1 so everyone sees the same picture.").arg(dialog.pcLabel)
            KeyNavigation.down: virtualScreenBtn.visible ? virtualScreenBtn
                                : (takeoverBtn.visible ? takeoverBtn : null)
            onClicked: {
                const targetPc = dialog.pcId;
                const targetStream = dialog.otherStreamId;
                const targetApp = dialog.appId;
                dialog.close();
                App.joinSharedStream(targetPc, targetStream, targetApp);
            }
        },

        Kit.OptionCard {
            id: virtualScreenBtn
            objectName: "multiStreamVirtualScreenOption"
            visible: dialog.supportsVirtualDisplays && dialog.activeStreams < dialog.maxStreams
            Layout.fillWidth: true
            title: qsTr("My own virtual screen")
            body: qsTr("Create a private virtual display on %1 for this device.").arg(dialog.pcLabel)
            KeyNavigation.up: joinTogetherBtn
            KeyNavigation.down: takeoverBtn.visible ? takeoverBtn : null
            onClicked: {
                const targetPc = dialog.pcId;
                const targetApp = dialog.appId;
                dialog.close();
                App.startVirtualDisplayStream(targetPc, targetApp);
            }
        },

        Kit.Callout {
            visible: dialog.supportsVirtualDisplays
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
            KeyNavigation.up: virtualScreenBtn.visible ? virtualScreenBtn : joinTogetherBtn
            onClicked: {
                const targetPc = dialog.pcId;
                const targetApp = dialog.appId;
                dialog.close();
                App.takeoverStreamAdmin(targetPc, targetApp);
            }
        }
    ]
}
