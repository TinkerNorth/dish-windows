// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// BindingCard — Dish 1.0 D-89 desktop binding card (340 x 266 at 1.0x, scaled
// via Tokens.cardWidth / Tokens.bindingCardHeight). Pure kit component:
// consumes immutable props and emits explicit intents only (zero App.* refs).

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face

Face.ControlFace {
    id: card

    property string controllerName: ""
    property string destinationLabel: ""
    property int batteryLevel: 255
    property int batteryStatus: 0

    property string statusMarkToken: "streaming"
    property string statusTone: "on"
    property string statusLabel: ""

    property string emulateText: ""
    property string slotText: ""
    property string slotTone: "on"       // "on" | "warning" | "muted"
    property var directions: ({})
    property string rateLabel: qsTr("Rates")
    property string ratesText: ""
    property bool ratesMono: false
    property string ratesTone: "on"      // "on" | "muted"

    property string editBindingLabel: qsTr("Edit binding")

    property var contextMenuItems: []
    property var contextMenuItemsProvider: null

    signal openRequested()
    signal editBindingRequested()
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

    implicitWidth: Tokens.cardWidth
    implicitHeight: Tokens.bindingCardHeight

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

    readonly property bool paused: card.ratesTone === "muted"
    Accessible.role: Accessible.ListItem
    Accessible.name: qsTr("%1 to %2, %3")
                     .arg(card.controllerName)
                     .arg(card.destinationLabel)
                     .arg(card.statusLabel)
    Accessible.description: qsTr("Emulate as %1. Slot %2.").arg(card.emulateText).arg(card.slotText)
                            + " " + sent.description + ". " + received.description
                            + ". " + card.rateLabel + " " + card.ratesText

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

        // Route-first header: bare 28 px pad glyph + name / "→ Destination" + battery + chevron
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
                    text: card.controllerName
                    font.pixelSize: Tokens.textHeading
                    font.weight: Font.DemiBold
                    color: card.paused ? Theme.muted : Theme.onSurface
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }

                RowLayout {
                    spacing: Tokens.s4
                    Layout.fillWidth: true

                    Text {
                        text: qsTr("→ %1").arg(card.destinationLabel)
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

        // Worst-first 40 px status band with -8 px horizontal bleed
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

                }
            }
        }

        Item { Layout.preferredHeight: Tokens.s2 }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: Tokens.s0

            RowLayout {
                Layout.fillWidth: true
                Layout.preferredHeight: card.factRowHeight
                spacing: Tokens.s6

                Text {
                    text: qsTr("Emulate as")
                    font.pixelSize: Tokens.textDetail
                    color: Theme.muted
                    elide: Text.ElideRight
                    Layout.preferredWidth: card.labelColumnWidth
                    Layout.alignment: Qt.AlignVCenter
                }

                Text {
                    text: card.emulateText
                    font.pixelSize: Tokens.textBody
                    color: card.paused ? Theme.muted : Theme.onSurface
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.alignment: Qt.AlignVCenter
                }
                Text {
                    text: card.slotText
                    font.pixelSize: Tokens.textDetail
                    color: Theme.contrastThemeActive ? Theme.onSurface
                         : card.slotTone === "warning" ? Theme.warning
                         : card.slotTone === "muted" ? Theme.muted
                         : Theme.onSurface
                    elide: Text.ElideRight
                    Layout.minimumWidth: implicitWidth
                    Layout.alignment: Qt.AlignVCenter
                }
            }

            BindingDirection {
                id: sent
                labelWidth: card.labelColumnWidth
                rowHeight: card.factRowHeight
                caption: qsTr("To PC")
                paused: card.paused
                features: card.directions.toPc || []
            }

            BindingDirection {
                id: received
                labelWidth: card.labelColumnWidth
                rowHeight: card.factRowHeight
                caption: qsTr("From PC")
                paused: card.paused
                features: card.directions.fromPc || []
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.preferredHeight: card.factRowHeight
                spacing: Tokens.s6

                TextMetrics {
                    id: rateLabelMetrics
                    font: rateTitle.font
                    text: card.rateLabel
                }
                Text {
                    id: rateTitle
                    Layout.fillWidth: true
                    Layout.maximumWidth: Layout.preferredWidth
                    Layout.minimumWidth: 0
                    text: rateTitle.width >= rateLabelMetrics.advanceWidth
                          ? card.rateLabel : qsTr("Rates")
                    font.pixelSize: Tokens.textDetail
                    color: Theme.muted
                    elide: Text.ElideRight
                    Layout.preferredWidth: Math.max(card.labelColumnWidth, Math.ceil(rateLabelMetrics.advanceWidth))
                    Layout.alignment: Qt.AlignVCenter
                    HoverHandler { id: rateHover }
                    DishToolTip {
                        visible: rateHover.hovered && rateTitle.text !== card.rateLabel
                        text: card.rateLabel + " " + card.ratesText
                    }
                }

                Text {
                    text: card.ratesText
                    font.family: Tokens.sansFamily
                    font.features: ({ "tnum": 1 })
                    font.pixelSize: card.ratesMono ? Tokens.textDetail : Tokens.textBody
                    color: Theme.contrastThemeActive ? Theme.onSurface
                         : card.ratesTone === "muted" ? Theme.muted
                         : Theme.onSurface
                    Layout.fillWidth: true
                    Layout.minimumWidth: implicitWidth
                    Layout.alignment: Qt.AlignVCenter
                }
            }
        }

        Item { Layout.fillHeight: true; Layout.minimumHeight: Tokens.s6 }

        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: card.controlHeight
            spacing: Tokens.s4

            DishButton {
                id: editFullBtn
                Layout.fillWidth: true
                variant: DishButton.Outline
                size: DishButton.Small
                minButtonHeight: card.controlHeight
                text: card.editBindingLabel
                Accessible.name: card.editBindingLabel
                Accessible.description: card.controllerName
                onClicked: card.editBindingRequested()

                contentItem: Item {
                    implicitWidth: editFullRow.implicitWidth
                    implicitHeight: editFullRow.implicitHeight

                    Row {
                        id: editFullRow
                        anchors.centerIn: parent
                        spacing: Tokens.s4

                        BrandGlyph {
                            glyph: "tune"
                            width: Tokens.glyphSm
                            height: Tokens.glyphSm
                            anchors.verticalCenter: parent.verticalCenter
                            useCustomTint: true
                            tintColor: editFullBtn.resolvedForeground
                        }

                        Text {
                            text: card.editBindingLabel
                            font: editFullBtn.font
                            color: editFullBtn.resolvedForeground
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                        }
                    }
                }
            }
        }
    }
}
