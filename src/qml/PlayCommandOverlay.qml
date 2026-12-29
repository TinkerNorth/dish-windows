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
import QtQuick.Controls
import QtQuick.Effects
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face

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

    component OverlayButton: AbstractButton {
        id: btn

        property bool activeState: false
        property bool destructive: false
        property string shortcutHint: ""

        leftPadding: Tokens.s5
        rightPadding: Tokens.s5
        topPadding: Tokens.s2
        bottomPadding: Tokens.s2
        implicitHeight: Math.max(Tokens.minTouch,
                                 btnRow.implicitHeight + btn.topPadding + btn.bottomPadding)
        hoverEnabled: true
        focusPolicy: Qt.StrongFocus

        Accessible.role: Accessible.Button
        Accessible.name: btn.text

        onHoveredChanged: {
            if (btn.hovered)
                overlay.restartAutoHide();
        }
        onActiveFocusChanged: {
            if (btn.activeFocus)
                overlay.restartAutoHide();
        }

        background: Item {
            Rectangle {
                anchors.fill: parent
                radius: Tokens.radiusButton
                color: !btn.enabled ? "transparent"
                     : btn.destructive && btn.hovered ? Theme.playPillErrorFill
                     : btn.activeState ? Theme.playPillActiveFill
                     : btn.hovered ? Theme.playPillHover
                     : "transparent"
                border.width: btn.activeState || btn.destructive || Theme.contrastThemeActive ? 1 : 0
                border.color: btn.destructive ? Theme.playPillError
                            : btn.activeState ? Theme.playPillPrimary
                            : Theme.playPillBorder
            }
            Face.FocusFace {
                anchors.fill: parent
                active: btn.visualFocus
                cornerRadius: Tokens.radiusButton
                contrastThemeActive: Theme.contrastThemeActive
                ringColor: Theme.playPillText
                innerColor: Theme.playPillSurface
            }
        }

        contentItem: RowLayout {
            id: btnRow
            spacing: Tokens.s2

            Text {
                text: btn.text
                font.pixelSize: Tokens.textDetail
                font.weight: Font.DemiBold
                color: !btn.enabled ? Theme.playPillDisabled
                     : btn.destructive ? Theme.playPillError
                     : btn.activeState ? Theme.playPillPrimary
                     : Theme.playPillText
                elide: Text.ElideRight
                verticalAlignment: Text.AlignVCenter
            }

            Text {
                visible: btn.shortcutHint.length > 0
                text: btn.shortcutHint
                font.family: Tokens.monoFamily
                font.pixelSize: Tokens.textMonoDetail
                color: Theme.playPillMuted
                verticalAlignment: Text.AlignVCenter
                Accessible.ignored: true
            }
        }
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
            OverlayButton {
                id: modeSwitchBtn
                objectName: "playOverlayModeButton"
                text: overlay.sessionInputMode === "desktop" ? qsTr("Desktop mode") : qsTr("Game mode")
                activeState: overlay.sessionInputMode === "desktop"
                onClicked: overlay.toggleInputModeRequested()
            }

            OverlayButton {
                id: topRosterBadge
                objectName: "playOverlayRosterButton"
                visible: overlay.multiStream
                text: overlay.myInputPolicyLabel.length > 0
                      ? qsTr("%1 · %2").arg(qsTr("%n viewers", "", Math.max(1, overlay.activeViewerCount)))
                                       .arg(overlay.myInputPolicyLabel)
                      : qsTr("%n viewers", "", Math.max(1, overlay.activeViewerCount))
                onClicked: overlay.openRosterRequested()
            }

            OverlayButton {
                id: topSoundIndicator
                objectName: "playOverlayTopSoundIndicator"
                visible: overlay.showTopSoundIndicator
                text: overlay.topSoundIndicatorLabel
                onClicked: {
                    if (overlay.soundAction === "audioStream")
                        overlay.openAudioStreamRequested();
                    else
                        overlay.soundActionRequested();
                }
            }

            AbstractButton {
                id: closeOverlayBtn
                implicitWidth: Tokens.minTouch
                implicitHeight: Tokens.minTouch
                hoverEnabled: true
                focusPolicy: Qt.StrongFocus

                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Resume")

                onClicked: overlay.dismiss()

                background: Item {
                    Rectangle {
                        anchors.fill: parent
                        radius: Tokens.radiusButton
                        color: closeOverlayBtn.hovered ? Theme.playPillHover : "transparent"
                    }
                    Face.FocusFace {
                        anchors.fill: parent
                        active: closeOverlayBtn.visualFocus
                        cornerRadius: Tokens.radiusButton
                        contrastThemeActive: Theme.contrastThemeActive
                        ringColor: Theme.playPillText
                        innerColor: Theme.playPillSurface
                    }
                }

                contentItem: Text {
                    text: "×"
                    font.pixelSize: Tokens.textHeading
                    color: Theme.playPillText
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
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

                    OverlayButton {
                        text: overlay.diagnosticButtonLabel
                        activeState: true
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
                    delegate: OverlayButton {
                        id: switchAppBtn
                        required property var modelData
                        readonly property string itemAppId: String(switchAppBtn.modelData.id || "")
                        text: String(switchAppBtn.modelData.name || switchAppBtn.modelData.id || "")
                        activeState: switchAppBtn.itemAppId.length > 0 && switchAppBtn.itemAppId === overlay.currentAppId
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

                OverlayButton {
                    id: resumeBtn
                    objectName: "playOverlayResumeButton"
                    text: qsTr("Resume")
                    onClicked: overlay.dismiss()
                }

                OverlayButton {
                    id: leaveStreamBtn
                    objectName: "playOverlayLeaveStreamButton"
                    text: qsTr("Leave stream")
                    onClicked: overlay.leaveStreamRequested()
                }

                OverlayButton {
                    id: closeAppBtn
                    objectName: "playOverlayCloseAppButton"
                    visible: overlay.showCloseApp && !overlay.appStillRunning
                    text: qsTr("Close app")
                    onClicked: overlay.closeAppRequested()
                }

                OverlayButton {
                    id: forceCloseBtn
                    objectName: "playOverlayForceCloseButton"
                    visible: overlay.showCloseApp && overlay.appStillRunning
                    text: qsTr("Force close")
                    destructive: true
                    onClicked: overlay.forceCloseRequested()
                }

                OverlayButton {
                    id: quickSettingsBtn
                    objectName: "playOverlayQuickSettingsButton"
                    text: qsTr("Video stream")
                    onClicked: overlay.openQuickSettingsRequested()
                }

                OverlayButton {
                    id: telemetryBtn
                    objectName: "playOverlayTelemetryButton"
                    text: overlay.telemetryMode === "compact" ? qsTr("Stats: Compact")
                        : overlay.telemetryMode === "full" ? qsTr("Stats: Full")
                        : qsTr("Telemetry")
                    activeState: overlay.telemetryEnabled || overlay.telemetryMode !== "off"
                    Accessible.checkable: true
                    Accessible.checked: overlay.telemetryEnabled || overlay.telemetryMode !== "off"
                    onClicked: overlay.toggleTelemetryRequested()
                }

                OverlayButton {
                    id: soundBtn
                    objectName: "playOverlaySoundButton"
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

                OverlayButton {
                    id: pointerLockBtn
                    objectName: "playOverlayPointerLockButton"
                    visible: overlay.sessionInputMode === "game"
                    text: overlay.pointerLocked ? qsTr("Unlock pointer") : qsTr("Lock pointer")
                    activeState: overlay.pointerLocked
                    onClicked: overlay.togglePointerLockRequested()
                }

                OverlayButton {
                    id: oskBtn
                    objectName: "playOverlayKeyboardButton"
                    visible: overlay.sessionInputMode === "desktop"
                    text: qsTr("Keyboard")
                    onClicked: overlay.openVirtualKeyboardRequested()
                }

                OverlayButton {
                    id: clipBtn
                    objectName: "playOverlayClipboardButton"
                    visible: overlay.sessionInputMode === "desktop" && overlay.canSyncClipboard
                    text: qsTr("Send clipboard")
                    onClicked: overlay.syncClipboardRequested()
                }

                OverlayButton {
                    id: moveScreenBtn
                    objectName: "playOverlayMoveDestinationButton"
                    visible: overlay.canMoveDestination
                    text: qsTr("Move screen to…")
                    onClicked: overlay.openDestinationRequested()
                }

                OverlayButton {
                    id: viewersBtn
                    visible: overlay.multiStream
                    text: qsTr("Viewers")
                    onClicked: overlay.openRosterRequested()
                }

                OverlayButton {
                    id: altTabBtn
                    visible: overlay.sessionInputMode === "desktop"
                    text: qsTr("Alt+Tab")
                    onClicked: overlay.specialKeyRequested("altTab")
                }

                OverlayButton {
                    id: winKeyBtn
                    visible: overlay.sessionInputMode === "desktop"
                    text: qsTr("Win")
                    onClicked: overlay.specialKeyRequested("win")
                }

                OverlayButton {
                    id: ctrlAltDelBtn
                    visible: overlay.sessionInputMode === "desktop"
                    text: qsTr("Ctrl+Alt+Del")
                    onClicked: overlay.specialKeyRequested("ctrlAltDel")
                }

                OverlayButton {
                    id: escKeyBtn
                    visible: overlay.sessionInputMode === "desktop"
                    text: qsTr("Esc")
                    onClicked: overlay.specialKeyRequested("esc")
                }

                OverlayButton {
                    id: showDesktopBtn
                    visible: overlay.sessionInputMode === "desktop"
                    text: qsTr("Show desktop")
                    onClicked: overlay.specialKeyRequested("showDesktop")
                }

                OverlayButton {
                    id: altF4Btn
                    visible: overlay.sessionInputMode === "desktop"
                    text: qsTr("Alt+F4")
                    onClicked: overlay.specialKeyRequested("altF4")
                }

                OverlayButton {
                    id: taskMgrBtn
                    visible: overlay.sessionInputMode === "desktop"
                    text: qsTr("Task Manager")
                    onClicked: overlay.specialKeyRequested("ctrlShiftEsc")
                }

                OverlayButton {
                    id: guideBtn
                    text: qsTr("Send Guide")
                    onClicked: overlay.specialKeyRequested("guide")
                }

                OverlayButton {
                    id: fullscreenBtn
                    objectName: "playOverlayFullscreenButton"
                    text: overlay.isFullScreen ? qsTr("Exit full screen") : qsTr("Full screen")
                    shortcutHint: "F11"
                    onClicked: overlay.toggleFullscreenRequested()
                }
            }
        }
    }
}
