// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The Settings destination: canonical 9-section Dish 1.0 taxonomy (D-72) in
// fixed order across narrow (1 column) and wide (2 columns: sections 1-5 left,
// sections 6-9 right so About and Support Dish always lands last).

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

Kit.Page {
    id: settingsPage
    title: qsTr("Settings")

    readonly property string headerTitle: qsTr("Settings")

    // Order is load-bearing: an option's index IS its App.settings.themeMode value.
    readonly property var themeOptions: [qsTr("Light"), qsTr("Dark"), qsTr("System")]
    readonly property var layoutOptions: [qsTr("Auto"), qsTr("Desktop"), qsTr("Handheld")]
    readonly property var layoutTokens: ["auto", "desktop", "handheld"]
    readonly property var telemetryHudOptions: [qsTr("Off"), qsTr("Compact"), qsTr("Full")]
    readonly property var telemetryHudTokens: ["off", "compact", "full"]
    readonly property var clipboardSyncOptions: [qsTr("Off"), qsTr("Manual"), qsTr("Auto")]
    readonly property var clipboardSyncTokens: ["off", "manual", "auto"]
    readonly property var scaleOptions: [qsTr("100%"), qsTr("110%"), qsTr("125%"), qsTr("150%")]
    readonly property var scaleValues: [1.0, 1.1, 1.25, 1.5]
    readonly property string lightbarOn: qsTr("Follow game")
    readonly property string lightbarOff: qsTr("Off")
    // Order is load-bearing: an option's index IS its App.settings.keepAwakeMode value.
    readonly property var keepAwakeOptions: [qsTr("Never"), qsTr("While playing"), qsTr("While connected")]

    readonly property string currentScaleOption: {
        let bestIdx = 0;
        let bestDiff = 99.0;
        for (let i = 0; i < settingsPage.scaleValues.length; ++i) {
            const diff = Math.abs(App.uiScale - settingsPage.scaleValues[i]);
            if (diff < bestDiff) {
                bestDiff = diff;
                bestIdx = i;
            }
        }
        return settingsPage.scaleOptions[bestIdx];
    }

    readonly property var shortcutRows: [
        { "keys": "Ctrl+1–4", "action": qsTr("Switch between Home, Controllers, Connections, and Settings") },
        { "keys": "Ctrl+N", "action": qsTr("Open Setup") },
        { "keys": "Ctrl+,", "action": qsTr("Open Settings") },
        { "keys": "F5 / Ctrl+R", "action": qsTr("Scan for PCs") },
        { "keys": "F6 / Shift+F6", "action": qsTr("Move focus between rail, header, and page") },
        { "keys": "Alt+Left / Backspace", "action": qsTr("Go back from a detail page") },
        { "keys": "Shift+F10 / Menu", "action": qsTr("Open the focused card’s context menu") }
    ]

    // ── Updates ──────────────────────────────────────────────────────────────
    readonly property string updateStatusText: {
        switch (App.updates.updatePhase) {
        case "disabled":
            return qsTr("Automatic update checks are off.");
        case "checking":
            return qsTr("Checking for updates…");
        case "available":
            return qsTr("Dish %1 is available.").arg(App.updates.updateVersion);
        case "downloading":
            return qsTr("Downloading Dish %1…").arg(App.updates.updateVersion);
        case "verifying":
            return qsTr("Verifying download…");
        case "ready":
            return qsTr("Dish %1 is ready to install.").arg(App.updates.updateVersion);
        case "failed":
            return settingsPage.updateFailureText;
        case "upToDate":
            return qsTr("You're on the latest version.");
        default:
            return qsTr("No update information yet.");
        }
    }

    readonly property string updateFailureText: {
        switch (App.updates.updateErrorToken) {
        case "offline":
            return qsTr("You're offline. Dish will retry automatically.");
        case "applyFailed":
            return qsTr("The update could not be applied automatically. Download it from the releases page.");
        case "corrupt":
            return qsTr("The download didn't verify. Dish will try again.");
        case "diskFull":
            return qsTr("There isn't enough disk space for the update. Dish will try again.");
        default:
            return qsTr("The update check failed. Dish will retry automatically.");
        }
    }

    readonly property string lastCheckText: {
        const checked = App.updates.updateLastCheck;
        if (!checked || isNaN(checked.getTime()))
            return qsTr("never");
        return Qt.formatDateTime(checked, Locale.ShortFormat);
    }

    // ── Controller database ──────────────────────────────────────────────────
    readonly property string controllerDbText: {
        const db = App.diagnostics.controllerDb;
        if (db.checking)
            return qsTr("Checking for controller updates…");
        if (db.lastCheckAtMs <= 0)
            return qsTr("Controller list v%1 · last checked %2").arg(db.activeVersion).arg(qsTr("never"));
        const checked = Qt.formatDateTime(new Date(db.lastCheckAtMs), Locale.ShortFormat);
        return qsTr("Controller list v%1 · last checked %2: %3").arg(db.activeVersion).arg(checked)
                                                                .arg(dbWords.resultText(db.lastCheckResult));
    }

    ControllerDbVocabulary { id: dbWords }

    property var hostShellApi: null
    readonly property var shellView: StackView.view
    readonly property var shellApi: settingsPage.hostShellApi
        ? settingsPage.hostShellApi
        : (settingsPage.shellView ? settingsPage.shellView.shellApi : null)
    // D-080: textScale-aware 2-column threshold against actual content width;
    // 1-column caps at contentMaxReading (680), 2-column at contentMaxGrid (1440).
    readonly property bool twoColumns:
        settingsPage.availableWidth >= Math.round(920 * Tokens.textScale)
    readonly property bool stackCardControls:
        (settingsPage.twoColumns ? (settingsGrid.width - Tokens.pagePadding) / 2
                                   : settingsGrid.width) < Math.round(480 * Tokens.textScale)

    function pushDetail(file, title) {
        if (settingsPage.shellApi) {
            settingsPage.shellApi.pushDetail(Qt.resolvedUrl(file), title);
        } else if (settingsPage.shellView) {
            settingsPage.shellView.push(Qt.resolvedUrl(file));
        }
    }

    onVisibleChanged: {
        if (settingsPage.visible) {
            App.setup.refreshBluetoothState();
            App.settings.refreshStartWithWindows();
            App.streamSettings.refreshDisplayProbe();
        }
    }

    Component.onCompleted: {
        App.setup.refreshBluetoothState();
        App.settings.refreshStartWithWindows();
        App.streamSettings.refreshDisplayProbe();
    }

    GridLayout {
        id: settingsGrid
        width: Math.min(settingsPage.twoColumns ? Tokens.contentMaxGrid : Tokens.contentMaxReading,
                        parent ? parent.width : Tokens.contentMaxReading)
        columns: settingsPage.twoColumns ? 2 : 1
        columnSpacing: Tokens.pagePadding
        rowSpacing: Tokens.pagePadding

        // ── Left column (Sections 1–5) ───────────────────────────────────────
        ColumnLayout {
            Layout.fillWidth: true
            Layout.preferredWidth: 1
            Layout.alignment: Qt.AlignTop
            spacing: Tokens.s8

            // ── 1. This device ───────────────────────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("This device") }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: ColumnLayout {
                        spacing: Tokens.s3

                        Label {
                            text: qsTr("Device name")
                            color: Theme.onSurface
                            font.pixelSize: Tokens.textBase
                            font.weight: Font.DemiBold
                        }
                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Shown to PCs during pairing and live sessions.")
                            color: Theme.muted
                            font.pixelSize: Tokens.textDetail
                            wrapMode: Text.WordWrap
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s3

                            Kit.KitTextField {
                                id: deviceNameField
                                Layout.fillWidth: true
                                text: App.settings.deviceName
                                placeholderText: App.diagnostics.machineModel
                                Accessible.name: qsTr("Device name")
                                onEditingFinished: App.settings.setDeviceName(deviceNameField.text)
                            }
                            Kit.OutlineButton {
                                size: Kit.DishButton.Small
                                text: qsTr("Save")
                                enabled: deviceNameField.text.trim() !== App.settings.deviceName
                                onClicked: App.settings.setDeviceName(deviceNameField.text)
                            }
                        }
                        Label {
                            Layout.fillWidth: true
                            text: qsTr("%1 · %2").arg(App.diagnostics.machineModel).arg(App.diagnostics.osVersion)
                            color: Theme.muted
                            font.family: Tokens.monoFamily
                            font.pixelSize: Tokens.textDetail
                            wrapMode: Text.WordWrap
                        }
                    }
                }
            }

            // ── 2. Appearance ────────────────────────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("Appearance") }

                Kit.Callout {
                    Layout.fillWidth: true
                    visible: Theme.contrastThemeActive
                    tone: Kit.Callout.Info
                    text: qsTr("A Windows Contrast Theme is active. Dish follows your Windows system colors and high-contrast borders.")
                }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: ColumnLayout {
                        spacing: Tokens.s0

                        Label {
                            text: qsTr("Theme")
                            color: Theme.onSurface
                            font.pixelSize: Tokens.textBase
                            font.weight: Font.DemiBold
                        }
                        Label {
                            Layout.fillWidth: true
                            Layout.topMargin: Tokens.s1
                            text: qsTr("Choose how Dish looks. System matches your Windows light or dark setting.")
                            color: Theme.muted
                            font.pixelSize: Tokens.textDetail
                            wrapMode: Text.WordWrap
                        }
                        Kit.SegmentedControl {
                            Layout.topMargin: Tokens.s5
                            options: settingsPage.themeOptions
                            value: settingsPage.themeOptions[App.settings.themeMode]
                            enabled: !Theme.contrastThemeActive
                            onPicked: (option) => App.settings.setThemeMode(settingsPage.themeOptions.indexOf(option))
                        }
                    }
                }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: ColumnLayout {
                        spacing: Tokens.s0

                        Label {
                            text: qsTr("UI scale")
                            color: Theme.onSurface
                            font.pixelSize: Tokens.textBase
                            font.weight: Font.DemiBold
                        }
                        Label {
                            Layout.fillWidth: true
                            Layout.topMargin: Tokens.s1
                            text: Tokens.osTextScale > 1.01
                                ? qsTr("Scales Dish text and controls on top of your Windows %1% text size setting.")
                                      .arg(Math.round(Tokens.osTextScale * 100))
                                : qsTr("Scale Dish text and controls for comfortable reading on this screen.")
                            color: Theme.muted
                            font.pixelSize: Tokens.textDetail
                            wrapMode: Text.WordWrap
                        }
                        Kit.SegmentedControl {
                            Layout.topMargin: Tokens.s5
                            options: settingsPage.scaleOptions
                            value: settingsPage.currentScaleOption
                            onPicked: (option) => {
                                const idx = settingsPage.scaleOptions.indexOf(option);
                                if (idx >= 0)
                                    App.setUiScale(settingsPage.scaleValues[idx]);
                            }
                        }
                    }
                }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: ColumnLayout {
                        spacing: Tokens.s0

                        Label {
                            text: qsTr("Layout")
                            color: Theme.onSurface
                            font.pixelSize: Tokens.textBase
                            font.weight: Font.DemiBold
                        }
                        Label {
                            Layout.fillWidth: true
                            Layout.topMargin: Tokens.s1
                            text: qsTr("Auto switches to Handheld layout on Windows gaming handhelds with built-in controls.")
                            color: Theme.muted
                            font.pixelSize: Tokens.textDetail
                            wrapMode: Text.WordWrap
                        }
                        Kit.SegmentedControl {
                            Layout.topMargin: Tokens.s5
                            options: settingsPage.layoutOptions
                            value: settingsPage.layoutOptions[Math.max(0, settingsPage.layoutTokens.indexOf(App.settings.layoutPreference))]
                            onPicked: (option) => {
                                const idx = settingsPage.layoutOptions.indexOf(option);
                                if (idx >= 0)
                                    App.settings.setLayoutPreference(settingsPage.layoutTokens[idx]);
                            }
                        }
                    }
                }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: ColumnLayout {
                        spacing: Tokens.s0

                        Label {
                            text: qsTr("Stream telemetry overlay")
                            color: Theme.onSurface
                            font.pixelSize: Tokens.textBase
                            font.weight: Font.DemiBold
                        }
                        Label {
                            Layout.fillWidth: true
                            Layout.topMargin: Tokens.s1
                            text: qsTr("Show compact or full live stream stats over the Play window.")
                            color: Theme.muted
                            font.pixelSize: Tokens.textDetail
                            wrapMode: Text.WordWrap
                        }
                        Kit.SegmentedControl {
                            Layout.topMargin: Tokens.s5
                            options: settingsPage.telemetryHudOptions
                            value: settingsPage.telemetryHudOptions[Math.max(0, settingsPage.telemetryHudTokens.indexOf(App.settings.telemetryHudMode))]
                            onPicked: (option) => {
                                const idx = settingsPage.telemetryHudOptions.indexOf(option);
                                if (idx >= 0)
                                    App.settings.setTelemetryHudMode(settingsPage.telemetryHudTokens[idx]);
                            }
                        }
                    }
                }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: ColumnLayout {
                        spacing: Tokens.s0

                        Label {
                            text: qsTr("Desktop mode clipboard sync")
                            color: Theme.onSurface
                            font.pixelSize: Tokens.textBase
                            font.weight: Font.DemiBold
                        }
                        Label {
                            Layout.fillWidth: true
                            Layout.topMargin: Tokens.s1
                            text: qsTr("Off by default. Choose Manual to send clipboard text on demand, or Auto during Desktop mode.")
                            color: Theme.muted
                            font.pixelSize: Tokens.textDetail
                            wrapMode: Text.WordWrap
                        }
                        Kit.SegmentedControl {
                            Layout.topMargin: Tokens.s5
                            options: settingsPage.clipboardSyncOptions
                            value: settingsPage.clipboardSyncOptions[Math.max(0, settingsPage.clipboardSyncTokens.indexOf(App.settings.clipboardSyncMode))]
                            onPicked: (option) => {
                                const idx = settingsPage.clipboardSyncOptions.indexOf(option);
                                if (idx >= 0)
                                    App.settings.setClipboardSyncMode(settingsPage.clipboardSyncTokens[idx]);
                            }
                        }
                    }
                }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: Kit.LabeledSwitch {
                        label: qsTr("Compact navigation rail")
                        description: qsTr("Keep the left rail collapsed to icons even in a wide window.")
                        checked: App.railCollapsed
                        onToggled: (checked) => App.setRailCollapsed(checked)
                    }
                }
            }

            // ── Streaming (D-103 global stream defaults) ─────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("Streaming") }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: StreamSettingsEditor {
                        id: globalStreamEditor
                        objectName: "globalStreamSettingsEditor"
                        tier: "global"
                        compact: settingsPage.stackCardControls
                        settingsMap: App.streamSettings.globalStreamSettings
                        autoDisplaySummary: App.streamSettings.autoDisplaySummary
                        onSaveRequested: function (nextOverrides) {
                            App.streamSettings.saveGlobalStreamSettings(nextOverrides);
                        }
                        onResetRequested: App.streamSettings.resetGlobalStreamSettings()
                    }
                }
            }

            // ── 3. Forwarded features (D-4: all 4 global switches) ───────────
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("Forwarded features") }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: ColumnLayout {
                        spacing: Tokens.s5

                        Kit.LabeledSwitch {
                            Layout.fillWidth: true
                            label: qsTr("Motion")
                            description: qsTr("Allow gyro and accelerometer forwarding when a controller and binding have it on.")
                            checked: App.controllers.motionForwardingEnabled
                            onToggled: (checked) => App.controllers.motionForwardingEnabled = checked
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: 1
                            color: Theme.outlineSubtle
                        }

                        Kit.LabeledSwitch {
                            Layout.fillWidth: true
                            label: qsTr("Rumble")
                            description: qsTr("Allow host vibration and haptics when a controller and binding have it on.")
                            checked: App.controllers.rumbleForwardingEnabled
                            onToggled: (checked) => App.controllers.rumbleForwardingEnabled = checked
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: 1
                            color: Theme.outlineSubtle
                        }

                        Kit.LabeledSwitch {
                            Layout.fillWidth: true
                            label: qsTr("Touchpad")
                            description: qsTr("Allow touchpad and mouse-control forwarding for controllers that have a touchpad.")
                            checked: App.controllers.touchpadForwardingEnabled
                            onToggled: (checked) => App.controllers.touchpadForwardingEnabled = checked
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: 1
                            color: Theme.outlineSubtle
                        }

                        GridLayout {
                            Layout.fillWidth: true
                            columns: settingsPage.stackCardControls ? 1 : 2
                            columnSpacing: Tokens.s6
                            rowSpacing: Tokens.s3

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: Tokens.s1

                                Label {
                                    text: qsTr("Light bar")
                                    color: Theme.onSurface
                                    font.pixelSize: Tokens.textBase
                                    font.weight: Font.DemiBold
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("Follow game: the controller LED matches the host game. Off: leave the LED untouched.")
                                    color: Theme.muted
                                    font.pixelSize: Tokens.textDetail
                                    wrapMode: Text.WordWrap
                                }
                            }

                            Kit.ComboButton {
                                Layout.alignment: Qt.AlignVCenter
                                options: [settingsPage.lightbarOn, settingsPage.lightbarOff]
                                value: App.controllers.lightbarFollowGame ? settingsPage.lightbarOn
                                                              : settingsPage.lightbarOff
                                onPicked: (option) => App.controllers.lightbarFollowGame = option === settingsPage.lightbarOn
                            }
                        }
                    }
                }

                Label {
                    Layout.fillWidth: true
                    text: qsTr("Features only apply when your controller’s hardware supports them. Microphone and speaker are controlled per controller.")
                    color: Theme.muted
                    font.pixelSize: Tokens.textDetail
                    wrapMode: Text.WordWrap
                }
            }

            // ── 4. Power and screen ──────────────────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("Power and screen") }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: GridLayout {
                        columns: settingsPage.stackCardControls ? 1 : 2
                        columnSpacing: Tokens.s6
                        rowSpacing: Tokens.s3

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s1

                            Label {
                                text: qsTr("Keep the computer awake")
                                color: Theme.onSurface
                                font.pixelSize: Tokens.textBase
                                font.weight: Font.DemiBold
                            }
                            Label {
                                Layout.fillWidth: true
                                text: qsTr("While playing: hold only while a bound controller is being used. While connected: hold for as long as a controller is streaming, however long it sits still. On battery with Modern Standby, Windows ends wake holds 5 minutes after display sleep.")
                                color: Theme.muted
                                font.pixelSize: Tokens.textDetail
                                wrapMode: Text.WordWrap
                            }
                        }
                        Kit.ComboButton {
                            Layout.alignment: Qt.AlignVCenter
                            options: settingsPage.keepAwakeOptions
                            value: settingsPage.keepAwakeOptions[App.settings.keepAwakeMode]
                            onPicked: (option) => App.settings.setKeepAwakeMode(
                                          settingsPage.keepAwakeOptions.indexOf(option))
                        }
                    }
                }

                Kit.Card {
                    Layout.fillWidth: true
                    visible: App.settings.keepAwakeMode === 1
                    contentItem: Kit.SliderRow {
                        id: keepAwakeTimeout
                        label: qsTr("Let go after this much stillness")
                        minValue: 1
                        maxValue: 180
                        value: App.settings.keepAwakeTimeoutMinutes
                        valueText: qsTr("%1 min").arg(keepAwakeTimeout.displayValue)
                        onCommitted: (minutes) => App.settings.setKeepAwakeTimeoutMinutes(minutes)
                    }
                }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: Kit.LabeledSwitch {
                        label: qsTr("Keep the display awake too")
                        description: qsTr("Forwarding a controller needs the machine, not the screen, so this is off unless a game is being watched on this display.")
                        enabled: App.settings.keepAwakeMode !== 0
                        checked: App.settings.keepDisplayAwake
                        onToggled: (checked) => App.settings.setKeepDisplayAwake(checked)
                    }
                }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: Kit.LabeledSwitch {
                        label: qsTr("Start Dish when Windows starts")
                        description: App.settings.startWithWindowsBlocked
                            ? qsTr("Disabled in Windows Startup Apps. Re-enable Dish in Windows Settings › Apps › Startup.")
                            : qsTr("Starts Dish in the notification area when you sign in to Windows.")
                        checked: App.settings.startWithWindows
                        onToggled: (checked) => App.settings.setStartWithWindows(checked)
                    }
                }

                // Windows lid-sleep honesty callout (D-69, D-72): Microsoft's
                // PowerSetRequest is cleared when the user closes the lid.
                Kit.Callout {
                    Layout.fillWidth: true
                    tone: Kit.Callout.Info
                    text: qsTr("Closing the lid still puts the computer to sleep, the way the Windows power plan says. Keeping it awake only stops idle sleep, and Windows lets go of it when the lid closes. To keep streaming with the lid closed, change “When I close the lid” in Windows’ “Choose what closing the lid does”.")
                }
            }

            // ── 5. Platform and input ────────────────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("Platform and input") }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: Kit.LabeledSwitch {
                        label: qsTr("Swap virtual mouse sticks")
                        description: qsTr("By default in Desktop mode, the right stick moves the cursor and the left stick scrolls. Turn this on to swap them.")
                        checked: App.settings.virtualMouseSwapSticks
                        onToggled: (checked) => App.settings.setVirtualMouseSwapSticks(checked)
                    }
                }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: Kit.LabeledSwitch {
                        label: qsTr("Keep running in the background")
                        description: App.settings.trayAvailable
                            ? qsTr("Closing the window keeps controllers streaming. Quit from the tray icon.")
                            : qsTr("The notification area refused the icon, so closing the window quits Dish.")
                        enabled: App.settings.trayAvailable
                        checked: App.settings.runInBackground
                        onToggled: (checked) => App.settings.setRunInBackground(checked)
                    }
                }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: GridLayout {
                        columns: settingsPage.stackCardControls ? 1 : 2
                        columnSpacing: Tokens.s6
                        rowSpacing: Tokens.s3

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s1

                            Label {
                                text: qsTr("Bluetooth radio")
                                color: Theme.onSurface
                                font.pixelSize: Tokens.textBase
                                font.weight: Font.DemiBold
                            }
                            Label {
                                Layout.fillWidth: true
                                text: !App.setup.bluetoothPresent
                                      ? qsTr("No Bluetooth adapter detected on this PC.")
                                      : App.setup.bluetoothEnabled
                                        ? qsTr("Bluetooth is on. Pair wireless controllers in Windows Settings.")
                                        : qsTr("Bluetooth is turned off. Turn it on in Windows Settings to connect wireless controllers.")
                                color: Theme.muted
                                font.pixelSize: Tokens.textDetail
                                wrapMode: Text.WordWrap
                            }
                        }

                        Kit.OutlineButton {
                            visible: App.setup.bluetoothPresent
                            size: Kit.DishButton.Small
                            text: qsTr("Bluetooth settings")
                            Layout.alignment: Qt.AlignVCenter
                            onClicked: App.setup.openBluetoothSettings()
                        }
                    }
                }
            }
        }

        // ── Right column (Sections 6–9; About & Support Dish strictly LAST) ──
        ColumnLayout {
            Layout.fillWidth: true
            Layout.preferredWidth: 1
            Layout.alignment: Qt.AlignTop
            spacing: Tokens.s8

            // ── 6. Updates and controller database ───────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("Updates and controller database") }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: ColumnLayout {
                        spacing: Tokens.s4

                        Label {
                            Layout.fillWidth: true
                            text: settingsPage.updateStatusText
                            color: Theme.onSurface
                            font.pixelSize: Tokens.textBase
                            wrapMode: Text.WordWrap
                        }

                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Dish %1 · last checked %2").arg(App.appVersion)
                                  .arg(settingsPage.lastCheckText)
                            color: Theme.muted
                            font.family: Tokens.monoFamily
                            font.pixelSize: Tokens.textDetail
                            wrapMode: Text.WordWrap
                        }

                        Kit.Callout {
                            Layout.fillWidth: true
                            visible: App.updates.updateRequired
                            tone: Kit.Callout.Warning
                            text: qsTr("This version is no longer supported. Please update.")
                        }

                        Label {
                            Layout.fillWidth: true
                            visible: App.updates.updatePortable
                            text: qsTr("You're running the portable version. Get the new zip from the releases page.")
                            color: Theme.muted
                            font.pixelSize: Tokens.textDetail
                            wrapMode: Text.WordWrap
                        }

                        Flow {
                            Layout.fillWidth: true
                            spacing: Tokens.s4

                            Kit.OutlineButton {
                                size: Kit.DishButton.Small
                                text: qsTr("Check for updates")
                                enabled: App.updates.updateChecksEnabled
                                         && App.updates.updatePhase !== "checking"
                                onClicked: App.updates.checkForUpdatesNow()
                            }
                            Kit.LoadingSpinner {
                                visible: App.updates.updatePhase === "checking"
                                running: App.updates.updatePhase === "checking"
                            }
                            Kit.KitButton {
                                visible: App.updates.updatePhase === "available" && !App.updates.updateAutoDownload
                                         && !App.updates.updatePortable
                                size: Kit.DishButton.Small
                                text: qsTr("Download update")
                                onClicked: App.updates.downloadUpdateNow()
                            }
                            Kit.KitButton {
                                visible: App.updates.updatePhase === "ready"
                                size: Kit.DishButton.Small
                                text: qsTr("Restart to update")
                                onClicked: App.updates.restartToApplyUpdate()
                            }
                            Kit.OutlineButton {
                                visible: App.updates.updatePhase === "ready"
                                         || App.updates.updatePhase === "available"
                                size: Kit.DishButton.Small
                                text: App.updates.updatePortable ? qsTr("Open download page")
                                                         : qsTr("Release notes")
                                onClicked: App.updates.openReleaseNotes()
                            }
                        }
                    }
                }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: ColumnLayout {
                        spacing: Tokens.s6

                        Kit.LabeledSwitch {
                            Layout.fillWidth: true
                            label: qsTr("Download updates automatically")
                            description: qsTr("Dish downloads new versions in the background and installs them the next time it starts. Skipped on metered connections.")
                            enabled: App.updates.updateChecksEnabled
                            checked: App.updates.updateAutoDownload
                            onToggled: (checked) => App.updates.setUpdateAutoDownload(checked)
                        }
                        Kit.LabeledSwitch {
                            Layout.fillWidth: true
                            label: qsTr("Check for updates automatically")
                            description: qsTr("Dish asks GitHub for the newest release at startup and every few hours. Only a standard web request is sent; see the privacy policy for details.")
                            checked: App.updates.updateChecksEnabled
                            onToggled: (checked) => App.updates.setUpdateChecksEnabled(checked)
                        }
                    }
                }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: ColumnLayout {
                        spacing: Tokens.s6

                        Kit.LabeledSwitch {
                            Layout.fillWidth: true
                            label: qsTr("Check for controller updates automatically")
                            description: qsTr("Ten seconds after it starts and every six hours, Dish asks dish.tinkernorth.com for a newer list of the controllers it recognises. The request carries no identifier; with this off, none is sent. See the privacy policy for details.")
                            checked: App.diagnostics.controllerDbChecksEnabled
                            onToggled: (checked) => App.diagnostics.setControllerDbChecksEnabled(checked)
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s4

                            Kit.OutlineButton {
                                size: Kit.DishButton.Small
                                text: qsTr("Check now")
                                enabled: App.diagnostics.controllerDbChecksEnabled && !App.diagnostics.controllerDb.checking
                                onClicked: App.diagnostics.checkControllerDbNow()
                            }
                            Label {
                                Layout.fillWidth: true
                                text: settingsPage.controllerDbText
                                color: Theme.muted
                                font.family: Tokens.monoFamily
                                font.pixelSize: Tokens.textDetail
                                wrapMode: Text.WordWrap
                            }
                        }
                    }
                }

                Label {
                    Layout.fillWidth: true
                    text: qsTr("Checking connects to github.com and sends no account data.")
                    color: Theme.muted
                    font.pixelSize: Tokens.textDetail
                    wrapMode: Text.WordWrap
                }
            }

            // ── 7. Setup and help ────────────────────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("Setup and help") }

                Kit.RowButton {
                    Layout.fillWidth: true
                    title: qsTr("Set up Dish")
                    subtitle: qsTr("Walk through input, destination and binding. Re-run any time.")
                    onClicked: if (settingsPage.shellApi) settingsPage.shellApi.openSetupWizard("")
                }
                Kit.RowButton {
                    Layout.fillWidth: true
                    title: qsTr("Help & FAQ")
                    subtitle: qsTr("Concepts, performance tips, and troubleshooting.")
                    onClicked: settingsPage.pushDetail("../onboarding/HelpScreen.qml",
                                                       qsTr("Help & FAQ"))
                }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: ColumnLayout {
                        spacing: Tokens.s3

                        Label {
                            text: qsTr("Keyboard shortcuts")
                            color: Theme.onSurface
                            font.pixelSize: Tokens.textBase
                            font.weight: Font.DemiBold
                        }

                        Repeater {
                            model: settingsPage.shortcutRows
                            delegate: RowLayout {
                                id: scRow
                                required property var modelData
                                Layout.fillWidth: true
                                spacing: Tokens.s4

                                Label {
                                    text: scRow.modelData.keys
                                    color: Theme.onSurface
                                    font.family: Tokens.monoFamily
                                    font.pixelSize: Tokens.textDetail
                                    font.weight: Font.Medium
                                    Layout.preferredWidth: Math.round(Tokens.s24 * 2 * Tokens.textScale)
                                    Layout.alignment: Qt.AlignTop
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: scRow.modelData.action
                                    color: Theme.muted
                                    font.pixelSize: Tokens.textDetail
                                    wrapMode: Text.WordWrap
                                }
                            }
                        }
                    }
                }
            }

            // ── 8. Diagnostics and support ───────────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("Diagnostics and support") }

                Kit.RowButton {
                    Layout.fillWidth: true
                    title: qsTr("Diagnostics…")
                    subtitle: qsTr("Each host's session, each controller down to the wire, and a log of what changed.")
                    onClicked: settingsPage.pushDetail("DiagnosticsPage.qml", qsTr("Diagnostics"))
                }

                Kit.RowButton {
                    Layout.fillWidth: true
                    title: qsTr("Report a problem…")
                    subtitle: qsTr("Bundle diagnostics logs and snapshots to attach to a bug report.")
                    onClicked: settingsPage.pushDetail("ReportProblemPage.qml", qsTr("Report a problem"))
                }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: Kit.LabeledSwitch {
                        label: qsTr("Share crash reports")
                        description: qsTr("Off by default. When turned on, Dish shares anonymized crash logs and stack traces with TinkerNorth to help fix bugs. No gameplay or controller input is included.")
                        checked: App.settings.crashReportingEnabled
                        onToggled: (checked) => App.settings.setCrashReportingEnabled(checked)
                    }
                }
            }

            // ── 9. About and Support Dish (LAST) ─────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("About and Support Dish") }

                Kit.RowButton {
                    Layout.fillWidth: true
                    visible: App.updates.updatedFromVersion.length > 0
                    title: qsTr("What's new in Dish %1").arg(App.appVersion)
                    subtitle: qsTr("Read the release notes for this version.")
                    onClicked: {
                        App.updates.openReleaseNotes();
                        App.updates.acknowledgeUpdated();
                    }
                }
                Kit.RowButton {
                    Layout.fillWidth: true
                    title: qsTr("Open source licenses")
                    subtitle: qsTr("Acknowledgements for the libraries Dish is built on.")
                    onClicked: settingsPage.pushDetail("LicensesPage.qml",
                                                       qsTr("Open source licenses"))
                }

                Label {
                    Layout.topMargin: Tokens.s1
                    text: qsTr("Dish %1 · TinkerNorth · LGPL-3.0").arg(App.appVersion)
                    color: Theme.muted
                    font.family: Tokens.monoFamily
                    font.pixelSize: Tokens.textDetail
                }

                Kit.RowButton {
                    Layout.fillWidth: true
                    title: qsTr("Support Dish")
                    subtitle: qsTr("Donate via GitHub Sponsors, Ko-fi, or Buy Me a Coffee.")
                    onClicked: settingsPage.pushDetail("DonatePage.qml", qsTr("Support Dish"))
                }
            }
        }
    }
}
