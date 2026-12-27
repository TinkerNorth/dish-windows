// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// AppLibrarySheet — D-99 full app library box-art grid sheet for a PC. Shows
// all launchable games and desktop entries with deterministic glyph fallback
// when box art is absent.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face
import "kit" as Kit

Popup {
    id: sheet

    property string pcId: ""
    property string pcLabel: ""
    property var appsModel: []

    signal launchAppRequested(string pcId, string appId)

    function openFor(targetPcId, targetPcLabel) {
        sheet.pcId = targetPcId || "";
        sheet.pcLabel = targetPcLabel || qsTr("PC");
        sheet.appsModel = App.allAppsForPc(sheet.pcId);
        sheet.open();
    }

    modal: true
    focus: true
    anchors.centerIn: Overlay.overlay
    width: Math.min(Tokens.contentMaxReading, parent ? parent.width - Tokens.s12 : Tokens.contentMaxReading)
    height: Math.min(Tokens.windowHeightMedium, parent ? parent.height - Tokens.s12 : Tokens.windowHeightMedium)
    padding: Tokens.s6

    background: Rectangle {
        radius: Tokens.radiusDialog
        color: Theme.surface
        border.width: Theme.contrastThemeActive ? 2 : 1
        border.color: Theme.outline
    }

    contentItem: ColumnLayout {
        spacing: Tokens.s5

        RowLayout {
            Layout.fillWidth: true
            spacing: Tokens.s4

            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s1

                Label {
                    text: qsTr("All apps")
                    font.pixelSize: Tokens.textHeading
                    font.weight: Font.DemiBold
                    color: Theme.onSurface
                }

                Label {
                    text: sheet.pcLabel
                    font.pixelSize: Tokens.textDetail
                    color: Theme.muted
                }
            }

            Kit.OutlineButton {
                text: qsTr("Close")
                onClicked: sheet.close()
            }
        }

        GridView {
            id: appGrid
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            cellWidth: Math.max(Tokens.s24 * 3, Math.floor(appGrid.width / Math.max(2, Math.floor(appGrid.width / (Tokens.s24 * 4)))))
            cellHeight: Tokens.s24 * 3
            model: sheet.appsModel

            delegate: Item {
                id: tileCell
                required property var modelData
                width: appGrid.cellWidth
                height: appGrid.cellHeight

                AbstractButton {
                    id: tileBtn
                    anchors.fill: parent
                    anchors.margins: Tokens.s2
                    hoverEnabled: true
                    focusPolicy: Qt.StrongFocus
                    Accessible.role: Accessible.Button
                    Accessible.name: String(tileCell.modelData.name || tileCell.modelData.id || "")

                    onClicked: {
                        const appId = String(tileCell.modelData.id || "");
                        if (sheet.pcId.length > 0 && appId.length > 0) {
                            sheet.launchAppRequested(sheet.pcId, appId);
                            sheet.close();
                        }
                    }

                    background: Item {
                        Rectangle {
                            anchors.fill: parent
                            radius: Tokens.radiusTile
                            color: tileBtn.hovered ? Theme.primaryFill : Theme.surfaceDim
                            border.width: tileBtn.visualFocus || Boolean(tileCell.modelData.running) ? 2 : 1
                            border.color: tileBtn.visualFocus || Boolean(tileCell.modelData.running)
                                          ? Theme.primary : Theme.outline
                        }
                        Face.FocusFace {
                            anchors.fill: parent
                            active: tileBtn.visualFocus
                            cornerRadius: Tokens.radiusTile
                            contrastThemeActive: Theme.contrastThemeActive
                            ringColor: Theme.focusRing
                            innerColor: Theme.surface
                        }
                    }

                    contentItem: ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: Tokens.s4
                        spacing: Tokens.s2

                        Kit.BrandGlyph {
                            glyph: String(tileCell.modelData.kind || "") === "desktop" ? "satellite" : "pad"
                            width: Tokens.glyphLg
                            height: Tokens.glyphLg
                            Layout.alignment: Qt.AlignHCenter
                        }

                        Label {
                            text: String(tileCell.modelData.name || tileCell.modelData.id || "")
                            font.pixelSize: Tokens.textBody
                            font.weight: Font.DemiBold
                            color: Theme.onSurface
                            horizontalAlignment: Text.AlignHCenter
                            elide: Text.ElideRight
                            maximumLineCount: 2
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }

                        Label {
                            visible: Boolean(tileCell.modelData.running)
                            text: qsTr("Running")
                            font.pixelSize: Tokens.textCaption
                            color: Theme.primary
                            Layout.alignment: Qt.AlignHCenter
                        }
                    }
                }
            }
        }
    }
}
