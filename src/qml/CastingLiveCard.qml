// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// CastingLiveCard: Companion Remote view rendered in place of PlayCard on Home
// while a PC's picture is actively casting to a TV / Cast receiver. Controls
// TV speakers vs Private listening (Sound here), Telemetry HUD on TV
// (Off | Intro | Always via POST /api/screen/overlay), Switch game, Pull to
// this device, Stop TV stream, and confirmed Close <App>.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face
import "kit" as Kit

Face.ControlFace {
    id: card

    property string pcId: ""
    property string label: qsTr("PC")
    property string addressText: ""
    property string castTargetName: ""
    property string currentAppId: ""
    property string currentAppName: ""
    property bool soundHereOn: false
    property bool soundHereEnabled: true
    property int activeControllerCount: 0
    property int maxControllers: 16
    property string overlayMode: "intro" // off | intro | pinned

    signal openRequested()
    signal audioStreamRequested()
    signal switchGameRequested()
    signal pullHereRequested()
    signal stopTvRequested()
    signal soundHereToggled()
    signal overlayModeSelected(string mode)
    signal closeAppRequested(string appId, string appName)
    signal destinationClicked()

    readonly property var overlayLabels: [qsTr("Off"), qsTr("Intro"), qsTr("Always")]
    readonly property var overlayTokens: ["off", "intro", "pinned"]
    readonly property bool canCloseCurrentApp: card.currentAppId.length > 0
                                               && card.currentAppId !== "desktop"

    implicitWidth: Tokens.cardWidth
    implicitHeight: Math.max(Tokens.playCardHeight, cardCol.implicitHeight + Tokens.cardInset * 2)

    cornerRadius: Tokens.radiusCard
    fillColor: Theme.surface
    borderColor: Theme.primary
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
    Accessible.name: qsTr("Casting %1 to %2").arg(card.label).arg(card.castTargetName)

    contentItem: ColumnLayout {
        id: cardCol
        spacing: Tokens.s4

        // Header: PC + target TV badge.
        RowLayout {
            Layout.fillWidth: true
            spacing: Tokens.s3

            Kit.BrandGlyph {
                glyph: "satellite-connected"
                Layout.preferredWidth: Tokens.glyphMd
                Layout.preferredHeight: Tokens.glyphMd
                Layout.alignment: Qt.AlignVCenter
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s1

                Label {
                    text: card.label
                    font.pixelSize: Tokens.textHeading
                    font.weight: Font.DemiBold
                    color: Theme.onSurface
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }

                Label {
                    text: card.castTargetName.length > 0
                          ? qsTr("Playing on %1").arg(card.castTargetName)
                          : qsTr("Playing on TV")
                    font.pixelSize: Tokens.textDetail
                    font.weight: Font.DemiBold
                    color: Theme.primary
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
            }

            Kit.OutlineButton {
                size: Kit.DishButton.Small
                text: qsTr("Change TV")
                onClicked: card.destinationClicked()
            }
        }

        // Status strip: active app + controller count.
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: statusStripRow.implicitHeight + Tokens.s4
            radius: Tokens.radiusTile
            color: Theme.surfaceDim
            border.width: Theme.contrastThemeActive ? 1 : 0
            border.color: Theme.outline

            RowLayout {
                id: statusStripRow
                anchors.fill: parent
                anchors.margins: Tokens.s3
                spacing: Tokens.s3

                Kit.StatusMark {
                    stateToken: "live"
                    Layout.alignment: Qt.AlignVCenter
                }

                Label {
                    Layout.fillWidth: true
                    text: card.currentAppName.length > 0 ? card.currentAppName : qsTr("Desktop")
                    font.pixelSize: Tokens.textDetail
                    font.weight: Font.DemiBold
                    color: Theme.onSurface
                    elide: Text.ElideRight
                }

                Label {
                    text: qsTr("%1 / %2 controllers")
                              .arg(card.activeControllerCount).arg(card.maxControllers)
                    font.family: Tokens.monoFamily
                    font.pixelSize: Tokens.textMonoDetail
                    color: Theme.mutedStrong
                }
            }
        }

        // Audio route toggle: TV speakers vs Private listening (Sound here).
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Tokens.s2

            Label {
                text: qsTr("Sound")
                font.pixelSize: Tokens.textCaption
                color: Theme.mutedStrong
            }

            Kit.SegmentedControl {
                objectName: "castingAudioRouteControl"
                Layout.fillWidth: true
                small: true
                enabled: card.soundHereEnabled
                options: [qsTr("TV speakers"), qsTr("This device (private)")]
                value: card.soundHereOn ? qsTr("This device (private)") : qsTr("TV speakers")
                onPicked: function (option) {
                    const wantHere = option === qsTr("This device (private)");
                    if (wantHere !== card.soundHereOn)
                        card.soundHereToggled();
                }
            }
        }

        // TV telemetry: Off | Intro | Always.
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Tokens.s2

            Label {
                text: qsTr("TV telemetry")
                font.pixelSize: Tokens.textCaption
                color: Theme.mutedStrong
            }

            Kit.SegmentedControl {
                objectName: "castingOverlayModeControl"
                Layout.fillWidth: true
                small: true
                options: card.overlayLabels
                value: {
                    const idx = card.overlayTokens.indexOf(card.overlayMode);
                    return card.overlayLabels[idx >= 0 ? idx : 1];
                }
                onPicked: function (option) {
                    const idx = card.overlayLabels.indexOf(option);
                    if (idx >= 0)
                        card.overlayModeSelected(card.overlayTokens[idx]);
                }
            }
        }

        // Companion Remote actions.
        Flow {
            Layout.fillWidth: true
            spacing: Tokens.s2

            Kit.DishButton {
                objectName: "castingAudioStreamButton"
                size: Kit.DishButton.Small
                variant: Kit.DishButton.Outline
                text: qsTr("Audio stream")
                onClicked: card.audioStreamRequested()
            }

            Kit.DishButton {
                objectName: "castingSwitchGameButton"
                size: Kit.DishButton.Small
                variant: Kit.DishButton.Outline
                text: qsTr("Switch game")
                onClicked: card.switchGameRequested()
            }

            Kit.DishButton {
                objectName: "castingPullHereButton"
                size: Kit.DishButton.Small
                variant: Kit.DishButton.Primary
                text: qsTr("Pull to this device")
                onClicked: card.pullHereRequested()
            }

            Kit.DishButton {
                objectName: "castingStopTvButton"
                size: Kit.DishButton.Small
                variant: Kit.DishButton.Outline
                text: qsTr("Stop casting")
                onClicked: card.stopTvRequested()
            }

            Kit.DishButton {
                objectName: "castingCloseAppButton"
                visible: card.canCloseCurrentApp
                size: Kit.DishButton.Small
                variant: Kit.DishButton.Destructive
                text: qsTr("Close %1").arg(card.currentAppName)
                onClicked: card.closeAppRequested(card.currentAppId, card.currentAppName)
            }
        }
    }
}
