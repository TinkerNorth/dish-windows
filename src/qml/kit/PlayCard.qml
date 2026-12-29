// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PlayCard — Dish 1.0 fixed-height desktop play card (D-91, D-94, play-card.md).
// Pure kit component: consumes immutable props and emits explicit intents only.
// Three regions: PC-card header, status band with trailing Sound here / Stop glyphs
// (or connection fix, never both), and equal-third 3-tile app row.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face

Face.ControlFace {
    id: card

    property string label: ""
    property string kindBadge: qsTr("Satellite")
    property string addressText: ""
    property string statusMark: "ring"        // triangle | ring | spinner | dot | cross
    property string statusTone: "primary"     // muted | primary | success | warning | error
    property string statusText: ""
    property string fixLabel: ""
    property bool fixPrimary: false
    property bool showSoundHere: false
    property bool soundHereOn: false
    property bool soundHereEnabled: false
    property bool soundNotSupported: false
    property bool soundOff: false
    property bool showStop: false
    property bool stopEnabled: false
    property bool tilesEnabled: true
    property string placeKind: "none"         // none | self | other | cast
    property string castTargetName: ""
    property string playDestinationLabel: ""
    property bool showDestinationPill: false
    property string sessionActionLabel: ""
    property string secondaryActionLabel: ""
    // Array of { id, kind, name, glyph, running, closing, selected }.
    property var apps: []
    property var contextMenuItems: []
    property var contextMenuItemsProvider: null

    signal openRequested()
    signal allAppsRequested()
    signal appClicked(string appId)
    signal soundHereToggled()
    signal stopClicked()
    signal fixClicked()
    signal sessionActionClicked()
    signal secondaryActionClicked()
    signal destinationClicked()
    signal contextActionTriggered(string actionId)

    function openContextMenuAt(xPos, yPos) {
        return contextMenu.popup(xPos, yPos);
    }

    readonly property bool isOnlineGlyph: card.statusTone === "success"
        || (card.statusTone === "primary" && (card.statusMark === "ring" || card.statusMark === "spinner"))

    readonly property string mappedStatusMark: {
        if (card.statusMark === "spinner")
            return "connecting";
        if (card.statusMark === "triangle")
            return "warning";
        if (card.statusMark === "cross")
            return "error";
        if (card.statusMark === "dot")
            return "live";
        if (card.statusTone === "primary")
            return "ready";
        return "muted";
    }

    readonly property color statusTextColor: {
        if (Theme.contrastThemeActive)
            return Theme.onSurface;
        if (card.statusTone === "warning")
            return Theme.warning;
        if (card.statusTone === "error")
            return Theme.error;
        if (card.statusTone === "muted")
            return Theme.mutedStrong;
        return Theme.onSurface;
    }

    readonly property string soundGlyphName: card.soundHereOn
        ? "sound-here"
        : (card.soundOff && !card.soundNotSupported) ? "sound-off"
        : "sound"

    readonly property string soundTipText: card.soundNotSupported
        ? qsTr("Sound not supported")
        : card.soundOff
          ? qsTr("%1 · %2").arg(qsTr("Sound here")).arg(qsTr("Sound off"))
          : qsTr("Sound here")

    // Visible 1..3 tiles; when more than 3 apps exist, slot 3 becomes "All apps"
    // carrying hidden running/closing/selected indicators.
    readonly property var displayTiles: {
        const list = card.apps || [];
        const out = [];
        if (list.length <= 3) {
            for (let i = 0; i < list.length; ++i) {
                const a = list[i];
                const isDesktop = String(a.kind || "") === "desktop" || String(a.id || "") === "desktop";
                const appName = (isDesktop && String(a.name || "").length === 0)
                    ? qsTr("Desktop")
                    : String(a.name || "");
                out.push({
                    id: String(a.id || ""),
                    glyph: String(a.glyph || "app-generic"),
                    title: appName,
                    artUrl: String(a.artCoverUrl || ""),
                    artAspect: String(a.artAspect || ""),
                    fallbackIndex: a.fallbackAccentIndex !== undefined ? Number(a.fallbackAccentIndex) : -1,
                    monogram: String(a.fallbackMonogram || ""),
                    running: Boolean(a.running),
                    closing: Boolean(a.closing),
                    selected: Boolean(a.selected),
                    isAllApps: false
                });
            }
            return out;
        }
        for (let i = 0; i < 2; ++i) {
            const a = list[i];
            const isDesktop = String(a.kind || "") === "desktop" || String(a.id || "") === "desktop";
            const appName = (isDesktop && String(a.name || "").length === 0)
                ? qsTr("Desktop")
                : String(a.name || "");
            out.push({
                id: String(a.id || ""),
                glyph: String(a.glyph || "app-generic"),
                title: appName,
                artUrl: String(a.artCoverUrl || ""),
                artAspect: String(a.artAspect || ""),
                fallbackIndex: a.fallbackAccentIndex !== undefined ? Number(a.fallbackAccentIndex) : -1,
                monogram: String(a.fallbackMonogram || ""),
                running: Boolean(a.running),
                closing: Boolean(a.closing),
                selected: Boolean(a.selected),
                isAllApps: false
            });
        }
        let hiddenRunning = false;
        let hiddenClosing = false;
        let hiddenSelected = false;
        for (let i = 2; i < list.length; ++i) {
            if (Boolean(list[i].running)) hiddenRunning = true;
            if (Boolean(list[i].closing)) hiddenClosing = true;
            if (Boolean(list[i].selected)) hiddenSelected = true;
        }
        out.push({
            id: "__all_apps__",
            glyph: "apps",
            title: qsTr("All apps"),
            artUrl: "",
            artAspect: "",
            fallbackIndex: -1,
            monogram: "",
            running: hiddenRunning,
            closing: hiddenClosing,
            selected: hiddenSelected,
            isAllApps: true
        });
        return out;
    }

    function accessibleTileName(item) {
        if (item.isAllApps)
            return qsTr("All apps");
        if (card.placeKind === "cast" && card.castTargetName.length > 0) {
            return qsTr("Play %1 on %2, shown on %3")
                .arg(item.title).arg(card.label).arg(card.castTargetName);
        }
        if (card.placeKind === "other") {
            return qsTr("Play %1 on %2, shown on another device")
                .arg(item.title).arg(card.label);
        }
        return qsTr("Play %1 on %2").arg(item.title).arg(card.label);
    }

    implicitWidth: Tokens.cardWidth
    implicitHeight: Math.max(Tokens.playCardHeight,
                             cardCol.implicitHeight + card.topPadding + card.bottomPadding)

    cornerRadius: Tokens.radiusCard
    fillColor: card.hovered ? Qt.tint(Theme.surface, Theme.hoverWash) : Theme.surface
    borderColor: card.hovered ? Theme.outlineStrong : Theme.outline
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
    Accessible.name: qsTr("Play, %1, %2, %3").arg(card.label).arg(card.kindBadge).arg(card.statusText)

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

    Item {
        anchors.fill: parent
        z: -1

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
        id: cardCol
        spacing: Tokens.s4

        // 1. Header (matches PcCard; clicking opens PC Detail at Screen and sound).
        RowLayout {
            Layout.fillWidth: true
            spacing: Tokens.s2

            AbstractButton {
                id: headerBtn
                Layout.fillWidth: true
                hoverEnabled: true
                focusPolicy: Qt.NoFocus
                padding: Tokens.s0

                Accessible.ignored: true
                onClicked: card.openRequested()

                HoverHandler { cursorShape: Qt.ArrowCursor }

                background: Item {}

                contentItem: RowLayout {
                    spacing: Tokens.s3

                    BrandGlyph {
                        glyph: card.isOnlineGlyph ? "satellite-connected" : "satellite"
                        Layout.preferredWidth: Tokens.glyphMd
                        Layout.preferredHeight: Tokens.glyphMd
                        Layout.alignment: Qt.AlignVCenter
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s1

                        Text {
                            text: card.label
                            font.pixelSize: Tokens.textHeading
                            font.weight: Font.DemiBold
                            color: Theme.onSurface
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }

                        Text {
                            text: card.addressText.length > 0
                                  ? qsTr("%1 · %2").arg(card.kindBadge).arg(card.addressText)
                                  : card.kindBadge
                            font.family: Tokens.monoFamily
                            font.pixelSize: Tokens.textMonoDetail
                            color: Theme.mutedStrong
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                    }

                    Text {
                        text: "›"
                        font.pixelSize: Tokens.textHeading
                        color: headerBtn.hovered ? Theme.onSurface : Theme.muted
                        Layout.alignment: Qt.AlignVCenter
                        Accessible.ignored: true
                    }
                }
            }

            AbstractButton {
                id: destinationPill
                objectName: "playDestinationPill"
                visible: card.showDestinationPill && card.playDestinationLabel.length > 0
                leftPadding: Tokens.s3
                rightPadding: Tokens.s3
                topPadding: Tokens.s1
                bottomPadding: Tokens.s1
                implicitHeight: Math.max(Tokens.minTouch, destPillLbl.implicitHeight + Tokens.s2)
                hoverEnabled: true
                focusPolicy: Qt.StrongFocus
                Layout.alignment: Qt.AlignVCenter
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Play on: %1").arg(card.playDestinationLabel)
                onClicked: card.destinationClicked()

                HoverHandler { cursorShape: Qt.ArrowCursor }

                background: Item {
                    Rectangle {
                        anchors.fill: parent
                        radius: Tokens.radiusPill
                        color: destinationPill.down ? Theme.primaryPress
                             : destinationPill.hovered ? Theme.primaryHover
                             : Theme.surfaceDim
                        border.width: 1
                        border.color: Theme.outline
                    }
                    Face.FocusFace {
                        anchors.fill: parent
                        active: destinationPill.visualFocus
                        cornerRadius: Tokens.radiusPill
                        contrastThemeActive: Theme.contrastThemeActive
                        ringColor: Theme.focusRing
                        innerColor: Theme.surface
                    }
                }

                contentItem: Text {
                    id: destPillLbl
                    text: qsTr("Play on: %1").arg(card.playDestinationLabel)
                    font.pixelSize: Tokens.textCaption
                    font.weight: Font.DemiBold
                    color: Theme.onSurface
                    elide: Text.ElideRight
                    maximumLineCount: 1
                    verticalAlignment: Text.AlignVCenter
                }
            }
        }

        // 2. Status band (-8 px horizontal bleed) with trailing fix OR Sound here / Stop glyphs.
        Rectangle {
            id: statusBand
            Layout.fillWidth: true
            Layout.leftMargin: -Tokens.s4
            Layout.rightMargin: -Tokens.s4
            Layout.preferredHeight: Math.max(40, statusRow.implicitHeight + Tokens.s4)
            radius: Tokens.radiusTile
            color: Theme.surfaceDim
            border.width: Theme.contrastThemeActive ? 1 : 0
            border.color: Theme.outline

            RowLayout {
                id: statusRow
                anchors.fill: parent
                anchors.leftMargin: Tokens.s4
                anchors.rightMargin: Tokens.s4
                spacing: Tokens.s3

                StatusMark {
                    stateToken: card.mappedStatusMark
                    Layout.alignment: Qt.AlignVCenter
                }

                Text {
                    text: card.statusText
                    font.pixelSize: Tokens.textDetail
                    font.weight: Font.DemiBold
                    color: card.statusTextColor
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignVCenter
                }

                // Connection-trouble fix button (never beside Sound here / Stop).
                DishButton {
                    visible: card.fixLabel.length > 0
                    text: card.fixLabel
                    variant: card.fixPrimary ? DishButton.Primary : DishButton.Outline
                    size: DishButton.Small
                    Accessible.description: card.statusText
                    onClicked: card.fixClicked()
                }

                // Multi-stream primary / secondary CTAs (D-112: Return to stream / Leave stream /
                // Join stream / Start new screen).
                DishButton {
                    objectName: "playCardSessionActionButton"
                    visible: card.fixLabel.length === 0 && card.sessionActionLabel.length > 0
                    text: card.sessionActionLabel
                    variant: DishButton.Primary
                    size: DishButton.Small
                    onClicked: card.sessionActionClicked()
                }

                DishButton {
                    objectName: "playCardSecondaryActionButton"
                    visible: card.fixLabel.length === 0 && card.secondaryActionLabel.length > 0
                    text: card.secondaryActionLabel
                    variant: DishButton.Outline
                    size: DishButton.Small
                    onClicked: card.secondaryActionClicked()
                }

                // Sound here glyph toggle (3 speakers + 2 px primary border when on).
                AbstractButton {
                    id: soundBtn
                    visible: card.fixLabel.length === 0 && card.showSoundHere
                    enabled: card.soundHereEnabled && !card.soundNotSupported
                    implicitWidth: Tokens.minTouch
                    implicitHeight: Tokens.minTouch
                    hoverEnabled: true
                    focusPolicy: Qt.StrongFocus
                    checkable: true
                    checked: card.soundHereOn

                    Accessible.role: Accessible.CheckBox
                    Accessible.checked: card.soundHereOn
                    Accessible.name: qsTr("Sound here")
                    Accessible.description: card.soundNotSupported
                        ? qsTr("Sound not supported")
                        : (card.soundOff ? qsTr("Sound off") : card.statusText)

                    onClicked: card.soundHereToggled()

                    HoverHandler { cursorShape: Qt.ArrowCursor }

                    background: Item {
                        Rectangle {
                            anchors.fill: parent
                            radius: Tokens.radiusControl
                            color: !soundBtn.enabled ? Theme.disabledFill
                                 : card.soundHereOn
                                   ? (soundBtn.down ? Qt.tint(Theme.primaryFill, Theme.pressWash)
                                      : soundBtn.hovered ? Qt.tint(Theme.primaryFill, Theme.hoverWash)
                                      : Theme.primaryFill)
                                 : (soundBtn.down ? Theme.primaryPress
                                    : soundBtn.hovered ? Theme.primaryHover
                                    : Theme.controlFill)
                            border.width: card.soundHereOn ? 2 : 1
                            border.color: !soundBtn.enabled ? Theme.disabledFg
                                        : card.soundHereOn
                                          ? (Theme.contrastThemeActive ? Theme.onPrimaryFill : Theme.primary)
                                        : Theme.outline
                        }

                        Face.FocusFace {
                            anchors.fill: parent
                            active: soundBtn.visualFocus
                            cornerRadius: Tokens.radiusControl
                            contrastThemeActive: Theme.contrastThemeActive
                            ringColor: Theme.focusRing
                            innerColor: Theme.surfaceDim
                        }
                    }

                    contentItem: Item {
                        BrandGlyph {
                            glyph: card.soundGlyphName
                            useCustomTint: true
                            tintColor: !soundBtn.enabled ? Theme.disabledFg
                                     : card.soundHereOn ? Theme.onPrimaryFill
                                     : Theme.onSurface
                            width: Tokens.glyphSm
                            height: Tokens.glyphSm
                            anchors.centerIn: parent
                        }
                    }

                    DishToolTip {
                        visible: soundBtn.hovered || soundBtn.visualFocus
                        text: card.soundTipText
                    }
                }

                // Stop glyph button (square, 32 px target with tooltip).
                AbstractButton {
                    id: stopBtn
                    visible: card.fixLabel.length === 0 && card.showStop
                    enabled: card.stopEnabled
                    implicitWidth: Tokens.minTouch
                    implicitHeight: Tokens.minTouch
                    hoverEnabled: true
                    focusPolicy: Qt.StrongFocus

                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Stop")
                    Accessible.description: card.statusText

                    onClicked: card.stopClicked()

                    HoverHandler { cursorShape: Qt.ArrowCursor }

                    background: Item {
                        Rectangle {
                            anchors.fill: parent
                            radius: Tokens.radiusControl
                            color: !stopBtn.enabled ? Theme.disabledFill
                                 : stopBtn.down ? Theme.primaryPress
                                 : stopBtn.hovered ? Theme.primaryHover
                                 : Theme.controlFill
                            border.width: 1
                            border.color: !stopBtn.enabled ? Theme.disabledFg : Theme.outline
                        }

                        Face.FocusFace {
                            anchors.fill: parent
                            active: stopBtn.visualFocus
                            cornerRadius: Tokens.radiusControl
                            contrastThemeActive: Theme.contrastThemeActive
                            ringColor: Theme.focusRing
                            innerColor: Theme.surfaceDim
                        }
                    }

                    contentItem: Item {
                        BrandGlyph {
                            glyph: "stop"
                            useCustomTint: true
                            tintColor: !stopBtn.enabled ? Theme.disabledFg : Theme.onSurface
                            width: Tokens.glyphSm
                            height: Tokens.glyphSm
                            anchors.centerIn: parent
                        }
                    }

                    DishToolTip {
                        visible: stopBtn.hovered || stopBtn.visualFocus
                        text: qsTr("Stop")
                    }
                }
            }
        }

        // 3. App row (-8 px horizontal bleed), 1..3 equal-third AppTiles.
        Item {
            id: appRowContainer
            Layout.fillWidth: true
            Layout.leftMargin: -Tokens.s4
            Layout.rightMargin: -Tokens.s4
            Layout.preferredHeight: Tokens.playAppRowHeight

            readonly property real tileGap: Tokens.s3
            readonly property real slotWidth: Math.max(0, (appRowContainer.width - (2 * appRowContainer.tileGap)) / 3.0)

            Row {
                spacing: appRowContainer.tileGap

                Repeater {
                    model: card.displayTiles

                    delegate: AppTile {
                        id: appTile
                        required property var modelData
                        width: appRowContainer.slotWidth
                        height: Tokens.playAppRowHeight
                        glyph: appTile.modelData.glyph
                        title: appTile.modelData.title
                        artUrl: appTile.modelData.artUrl
                        artAspect: appTile.modelData.artAspect || ""
                        fallbackIndex: appTile.modelData.fallbackIndex !== undefined
                                       ? Number(appTile.modelData.fallbackIndex) : -1
                        monogram: appTile.modelData.monogram || ""
                        running: appTile.modelData.running
                        closing: appTile.modelData.closing
                        selected: appTile.modelData.selected
                        isAllApps: appTile.modelData.isAllApps
                        enabled: appTile.modelData.isAllApps ? true : card.tilesEnabled
                        accessibleTitle: card.accessibleTileName(appTile.modelData)
                        accessibleStatus: card.tilesEnabled ? "" : card.statusText
                        onClicked: {
                            if (appTile.modelData.isAllApps)
                                card.allAppsRequested();
                            else
                                card.appClicked(appTile.modelData.id);
                        }
                    }
                }
            }
        }
    }
}
