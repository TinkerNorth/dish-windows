// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PlayCommandOverlay — D-96 on-demand video-player command overlay for the
// desktop Play window. Completely hidden at rest; summoned only on explicit
// user intent (single-click on picture, windowed Escape, Tab, Shift+F10, Menu)
// and dismissed on Resume, second click, Escape, or 4 s idle (paused while
// hovered, keyboard-focused, confirmation dialog open, or screen reader active).

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Effects
import QtQuick.Layouts
import Dish.Chrome
import "kit" as Kit

FocusScope {
    id: overlay

    property string pcLabel: ""
    property string displayAppName: ""
    property string soundAction: "mute" // mute | unmute | soundWithScreen | soundHere | soundNotSupported | audioStream
    property string pillSoundAction: ""
    property bool mutedLocally: false
    property bool showCloseApp: false
    property bool appStillRunning: false
    property bool telemetryEnabled: false
    property string telemetryMode: "off" // off | compact | full
    property string sessionInputMode: "game" // game | desktop
    property bool pointerLocked: false
    property bool canSyncClipboard: false
    property bool canMoveDestination: false
    property bool multiStream: false
    property string myInputPolicyLabel: ""
    property int activeViewerCount: 1
    property string diagnosticCode: ""
    property int diagnosticAction: 0
    property var switchableApps: []
    property string currentAppId: ""
    property bool isFullScreen: false
    property bool confirmOpen: false
    property bool screenReaderActive: false
    property int autoHideIntervalMs: 4000

    property bool overlayOpen: false

    readonly property bool interactionActive: topBarHover.hovered
                                              || bottomBarHover.hovered
                                              || overlay.activeFocus
                                              || overlay.confirmOpen
                                              || overlay.screenReaderActive

    readonly property string titleText: overlay.displayAppName.length > 0
        ? qsTr("%1 · %2").arg(overlay.displayAppName).arg(overlay.pcLabel)
        : overlay.pcLabel

    readonly property string soundButtonLabel: {
        if (overlay.soundAction === "audioStream")
            return qsTr("Audio stream");
        if (overlay.soundAction === "mute")
            return qsTr("Mute");
        if (overlay.soundAction === "unmute")
            return qsTr("Unmute");
        if (overlay.soundAction === "soundWithScreen")
            return qsTr("Sound with the screen");
        if (overlay.soundAction === "soundHere")
            return qsTr("Sound here");
        if (overlay.soundAction === "soundNotSupported")
            return qsTr("Sound not supported");
        return qsTr("Mute");
    }

    readonly property string effectiveSoundToken: overlay.soundAction === "audioStream" && overlay.pillSoundAction.length > 0
        ? overlay.pillSoundAction
        : overlay.soundAction

    readonly property bool showTopSoundIndicator: overlay.mutedLocally
        || overlay.effectiveSoundToken === "unmute"
        || overlay.effectiveSoundToken === "soundWithScreen"
        || overlay.effectiveSoundToken === "soundHere"

    readonly property string topSoundIndicatorLabel: overlay.mutedLocally
        ? qsTr("Muted")
        : overlay.effectiveSoundToken === "unmute" ? qsTr("Unmute")
        : overlay.effectiveSoundToken === "soundWithScreen" ? qsTr("Sound with the screen")
        : overlay.effectiveSoundToken === "soundHere" ? qsTr("Sound here")
        : overlay.soundButtonLabel

    readonly property string diagnosticMessage: {
        if (overlay.diagnosticCode === "high_packet_loss")
            return qsTr("High packet loss detected. Lowering bitrate can steady the picture.");
        if (overlay.diagnosticCode === "stream_stalled")
            return qsTr("Picture stalled. Reconnect or lower bitrate in Video stream.");
        if (overlay.diagnosticCode === "cannot_capture")
            return qsTr("The PC cannot capture this display right now.");
        return "";
    }

    readonly property string diagnosticButtonLabel: {
        if (overlay.diagnosticAction === 1)
            return qsTr("Open Video stream");
        if (overlay.diagnosticAction === 2)
            return qsTr("Reconnect");
        return qsTr("Video stream");
    }

    signal dismissed()
    signal leaveStreamRequested()
    signal closeAppRequested()
    signal forceCloseRequested()
    signal toggleTelemetryRequested()
    signal soundActionRequested()
    signal openAudioStreamRequested()
    signal toggleFullscreenRequested()
    signal toggleInputModeRequested()
    signal togglePointerLockRequested()
    signal openQuickSettingsRequested()
    signal openVirtualKeyboardRequested()
    signal openDestinationRequested()
    signal openRosterRequested()
    signal diagnosticFixRequested(int actionCode)
    signal syncClipboardRequested()
    signal specialKeyRequested(string keyToken)
    signal switchAppRequested(string appId)

    function focusControl(token) {
        if (token === "video" && quickSettingsBtn.visible)
            quickSettingsBtn.forceActiveFocus(Qt.TabFocusReason);
        else if (token === "sound" && soundBtn.visible)
            soundBtn.forceActiveFocus(Qt.TabFocusReason);
        else if (token === "roster" && viewersBtn.visible)
            viewersBtn.forceActiveFocus(Qt.TabFocusReason);
        else if (token === "keyboard" && oskBtn.visible)
            oskBtn.forceActiveFocus(Qt.TabFocusReason);
        else if (token === "destination" && moveScreenBtn.visible)
            moveScreenBtn.forceActiveFocus(Qt.TabFocusReason);
        else if (token === "closeApp" && closeAppBtn.visible)
            closeAppBtn.forceActiveFocus(Qt.TabFocusReason);
        else if (token === "leave" && leaveStreamBtn.visible)
            leaveStreamBtn.forceActiveFocus(Qt.TabFocusReason);
        else
            resumeBtn.forceActiveFocus(Qt.TabFocusReason);
    }

    function summon(focusBar) {
        overlay.overlayOpen = true;
        if (focusBar)
            resumeBtn.forceActiveFocus(Qt.TabFocusReason);
        overlay.restartAutoHide();
    }

    function dismiss() {
        autoHideTimer.stop();
        if (!overlay.overlayOpen)
            return;
        overlay.overlayOpen = false;
        overlay.dismissed();
    }

    function restartAutoHide() {
        if (overlay.overlayOpen && !overlay.interactionActive)
            autoHideTimer.restart();
        else
            autoHideTimer.stop();
    }

    onInteractionActiveChanged: overlay.restartAutoHide()

    opacity: overlay.overlayOpen ? 1.0 : 0.0
    visible: opacity > 0.0
    enabled: overlay.overlayOpen

    Behavior on opacity {
        NumberAnimation {
            duration: Tokens.reducedMotion ? 0 : Tokens.durFast
            easing.type: Easing.OutCubic
        }
    }

    Timer {
        id: autoHideTimer
        interval: overlay.autoHideIntervalMs
        repeat: false
        onTriggered: overlay.dismiss()
    }

    // ── Soft top edge scrim + title bar ──────────────────────────────────────
    Rectangle {
        id: topScrim
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: Tokens.s24 + Tokens.s12
        gradient: Gradient {
            GradientStop { position: 0.0; color: Theme.playOverlayScrim }
            GradientStop { position: 1.0; color: "transparent" }
        }
    }

    Item {
        id: topBar
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: Tokens.s24

        HoverHandler { id: topBarHover }

        // Eat clicks on the top bar so they don't fall through to the picture.
        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.LeftButton
            onClicked: overlay.restartAutoHide()
        }

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: Tokens.s8
            anchors.rightMargin: Tokens.s6
            spacing: Tokens.s4

            Text {
                id: topTitleLabel
                text: overlay.titleText
                font.pixelSize: Tokens.textBody
                font.weight: Font.DemiBold
                color: Theme.playPillText
                elide: Text.ElideRight
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignVCenter
            }

            // Quiet top-bar mode & sound status indicators when relevant.
            Kit.DarkCinemaButton {
                id: modeSwitchBtn
                objectName: "playOverlayModeButton"
                surface: "ghost"
                text: overlay.sessionInputMode === "desktop" ? qsTr("Desktop mode") : qsTr("Game mode")
                active: overlay.sessionInputMode === "desktop"
                onClicked: overlay.toggleInputModeRequested()
            }

            Kit.DarkCinemaButton {
                id: topRosterBadge
                objectName: "playOverlayRosterButton"
                surface: "ghost"
                visible: overlay.multiStream
                text: overlay.myInputPolicyLabel.length > 0
                      ? qsTr("%1 · %2").arg(qsTr("%n viewers", "", Math.max(1, overlay.activeViewerCount)))
                                       .arg(overlay.myInputPolicyLabel)
                      : qsTr("%n viewers", "", Math.max(1, overlay.activeViewerCount))
                onClicked: overlay.openRosterRequested()
            }

            Kit.DarkCinemaButton {
                id: topSoundIndicator
                objectName: "playOverlayTopSoundIndicator"
                surface: "ghost"
                visible: overlay.showTopSoundIndicator
                text: overlay.topSoundIndicatorLabel
                onClicked: {
                    if (overlay.soundAction === "audioStream")
                        overlay.openAudioStreamRequested();
                    else
                        overlay.soundActionRequested();
                }
            }

            Kit.DarkCinemaButton {
                id: closeOverlayBtn
                surface: "ghost"
                implicitWidth: Tokens.minTouch
                leftPadding: Tokens.s0
                rightPadding: Tokens.s0
                labelPixelSize: Tokens.textHeading
                boldLabel: false
                text: "×"
                Accessible.name: qsTr("Resume")
                onClicked: overlay.dismiss()
            }
        }
    }

    // ── Soft bottom edge scrim + floating video-player command bar ───────────
    Rectangle {
        id: bottomScrim
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        height: Tokens.s24 * 2
        gradient: Gradient {
            GradientStop { position: 0.0; color: "transparent" }
            GradientStop { position: 1.0; color: Theme.playOverlayScrim }
        }
    }

    Rectangle {
        id: commandBar
        anchors.bottom: parent.bottom
        anchors.bottomMargin: Tokens.s8
        anchors.horizontalCenter: parent.horizontalCenter
        width: Math.min(commandCol.implicitWidth + Tokens.s6,
                        Math.max(Tokens.cardMinWidth, parent.width - Tokens.s16))
        height: commandCol.implicitHeight + Tokens.s4
        radius: Tokens.radiusFloating
        color: Theme.playPillSurface
        border.width: Theme.contrastThemeActive ? 2 : 1
        border.color: Theme.playPillBorder

        HoverHandler { id: bottomBarHover }

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.LeftButton
            onClicked: overlay.restartAutoHide()
        }

        layer.enabled: overlay.overlayOpen && !Theme.contrastThemeActive
        layer.effect: MultiEffect {
            shadowEnabled: true
            shadowBlur: Theme.contrastThemeActive ? 0.0 : Math.min(1.0, Theme.shadowOverlayBlur / 64.0)
            shadowVerticalOffset: Theme.shadowOverlayY
            shadowColor: Theme.shadowOverlayColor
        }

        ColumnLayout {
            id: commandCol
            anchors.centerIn: parent
            width: Math.min(implicitWidth, Math.max(0, commandBar.width - Tokens.s6))
            spacing: Tokens.s2

            // Single-fix StreamDiagnostics banner when a live issue is detected.
            Rectangle {
                id: diagnosticBanner
                objectName: "playOverlayDiagnosticBanner"
                visible: overlay.diagnosticMessage.length > 0
                Layout.fillWidth: true
                implicitHeight: diagRow.implicitHeight + Tokens.s3
                radius: Tokens.radiusTile
                color: Theme.playPillErrorFill
                border.width: 1
                border.color: Theme.playPillError

                RowLayout {
                    id: diagRow
                    anchors.fill: parent
                    anchors.leftMargin: Tokens.s4
                    anchors.rightMargin: Tokens.s3
                    spacing: Tokens.s3

                    Text {
                        Layout.fillWidth: true
                        text: overlay.diagnosticMessage
                        font.pixelSize: Tokens.textDetail
                        color: Theme.playPillText
                        wrapMode: Text.WordWrap
                    }

                    Kit.DarkCinemaButton {
                        surface: "ghost"
                        text: overlay.diagnosticButtonLabel
                        active: true
                        onClicked: overlay.diagnosticFixRequested(overlay.diagnosticAction)
                    }
                }
            }

            // D-99 clipped horizontal Switch app strip (ListView prevents unbounded overflow).
            RowLayout {
                id: switchAppStrip
                visible: overlay.switchableApps && overlay.switchableApps.length > 1
                Layout.fillWidth: true
                spacing: Tokens.s2

                Text {
                    text: qsTr("Switch app")
                    font.pixelSize: Tokens.textCaption
                    color: Theme.playPillMuted
                    Layout.alignment: Qt.AlignVCenter
                }

                ListView {
                    id: switchAppList
                    objectName: "playOverlaySwitchAppList"
                    Layout.fillWidth: true
                    implicitHeight: Tokens.minTouch
                    orientation: ListView.Horizontal
                    spacing: Tokens.s2
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    model: overlay.switchableApps
                    delegate: Kit.DarkCinemaButton {
                        id: switchAppBtn
                        required property var modelData
                        readonly property string itemAppId: String(switchAppBtn.modelData.id || "")
                        surface: "ghost"
                        text: String(switchAppBtn.modelData.name || switchAppBtn.modelData.id || "")
                        active: switchAppBtn.itemAppId.length > 0 && switchAppBtn.itemAppId === overlay.currentAppId
                        onClicked: {
                            if (switchAppBtn.itemAppId.length > 0)
                                overlay.switchAppRequested(switchAppBtn.itemAppId);
                        }
                    }
                }
            }

            Flow {
                id: commandFlow
                Layout.fillWidth: true
                spacing: Tokens.s2

                Kit.DarkCinemaButton {
                    id: resumeBtn
                    objectName: "playOverlayResumeButton"
                    surface: "ghost"
                    text: qsTr("Resume")
                    onClicked: overlay.dismiss()
                }

                Kit.DarkCinemaButton {
                    id: leaveStreamBtn
                    objectName: "playOverlayLeaveStreamButton"
                    surface: "ghost"
                    text: qsTr("Leave stream")
                    onClicked: overlay.leaveStreamRequested()
                }

                Kit.DarkCinemaButton {
                    id: closeAppBtn
                    objectName: "playOverlayCloseAppButton"
                    surface: "ghost"
                    visible: overlay.showCloseApp && !overlay.appStillRunning
                    text: qsTr("Close app")
                    onClicked: overlay.closeAppRequested()
                }

                Kit.DarkCinemaButton {
                    id: forceCloseBtn
                    objectName: "playOverlayForceCloseButton"
                    surface: "ghost"
                    visible: overlay.showCloseApp && overlay.appStillRunning
                    text: qsTr("Force close")
                    destructive: true
                    onClicked: overlay.forceCloseRequested()
                }

                Kit.DarkCinemaButton {
                    id: quickSettingsBtn
                    objectName: "playOverlayQuickSettingsButton"
                    surface: "ghost"
                    text: qsTr("Video stream")
                    onClicked: overlay.openQuickSettingsRequested()
                }

                Kit.DarkCinemaButton {
                    id: telemetryBtn
                    objectName: "playOverlayTelemetryButton"
                    surface: "ghost"
                    text: overlay.telemetryMode === "compact" ? qsTr("Stats: Compact")
                        : overlay.telemetryMode === "full" ? qsTr("Stats: Full")
                        : qsTr("Telemetry")
                    active: overlay.telemetryEnabled || overlay.telemetryMode !== "off"
                    Accessible.checkable: true
                    Accessible.checked: overlay.telemetryEnabled || overlay.telemetryMode !== "off"
                    onClicked: overlay.toggleTelemetryRequested()
                }

                Kit.DarkCinemaButton {
                    id: soundBtn
                    objectName: "playOverlaySoundButton"
                    surface: "ghost"
                    visible: overlay.soundAction !== "none"
                    enabled: overlay.soundAction !== "soundNotSupported"
                    text: overlay.soundButtonLabel
                    onClicked: {
                        if (overlay.soundAction === "audioStream")
                            overlay.openAudioStreamRequested();
                        else
                            overlay.soundActionRequested();
                    }
                }

                Kit.DarkCinemaButton {
                    id: pointerLockBtn
                    objectName: "playOverlayPointerLockButton"
                    surface: "ghost"
                    visible: overlay.sessionInputMode === "game"
                    text: overlay.pointerLocked ? qsTr("Unlock pointer") : qsTr("Lock pointer")
                    active: overlay.pointerLocked
                    onClicked: overlay.togglePointerLockRequested()
                }

                Kit.DarkCinemaButton {
                    id: oskBtn
                    objectName: "playOverlayKeyboardButton"
                    surface: "ghost"
                    visible: overlay.sessionInputMode === "desktop"
                    text: qsTr("Keyboard")
                    onClicked: overlay.openVirtualKeyboardRequested()
                }

                Kit.DarkCinemaButton {
                    id: clipBtn
                    objectName: "playOverlayClipboardButton"
                    surface: "ghost"
                    visible: overlay.sessionInputMode === "desktop" && overlay.canSyncClipboard
                    text: qsTr("Send clipboard")
                    onClicked: overlay.syncClipboardRequested()
                }

                Kit.DarkCinemaButton {
                    id: moveScreenBtn
                    objectName: "playOverlayMoveDestinationButton"
                    surface: "ghost"
                    visible: overlay.canMoveDestination
                    text: qsTr("Move screen to…")
                    onClicked: overlay.openDestinationRequested()
                }

                Kit.DarkCinemaButton {
                    id: viewersBtn
                    surface: "ghost"
                    visible: overlay.multiStream
                    text: qsTr("Viewers")
                    onClicked: overlay.openRosterRequested()
                }

                Kit.DarkCinemaButton {
                    id: altTabBtn
                    surface: "ghost"
                    visible: overlay.sessionInputMode === "desktop"
                    text: qsTr("Alt+Tab")
                    onClicked: overlay.specialKeyRequested("altTab")
                }

                Kit.DarkCinemaButton {
                    id: winKeyBtn
                    surface: "ghost"
                    visible: overlay.sessionInputMode === "desktop"
                    text: qsTr("Win")
                    onClicked: overlay.specialKeyRequested("win")
                }

                Kit.DarkCinemaButton {
                    id: ctrlAltDelBtn
                    surface: "ghost"
                    visible: overlay.sessionInputMode === "desktop"
                    text: qsTr("Ctrl+Alt+Del")
                    onClicked: overlay.specialKeyRequested("ctrlAltDel")
                }

                Kit.DarkCinemaButton {
                    id: escKeyBtn
                    surface: "ghost"
                    visible: overlay.sessionInputMode === "desktop"
                    text: qsTr("Esc")
                    onClicked: overlay.specialKeyRequested("esc")
                }

                Kit.DarkCinemaButton {
                    id: showDesktopBtn
                    surface: "ghost"
                    visible: overlay.sessionInputMode === "desktop"
                    text: qsTr("Show desktop")
                    onClicked: overlay.specialKeyRequested("showDesktop")
                }

                Kit.DarkCinemaButton {
                    id: altF4Btn
                    surface: "ghost"
                    visible: overlay.sessionInputMode === "desktop"
                    text: qsTr("Alt+F4")
                    onClicked: overlay.specialKeyRequested("altF4")
                }

                Kit.DarkCinemaButton {
                    id: taskMgrBtn
                    surface: "ghost"
                    visible: overlay.sessionInputMode === "desktop"
                    text: qsTr("Task Manager")
                    onClicked: overlay.specialKeyRequested("ctrlShiftEsc")
                }

                Kit.DarkCinemaButton {
                    id: guideBtn
                    surface: "ghost"
                    text: qsTr("Send Guide")
                    onClicked: overlay.specialKeyRequested("guide")
                }

                Kit.DarkCinemaButton {
                    id: fullscreenBtn
                    objectName: "playOverlayFullscreenButton"
                    surface: "ghost"
                    text: overlay.isFullScreen ? qsTr("Exit full screen") : qsTr("Full screen")
                    shortcutHint: "F11"
                    onClicked: overlay.toggleFullscreenRequested()
                }
            }
        }
    }
}
