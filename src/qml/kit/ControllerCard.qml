// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// ControllerCard — Dish 1.0 D-88 hardware & capabilities desktop controller card
// (340 x 218 at 1.0x, scaled via Tokens.cardWidth / Tokens.controllerCardHeight).
// Pure kit component: consumes immutable props and emits explicit intents only.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face

Face.ControlFace {
    id: card

    property string name: ""
    property string connectionText: ""
    property int batteryLevel: 255
    property int batteryStatus: 0

    // Hardware status ONLY ("ready" | "warning" | "error" | "muted"), tone
    // ("on" | "warning" | "error" | "muted"), finite words, and optional fix ("Switch").
    property string statusMarkToken: "ready"
    property string statusTone: "on"
    property string statusLabel: ""
    property string fixLabel: ""

    // Supports row: array of { key, name, glyph } in canonical order (max 7),
    // or empty for "Sticks & buttons".
    property var supportItems: []
    property string supportsFallbackText: qsTr("Sticks & buttons")

    // Binding row (V-14 finite-first): prefix ("Not bound", "Streaming", "Waiting",
    // "Checking…"), optional destination name, live green dot flag, and tone.
    property string bindingPrefix: qsTr("Not bound")
    property string bindingDestination: ""
    property bool bindingLive: false
    property string bindingTone: "muted"     // "on" | "muted"

    // Hardware/navigation action bar: "Bind" (filled) or "Open binding" (standard),
    // or empty (keeps reserved bar height on desktop).
    property string actionLabel: ""
    property bool actionEmphasized: false

    property var contextMenuItems: []
    property var contextMenuItemsProvider: null

    signal openRequested()
    signal fixActionRequested()
    signal actionRequested()
    signal contextActionTriggered(string actionId)

    function openContextMenuAt(xPos, yPos) {
        return contextMenu.popup(xPos, yPos);
    }

    readonly property bool bandTinted: card.statusTone === "warning" || card.statusTone === "error"
    readonly property int controlHeight: Math.max(Tokens.minTouch, Math.round(Tokens.minTouch * Tokens.textScale))
    readonly property int bandHeight: card.controlHeight + Tokens.s4
    readonly property int factRowHeight: Math.max(Tokens.s12, Math.round(Tokens.s12 * Tokens.textScale))
    readonly property int labelColumnWidth: Math.round(80 * Tokens.textScale)
    readonly property int batteryColumnWidth: Math.round(64 * Tokens.textScale)
    readonly property int capIconSize: Math.max(Tokens.s8, Math.round(15 * Tokens.textScale))

    readonly property string supportsSpoken: {
        const list = card.supportItems || [];
        if (list.length === 0)
            return card.supportsFallbackText;
        const names = [];
        for (let i = 0; i < list.length; ++i)
            names.push(String(list[i].name || ""));
        return names.join(", ");
    }

    readonly property string bindingSpoken: card.bindingDestination.length > 0
        ? qsTr("%1, %2").arg(card.bindingPrefix).arg(card.bindingDestination)
        : card.bindingPrefix

    implicitWidth: Tokens.cardWidth
    implicitHeight: Math.max(Tokens.controllerCardHeight,
                             card.implicitContentHeight + card.topPadding + card.bottomPadding)

    cornerRadius: Tokens.radiusCard
    fillColor: leftTap.pressed ? Qt.tint(Theme.surface, Theme.pressWash)
             : cardHover.hovered ? Qt.tint(Theme.surface, Theme.hoverWash)
             : Theme.surface
    borderColor: cardHover.hovered ? Theme.outlineStrong : Theme.outline
    band: false
    contrastThemeActive: Theme.contrastThemeActive
    showFocusRing: card.visualFocus
    focusRingColor: Theme.focusRing
    focusInnerColor: Theme.surface

    focusPolicy: Qt.StrongFocus
    hoverEnabled: true

    topPadding: Tokens.cardInset
    bottomPadding: Tokens.cardInset
    leftPadding: Tokens.cardInset
    rightPadding: Tokens.cardInset

    Accessible.role: Accessible.ListItem
    Accessible.name: qsTr("%1, %2, %3")
                     .arg(card.name)
                     .arg(card.connectionText)
                     .arg(card.statusLabel)
    Accessible.description: qsTr("Supports %1. Binding %2.")
                            .arg(card.supportsSpoken)
                            .arg(card.bindingSpoken)

    Keys.onReturnPressed: card.openRequested()
    Keys.onEnterPressed: card.openRequested()
    Keys.onSpacePressed: card.openRequested()
    Keys.onPressed: function (event) {
        if (event.key === Qt.Key_Menu
                || (event.key === Qt.Key_F10 && (event.modifiers & Qt.ShiftModifier))) {
            if (card.openContextMenuAt(Tokens.s6, card.height - Tokens.s6))
                event.accepted = true;
        }
    }

    HoverHandler {
        id: cardHover
        cursorShape: Qt.ArrowCursor
    }

    Item {
        anchors.fill: parent
        z: -1

        TapHandler {
            id: leftTap
            acceptedButtons: Qt.LeftButton
            onTapped: card.openRequested()
        }

        TapHandler {
            acceptedButtons: Qt.RightButton
            onTapped: function (eventPoint) {
                card.openContextMenuAt(eventPoint.position.x, eventPoint.position.y);
            }
        }
    }

    DishContextMenu {
        id: contextMenu
        items: card.contextMenuItems
        itemsProvider: card.contextMenuItemsProvider
        onActionTriggered: function (actionId) { card.contextActionTriggered(actionId); }
    }

    contentItem: ColumnLayout {
        spacing: Tokens.s0

        // Header: bare 28 px pad glyph + name + connection detail + fixed battery column + chevron
        RowLayout {
            Layout.fillWidth: true
            spacing: Tokens.s6

            BrandGlyph {
                glyph: "pad"
                Layout.preferredWidth: Tokens.glyphLg
                Layout.preferredHeight: Tokens.glyphLg
                Layout.alignment: Qt.AlignVCenter
            }

            ColumnLayout {
                spacing: Tokens.s1
                Layout.fillWidth: true
                Layout.minimumWidth: 0

                Text {
                    text: card.name
                    font.pixelSize: Tokens.textHeading
                    font.weight: Font.DemiBold
                    color: Theme.onSurface
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }

                RowLayout {
                    spacing: Tokens.s4
                    Layout.fillWidth: true

                    Text {
                        text: card.connectionText
                        font.pixelSize: Tokens.textDetail
                        color: Theme.muted
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                    }

                    Item {
                        Layout.preferredWidth: card.batteryColumnWidth
                        Layout.preferredHeight: batteryReadout.implicitHeight
                        Layout.alignment: Qt.AlignVCenter

                        BatteryIndicator {
                            id: batteryReadout
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            level: card.batteryLevel
                            status: card.batteryStatus
                        }
                    }
                }
            }

            Text {
                text: "›"
                font.pixelSize: Tokens.textHeading
                color: card.enabled ? Theme.muted : Theme.disabledFg
                horizontalAlignment: Text.AlignHCenter
                Layout.preferredWidth: Tokens.glyphSm
                Layout.alignment: Qt.AlignVCenter
                Accessible.ignored: true
            }
        }

        Item { Layout.preferredHeight: Tokens.s4 }

        // Hardware status band (40 px scaled, -8 px horizontal bleed)
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: card.bandHeight

            Rectangle {
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: -Tokens.s4
                anchors.rightMargin: -Tokens.s4
                radius: Tokens.radiusButton
                color: Theme.contrastThemeActive
                     ? (card.bandTinted ? Theme.surface : "transparent")
                     : card.statusTone === "error" ? Theme.errorFill
                     : card.statusTone === "warning" ? Theme.warningFill
                     : "transparent"
                border.width: Theme.contrastThemeActive && card.bandTinted ? 2 : 0
                border.color: Theme.onSurface

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Tokens.s4
                    anchors.rightMargin: Tokens.s4
                    spacing: Tokens.s4

                    StatusMark {
                        stateToken: card.statusMarkToken
                        Layout.alignment: Qt.AlignVCenter
                    }

                    Text {
                        text: card.statusLabel
                        font.pixelSize: Tokens.textBody
                        color: Theme.contrastThemeActive ? Theme.onSurface
                             : card.statusTone === "muted" ? Theme.muted
                             : Theme.onSurface
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        Layout.alignment: Qt.AlignVCenter
                    }

                    DishButton {
                        visible: card.fixLabel.length > 0
                        text: card.fixLabel
                        variant: DishButton.Outline
                        size: DishButton.Small
                        minButtonHeight: card.controlHeight
                        outlineColor: card.bandTinted ? Theme.mutedStrong : Theme.outline
                        Accessible.description: card.statusLabel
                        onClicked: card.fixActionRequested()
                    }
                }
            }
        }

        Item { Layout.preferredHeight: Tokens.s2 }

        // 2 hardware facts: Supports (capability glyph strip) + Binding (V-14 finite-first)
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Tokens.s0

            RowLayout {
                Layout.fillWidth: true
                Layout.preferredHeight: card.factRowHeight
                spacing: Tokens.s6

                Text {
                    text: qsTr("Supports")
                    font.pixelSize: Tokens.textDetail
                    color: Theme.muted
                    elide: Text.ElideRight
                    Layout.preferredWidth: card.labelColumnWidth
                    Layout.alignment: Qt.AlignVCenter
                }

                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumWidth: 0

                    Row {
                        visible: (card.supportItems || []).length > 0
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Tokens.s3

                        Repeater {
                            model: card.supportItems || []

                            delegate: Item {
                                id: capGlyphItem
                                required property var modelData

                                width: card.capIconSize
                                height: card.capIconSize

                                BrandGlyph {
                                    anchors.fill: parent
                                    glyph: String(capGlyphItem.modelData.glyph || "")
                                    useCustomTint: true
                                    tintColor: Theme.muted
                                    accessibleName: String(capGlyphItem.modelData.name || "")
                                }

                                HoverHandler {
                                    id: capHover
                                }

                                DishToolTip {
                                    visible: capHover.hovered
                                    text: String(capGlyphItem.modelData.name || "")
                                }
                            }
                        }
                    }

                    Text {
                        visible: (card.supportItems || []).length === 0
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        text: card.supportsFallbackText
                        font.pixelSize: Tokens.textBody
                        color: Theme.muted
                        elide: Text.ElideRight
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.preferredHeight: card.factRowHeight
                spacing: Tokens.s6

                Text {
                    text: qsTr("Binding")
                    font.pixelSize: Tokens.textDetail
                    color: Theme.muted
                    elide: Text.ElideRight
                    Layout.preferredWidth: card.labelColumnWidth
                    Layout.alignment: Qt.AlignVCenter
                }

                RowLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.alignment: Qt.AlignVCenter
                    spacing: Tokens.s3

                    Rectangle {
                        visible: card.bindingLive
                        Layout.preferredWidth: Tokens.s3
                        Layout.preferredHeight: Tokens.s3
                        radius: Tokens.s3 / 2
                        color: Theme.contrastThemeActive ? Theme.onSurface : Theme.success
                        Layout.alignment: Qt.AlignVCenter
                        Accessible.ignored: true
                    }

                    Text {
                        visible: card.bindingDestination.length === 0
                        text: card.bindingPrefix
                        font.pixelSize: Tokens.textBody
                        color: Theme.contrastThemeActive ? Theme.onSurface
                             : card.bindingTone === "muted" ? Theme.muted
                             : Theme.onSurface
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                    }

                    Text {
                        visible: card.bindingDestination.length > 0
                        text: qsTr("%1 ·").arg(card.bindingPrefix)
                        font.pixelSize: Tokens.textBody
                        color: Theme.contrastThemeActive ? Theme.onSurface
                             : card.bindingTone === "muted" ? Theme.muted
                             : Theme.onSurface
                        Layout.alignment: Qt.AlignVCenter
                    }

                    Text {
                        visible: card.bindingDestination.length > 0
                        text: card.bindingDestination
                        font.pixelSize: Tokens.textBody
                        color: Theme.contrastThemeActive ? Theme.onSurface
                             : card.bindingTone === "muted" ? Theme.muted
                             : Theme.onSurface
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        Layout.alignment: Qt.AlignVCenter
                    }
                }
            }
        }

        Item { Layout.fillHeight: true; Layout.minimumHeight: Tokens.s6 }

        // Action bar (32 px scaled; reserved height even when empty on offline/non-bindable cards)
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: card.controlHeight

            DishButton {
                visible: card.actionLabel.length > 0
                anchors.fill: parent
                text: card.actionLabel
                variant: card.actionEmphasized ? DishButton.Primary : DishButton.Outline
                size: DishButton.Small
                minButtonHeight: card.controlHeight
                Accessible.description: card.name
                onClicked: card.actionRequested()
            }
        }
    }
}
