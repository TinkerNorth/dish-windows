// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The ONE elevated surface in the app: the only thing that floats without a
// scrim, so the shadow is what separates it from the page. Dialogs have none.
//
// There is no `info` tone. Persistent state lives on the surface that owns it,
// so an informational toast is by construction state that has escaped its
// surface; a stray "info" maps to success and warns.

// Bound: the toast delegate reads the outer `host` id and its own required
// model roles.
pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import QtQuick.Layouts
import Dish.Chrome

Item {
    id: host

    property int durationMs: Tokens.durToast
    // DROP_OLDEST beyond this, so a flood of errors can't grow without bound.
    property int maxVisible: 4
    property real extraBottomMargin: 0
    // While true (e.g. a modal dialog is open, D-71), incoming toasts queue
    // silently and flush in FIFO order once the modal closes.
    property bool deferred: false

    // The host itself must stay hit-transparent: only the pills take clicks.
    anchors.fill: parent

    property int _nextId: 1
    property var _actions: ({})
    property var _dismissCallbacks: ({})
    property var _pendingQueue: []

    onDeferredChanged: {
        if (!host.deferred)
            host._flushDeferred();
    }

    // { toastId, message, severity, actionLabel }. A ListModel rather than createObject so
    // each toast's lifetime is its row's lifetime.
    ListModel { id: toastModel }

    // `severity` defaults to "error" (the App.errorMessage channel).
    // `onDismissed` fires if the toast expires or is closed without invoking `onAction`.
    function show(message, severity, actionLabel, onAction, onDismissed) {
        if (!message || message.length === 0)
            return;
        let sev = severity;
        if (sev === "info") {
            console.warn("NotificationToastHost: the 'info' tone was removed — "
                         + "persistent state belongs on its own surface. Mapped to "
                         + "'success': " + message);
            sev = "success";
        }
        if (sev !== "warning" && sev !== "success")
            sev = "error";
        const label = actionLabel ? String(actionLabel) : "";
        const callback = (typeof onAction === "function" && label.length > 0) ? onAction : null;
        const dismissCb = (typeof onDismissed === "function") ? onDismissed : null;
        if (host.deferred) {
            const nextQueue = host._pendingQueue.slice();
            while (nextQueue.length >= host.maxVisible) {
                const dropped = nextQueue.shift();
                if (dropped && typeof dropped.onDismissed === "function")
                    dropped.onDismissed();
            }
            nextQueue.push({
                message: message,
                severity: sev,
                actionLabel: label,
                onAction: callback,
                onDismissed: dismissCb
            });
            host._pendingQueue = nextQueue;
            return;
        }
        host._enqueueVisible(message, sev, label, callback, dismissCb);
    }

    function _enqueueVisible(message, severity, actionLabel, callback, dismissCb) {
        while (toastModel.count >= host.maxVisible)
            host._dismiss(toastModel.get(0).toastId);
        const id = host._nextId++;
        if (callback !== null)
            host._actions[id] = callback;
        if (dismissCb !== null)
            host._dismissCallbacks[id] = dismissCb;
        toastModel.append({ toastId: id, message: message, severity: severity, actionLabel: actionLabel });
    }

    function _flushDeferred() {
        if (host._pendingQueue.length === 0)
            return;
        const batch = host._pendingQueue.slice();
        host._pendingQueue = [];
        for (let i = 0; i < batch.length; ++i) {
            const entry = batch[i];
            host._enqueueVisible(entry.message, entry.severity, entry.actionLabel,
                                 entry.onAction, entry.onDismissed);
        }
    }

    // By id, not index: the index shifts as earlier toasts dismiss.
    function _dismiss(toastId) {
        const dismissCb = host._dismissCallbacks[toastId];
        delete host._actions[toastId];
        delete host._dismissCallbacks[toastId];
        for (let i = 0; i < toastModel.count; ++i) {
            if (toastModel.get(i).toastId === toastId) {
                toastModel.remove(i);
                if (typeof dismissCb === "function")
                    dismissCb();
                return;
            }
        }
        if (typeof dismissCb === "function")
            dismissCb();
    }

    function _triggerAction(toastId) {
        const fn = host._actions[toastId];
        delete host._dismissCallbacks[toastId];
        host._dismiss(toastId);
        if (typeof fn === "function")
            fn();
    }

    Column {
        id: stack
        anchors.bottom: parent.bottom
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottomMargin: Tokens.s8 + host.extraBottomMargin
        spacing: Tokens.s4

        Repeater {
            model: toastModel

            delegate: Item {
                id: toast
                required property int index
                required property int toastId
                required property string message
                required property string severity
                required property string actionLabel

                implicitWidth: pill.implicitWidth
                implicitHeight: pill.implicitHeight
                width: implicitWidth
                height: implicitHeight

                readonly property color accent: toast.severity === "success" ? Theme.success
                                              : toast.severity === "warning" ? Theme.warning
                                              : Theme.error

                Accessible.role: Accessible.AlertMessage
                Accessible.name: toast.message

                Rectangle {
                    id: pill
                    implicitWidth: Math.min(pillRow.implicitWidth + 28, 380)
                    implicitHeight: Math.max(pillRow.implicitHeight + 24, 40)
                    radius: Tokens.radiusFloating
                    color: Theme.surfaceFloating
                    border.width: 1
                    border.color: Theme.outline
                    layer.enabled: !Theme.contrastThemeActive
                    layer.effect: MultiEffect {
                        shadowEnabled: true
                        shadowBlur: Theme.contrastThemeActive ? 0.0 : Math.min(1.0, Theme.shadowFloatingBlur / 64.0)
                        shadowVerticalOffset: Theme.shadowFloatingY
                        shadowColor: Theme.shadowFloatingColor
                    }

                    Rectangle {
                        anchors.left: parent.left
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        width: 3
                        color: toast.accent
                    }

                    MouseArea {
                        id: pillMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.ArrowCursor
                        onClicked: host._dismiss(toast.toastId)
                    }

                    RowLayout {
                        id: pillRow
                        anchors.fill: parent
                        anchors.leftMargin: Tokens.s7
                        anchors.rightMargin: Tokens.s6
                        anchors.topMargin: Tokens.s6
                        anchors.bottomMargin: Tokens.s6
                        spacing: Tokens.s5

                        Label {
                            text: toast.message
                            color: Theme.onSurface
                            font.pixelSize: Tokens.textSummary
                            lineHeight: 1.45
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                            Layout.maximumWidth: 320
                            Layout.alignment: Qt.AlignVCenter
                        }

                        DishButton {
                            visible: toast.actionLabel.length > 0
                            text: toast.actionLabel
                            variant: DishButton.Outline
                            size: DishButton.Small
                            Layout.alignment: Qt.AlignVCenter
                            onClicked: host._triggerAction(toast.toastId)
                        }

                        // Pure scene-graph strokes: ✕ has no reliable Windows glyph.
                        Item {
                            id: dismissMark
                            implicitWidth: Tokens.s5
                            implicitHeight: Tokens.s5
                            Layout.alignment: Qt.AlignTop
                            // The whole pill is the dismiss target, so the
                            // mark brightens with the pill.
                            readonly property color markColor: pillMouse.containsMouse
                                                               ? Theme.onSurface : Theme.muted
                            Rectangle {
                                anchors.centerIn: parent
                                width: Math.max(8, dismissMark.width * 1.1)
                                height: 1.4
                                radius: height / 2
                                rotation: 45
                                antialiasing: true
                                color: dismissMark.markColor
                            }
                            Rectangle {
                                anchors.centerIn: parent
                                width: Math.max(8, dismissMark.width * 1.1)
                                height: 1.4
                                radius: height / 2
                                rotation: -45
                                antialiasing: true
                                color: dismissMark.markColor
                            }
                        }
                    }
                }

                // Appear motion only: removing the model row destroys the
                // delegate, so there is nothing left to animate out.
                opacity: 0
                transform: Translate { id: slide; y: 12 }

                NumberAnimation {
                    id: slideIn
                    target: slide
                    property: "y"
                    from: 12
                    to: 0
                    duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                    easing.type: Easing.OutCubic
                }
                NumberAnimation {
                    id: fadeIn
                    target: toast
                    property: "opacity"
                    from: 0
                    to: 1
                    duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                }

                Timer {
                    id: autoDismiss
                    interval: host.durationMs
                    repeat: false
                    onTriggered: host._dismiss(toast.toastId)
                }

                Component.onCompleted: {
                    slideIn.start();
                    fadeIn.start();
                    autoDismiss.start();
                }
            }
        }
    }
}
