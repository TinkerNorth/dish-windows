// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// BindingCard — Dish 1.0 D-88 desktop binding card (340 x 242 at 1.0x, scaled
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

    // Worst-first status band: mark token ("streaming" | "warning" | "error" |
    // "connecting" | "ready" | "muted"), tone ("on" | "warning" | "error" | "muted"),
    // finite label, and optional inline fix label ("Pair", "Reconnect", "Switch",
    // "Allow", "See why", "See all").
    property string statusMarkToken: "streaming"
    property string statusTone: "on"
    property string statusLabel: ""
    property string fixLabel: ""

    // 3 live facts (80 px label column at 1.0x): Emulate as, Slot, Rates.
    property string emulateText: ""
    property string slotText: ""
    property string slotTone: "on"       // "on" | "warning" | "muted"
    property string ratesText: ""
    property bool ratesMono: false
    property string ratesTone: "on"      // "on" | "muted"

    // Action bar: optional leading recovery action ("Bind elsewhere" / "Try again")
    // beside the 32 px Edit binding icon button, OR full-width standard Edit binding
    // button (glyph + words on Windows FluentWinUI3 face).
    property string primaryActionLabel: ""
    property bool primaryEmphasized: true
    property string editBindingLabel: qsTr("Edit binding")

    property var contextMenuItems: []
    property var contextMenuItemsProvider: null

    signal openRequested()
    signal fixActionRequested()
    signal primaryActionRequested()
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
    implicitHeight: Math.max(Tokens.bindingCardHeight,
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
    Accessible.name: qsTr("%1 to %2, %3")
                     .arg(card.controllerName)
                     .arg(card.destinationLabel)
                     .arg(card.statusLabel)
    Accessible.description: qsTr("Emulate as %1. Slot %2. Rates %3.")
                            .arg(card.emulateText)
                            .arg(card.slotText)
                            .arg(card.ratesText)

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
                    color: Theme.onSurface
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

        // Worst-first 40 px status band with -8 px horizontal bleed and inline fix button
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

        // 3 live facts: Emulate as, Slot, Rates (80 px scaled label column)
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
                    color: Theme.onSurface
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.alignment: Qt.AlignVCenter
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.preferredHeight: card.factRowHeight
                spacing: Tokens.s6

                Text {
                    text: qsTr("Slot")
                    font.pixelSize: Tokens.textDetail
                    color: Theme.muted
                    elide: Text.ElideRight
                    Layout.preferredWidth: card.labelColumnWidth
                    Layout.alignment: Qt.AlignVCenter
                }

                Text {
                    text: card.slotText
                    font.pixelSize: Tokens.textBody
                    color: Theme.contrastThemeActive ? Theme.onSurface
                         : card.slotTone === "warning" ? Theme.warning
                         : card.slotTone === "muted" ? Theme.muted
                         : Theme.onSurface
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.alignment: Qt.AlignVCenter
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.preferredHeight: card.factRowHeight
                spacing: Tokens.s6

                Text {
                    text: qsTr("Rates")
                    font.pixelSize: Tokens.textDetail
                    color: Theme.muted
                    elide: Text.ElideRight
                    Layout.preferredWidth: card.labelColumnWidth
                    Layout.alignment: Qt.AlignVCenter
                }

                Text {
                    text: card.ratesText
                    font.family: card.ratesMono ? Tokens.monoFamily : Tokens.sansFamily
                    font.pixelSize: card.ratesMono ? Tokens.textDetail : Tokens.textBody
                    color: Theme.contrastThemeActive ? Theme.onSurface
                         : card.ratesTone === "muted" ? Theme.muted
                         : Theme.onSurface
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.alignment: Qt.AlignVCenter
                }
            }
        }

        Item { Layout.fillHeight: true; Layout.minimumHeight: Tokens.s6 }

        // Action bar: leading recovery button + 32 px Edit icon, OR full-width Edit binding (glyph + words)
        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: card.controlHeight
            spacing: Tokens.s4

            DishButton {
                visible: card.primaryActionLabel.length > 0
                Layout.fillWidth: true
                text: card.primaryActionLabel
                variant: card.primaryEmphasized ? DishButton.Primary : DishButton.Outline
                size: DishButton.Small
                minButtonHeight: card.controlHeight
                Accessible.description: card.controllerName
                onClicked: card.primaryActionRequested()
            }

            DishButton {
                id: editIconBtn
                visible: card.primaryActionLabel.length > 0
                Layout.preferredWidth: card.controlHeight
                Layout.preferredHeight: card.controlHeight
                leftPadding: Tokens.s0
                rightPadding: Tokens.s0
                topPadding: Tokens.s0
                bottomPadding: Tokens.s0
                variant: DishButton.Outline
                size: DishButton.Small
                minButtonHeight: card.controlHeight
                Accessible.name: card.editBindingLabel
                Accessible.description: card.controllerName
                onClicked: card.editBindingRequested()

                contentItem: Item {
                    implicitWidth: Tokens.glyphSm
                    implicitHeight: Tokens.glyphSm

                    BrandGlyph {
                        anchors.centerIn: parent
                        glyph: "tune"
                        width: Tokens.glyphSm
                        height: Tokens.glyphSm
                        useCustomTint: true
                        tintColor: editIconBtn.resolvedForeground
                    }
                }

                DishToolTip {
                    visible: editIconBtn.hovered || editIconBtn.visualFocus
                    text: card.editBindingLabel
                }
            }

            DishButton {
                id: editFullBtn
                visible: card.primaryActionLabel.length === 0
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
