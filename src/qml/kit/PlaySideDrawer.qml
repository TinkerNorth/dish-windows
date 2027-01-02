// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PlaySideDrawer — in-scene modal dark-cinema drawer built on Qt Quick Controls
// Popup (Popup.Item, Popup.NoAutoClose) so PlayOverlayStack stays the sole owner
// of Z-order, DXGI gating, and opener focus return while Qt supplies native
// modal focus scoping, dimming scrim, and event blocking.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import Dish.Chrome

Popup {
    id: drawer

    property bool drawerOpen: false
    property bool dockBottom: false
    property int preferredWidth: Tokens.handheldDrawerWidth
    property Item initialFocusItem: null
    default property alias bodyData: bodyContainer.data

    signal closeRequested(string trigger)

    modal: true
    dim: true
    focus: true
    popupType: Popup.Item
    closePolicy: Popup.NoAutoClose
    padding: Tokens.s0

    width: drawer.dockBottom
           ? Math.min(Tokens.contentMaxReading,
                      drawer.parent ? Math.max(0, drawer.parent.width - Tokens.s12) : Tokens.contentMaxReading)
           : Math.min(drawer.preferredWidth,
                      drawer.parent ? Math.max(0, drawer.parent.width - Tokens.s8) : drawer.preferredWidth)
    height: drawer.dockBottom
            ? Tokens.s24 * 7
            : (drawer.parent ? Math.max(0, drawer.parent.height - (Tokens.s24 + Tokens.s4) - (Tokens.s24 + Tokens.s8)) : 480)
    x: drawer.dockBottom
       ? (drawer.parent ? Math.round((drawer.parent.width - drawer.width) / 2) : 0)
       : (drawer.parent ? Math.max(Tokens.s4, drawer.parent.width - drawer.width - Tokens.s6) : 0)
    y: drawer.dockBottom
       ? (drawer.parent ? Math.max(Tokens.s4, drawer.parent.height - drawer.height - (Tokens.s24 + Tokens.s8)) : 0)
       : (Tokens.s24 + Tokens.s4)

    onDrawerOpenChanged: {
        if (drawer.drawerOpen) {
            if (!drawer.opened)
                drawer.open();
        } else if (drawer.visible) {
            drawer.close();
        }
    }

    Component.onCompleted: {
        if (drawer.drawerOpen && !drawer.opened)
            drawer.open();
    }

    onOpened: {
        if (drawer.initialFocusItem)
            drawer.initialFocusItem.forceActiveFocus(Qt.PopupFocusReason);
        else
            bodyContainer.forceActiveFocus(Qt.PopupFocusReason);
    }

    Overlay.onReleased: {
        if (drawer.visible)
            drawer.closeRequested("scrim");
    }

    Overlay.modal: Rectangle {
        objectName: "playSubDrawerScrim"
        color: Theme.playOverlayScrim
    }

    background: Rectangle {
        radius: Tokens.radiusDialog
        color: Theme.playPillSurface
        border.width: Theme.contrastThemeActive ? 2 : 1
        border.color: Theme.playPillBorder
    }

    contentItem: FocusScope {
        id: bodyContainer
        focus: true
        Keys.onEscapePressed: function (event) {
            event.accepted = true;
            drawer.closeRequested("escape");
        }
    }
}
