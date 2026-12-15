// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// ControllerCard — Dish 1.0 fixed-height desktop controller card
// (340 x 242 at 1.0x, scaled via Tokens.cardWidth / Tokens.controllerCardHeight).
// Pure kit component: consumes immutable props and emits explicit intents only.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face

Face.ControlFace {
    id: card

    property string name: ""
    property string transportMeta: ""
    property string statusToken: "ready"     // streaming | live | ready | connecting | warning | error | muted
    property string statusLabel: ""
    property string destinationText: ""
    property string emulateText: ""
    property string issueText: ""
    property bool issueIsError: false
    property int batteryLevel: 255
    property int batteryStatus: 0
    property var featureBadges: []           // array of { text, tone }
    property bool bound: false
    property bool bindable: true
    property bool micArmed: false
    property bool micMuted: false
    property string primaryActionLabel: ""
    property bool primaryEmphasized: false
    property string secondaryActionLabel: ""
    property var contextMenuItems: []

    signal openRequested()
    signal primaryActionRequested()
    signal secondaryActionRequested()
    signal micMuteToggled()
    signal contextActionTriggered(string actionId)

    function openContextMenuAt(xPos, yPos) {
        if (!card.contextMenuItems || card.contextMenuItems.length === 0)
            return false;
        contextMenu.popup(xPos, yPos);
        return true;
    }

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
    Accessible.name: card.name
    Accessible.description: card.statusLabel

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

    // Sits behind contentItem so footer DishButtons consume their own clicks
    // while clicking anywhere else on the card opens detail (N-6) and
    // right-clicking anywhere opens the D-49 context menu.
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
        onActionTriggered: function (actionId) { card.contextActionTriggered(actionId); }
    }

    contentItem: ColumnLayout {
        spacing: Tokens.s4

        // Header: identity + battery + status mark
        RowLayout {
            Layout.fillWidth: true
            spacing: Tokens.s4

            BrandGlyph {
                glyph: "pad"
                Layout.preferredWidth: Tokens.glyphMd
                Layout.preferredHeight: Tokens.glyphMd
                Layout.alignment: Qt.AlignTop
            }

            ColumnLayout {
                spacing: Tokens.s1
                Layout.fillWidth: true

                Text {
                    text: card.name
                    font.pixelSize: Tokens.textHeading
                    font.weight: Font.DemiBold
                    color: Theme.onSurface
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }

                RowLayout {
                    spacing: Tokens.s3
                    Layout.fillWidth: true

                    Text {
                        text: card.transportMeta
                        font.pixelSize: Tokens.textDetail
                        color: Theme.mutedStrong
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }

                    BatteryIndicator {
                        level: card.batteryLevel
                        status: card.batteryStatus
                    }
                }
            }

            Text {
                text: "›"
                font.pixelSize: Tokens.textHeading
                color: card.enabled ? Theme.muted : Theme.disabledFg
                Layout.alignment: Qt.AlignVCenter
                Accessible.ignored: true
            }
        }

        // Status row
        RowLayout {
            Layout.fillWidth: true
            spacing: Tokens.s2

            StatusMark {
                stateToken: card.statusToken
            }

            Text {
                text: card.statusLabel
                font.pixelSize: Tokens.textDetail
                font.weight: Font.DemiBold
                color: Theme.contrastThemeActive ? Theme.onSurface
                     : card.statusToken === "streaming" || card.statusToken === "live" ? Theme.success
                     : card.statusToken === "warning" ? Theme.warning
                     : card.statusToken === "error" ? Theme.error
                     : card.statusToken === "connecting" ? Theme.primary
                     : Theme.mutedStrong
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
        }

        // Destination + emulation line
        Text {
            text: card.emulateText.length > 0
                  ? qsTr("%1 · %2").arg(card.destinationText).arg(card.emulateText)
                  : card.destinationText
            font.pixelSize: Tokens.textBody
            color: card.bound ? Theme.onSurface : Theme.muted
            elide: Text.ElideRight
            Layout.fillWidth: true
        }

        // Issue band (if any) or feature chips
        Rectangle {
            visible: card.issueText.length > 0
            Layout.fillWidth: true
            implicitHeight: issueLabel.implicitHeight + Tokens.s4
            radius: Tokens.radiusButton
            color: Theme.contrastThemeActive
                 ? Theme.surface
                 : (card.issueIsError ? Theme.errorFill : Theme.warningFill)
            border.width: Theme.bandBorderWidth
            border.color: Theme.contrastThemeActive
                        ? Theme.onSurface
                        : (card.issueIsError ? Theme.error : Theme.warning)

            Text {
                id: issueLabel
                anchors.fill: parent
                anchors.margins: Tokens.s2
                text: card.issueText
                font.pixelSize: Tokens.textDetail
                color: Theme.contrastThemeActive ? Theme.onSurface
                     : card.issueIsError ? Theme.error : Theme.warning
                elide: Text.ElideRight
                verticalAlignment: Text.AlignVCenter
            }
        }

        Flow {
            visible: card.issueText.length === 0 && card.featureBadges.length > 0
            Layout.fillWidth: true
            spacing: Tokens.s2

            Repeater {
                model: card.featureBadges
                delegate: CapabilityChip {
                    id: featureChip
                    required property var modelData
                    text: featureChip.modelData.text
                    tone: featureChip.modelData.tone !== undefined ? featureChip.modelData.tone : CapabilityChip.Neutral
                }
            }
        }

        Item { Layout.fillHeight: true }

        // Footer bar: key action leading (D-16), hidden when no buttons apply
        RowLayout {
            visible: card.primaryActionLabel.length > 0
                     || card.secondaryActionLabel.length > 0
                     || card.micArmed
            Layout.fillWidth: true
            spacing: Tokens.s3

            DishButton {
                visible: card.primaryActionLabel.length > 0
                text: card.primaryActionLabel
                variant: card.primaryEmphasized ? DishButton.Primary : DishButton.Outline
                size: DishButton.Small
                enabled: card.bindable || card.primaryActionLabel.length > 0
                onClicked: card.primaryActionRequested()
            }

            DishButton {
                visible: card.secondaryActionLabel.length > 0
                text: card.secondaryActionLabel
                variant: DishButton.Outline
                size: DishButton.Small
                onClicked: card.secondaryActionRequested()
            }

            Item { Layout.fillWidth: true }

            DishButton {
                visible: card.micArmed
                text: card.micMuted ? qsTr("Unmute") : qsTr("Mute")
                variant: card.micMuted ? DishButton.Destructive : DishButton.Outline
                size: DishButton.Small
                onClicked: card.micMuteToggled()
            }
        }
    }
}
