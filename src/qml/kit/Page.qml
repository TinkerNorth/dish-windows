// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The base every nav destination extends. Transparent, so the Mica backdrop
// shows through the content area and only the pages' own Cards are surfaces.

// Dish.Chrome is imported UNDER A NAMESPACE on purpose: the module exports its
// own `Page` (this file), so an unqualified import would make the root `Page`
// resolve to this component and qmllint would report an inheritance cycle.
import QtQuick
import QtQuick.Controls
import Dish.Chrome as Chrome

Page {
    id: page

    default property alias content: body.data

    // false -> the page owns its own layout and pins its own regions (the
    // wizard: banner and footer outside a scrolling body).
    property bool scrollable: true

    function scrollToItem(item) {
        if (!page.scrollable || !item)
            return;
        const pt = item.mapToItem(body, 0, 0);
        const maxY = Math.max(0, flick.contentHeight - flick.height);
        scrollAnim.stop();
        flick.cancelFlick();
        flick.contentY = Math.max(0, Math.min(maxY, pt.y));
    }

    background: null

    padding: Chrome.Tokens.pagePadding

    // The one page-level scroller: the rail and breadcrumb stay fixed, only
    // this pane scrolls. contentWidth = availableWidth pins the width so only
    // the vertical axis ever moves.
    contentItem: ScrollView {
        id: scroller
        contentWidth: availableWidth
        clip: true
        ScrollBar.vertical.policy: page.scrollable ? ScrollBar.AsNeeded
                                                   : ScrollBar.AlwaysOff

        Flickable {
            id: flick
            interactive: page.scrollable
            boundsBehavior: Flickable.StopAtBounds
            boundsMovement: Flickable.StopAtBounds
            flickDeceleration: 2400
            maximumFlickVelocity: 3600
            pixelAligned: true
            contentWidth: scroller.availableWidth
            // Pinned to the viewport when not scrollable, so a child can bind
            // its own height to `parent.height` and own the whole page.
            contentHeight: page.scrollable ? body.implicitHeight : scroller.availableHeight
            onDraggingChanged: if (flick.dragging) scrollAnim.stop()

            NumberAnimation {
                id: scrollAnim
                target: flick
                property: "contentY"
                duration: Chrome.Tokens.reducedMotion ? 0 : Chrome.Tokens.durFast
                easing.type: Easing.OutCubic
            }

            function hasNestedScrollable(evt) {
                let cur = body;
                for (let depth = 0; depth < 16 && cur; ++depth) {
                    const p = flick.mapToItem(cur, evt.x, evt.y);
                    const next = cur.childAt(p.x, p.y);
                    if (!next)
                        break;
                    const ch = "contentHeight";
                    const cy = "contentY";
                    const wm = "wrapMode";
                    if (next.visible && next.enabled
                            && typeof next[ch] === "number"
                            && (typeof next[cy] === "number" || next[wm] !== undefined)
                            && next[ch] > next.height + 1) {
                        return true;
                    }
                    cur = next;
                }
                return false;
            }

            WheelHandler {
                enabled: page.scrollable && flick.contentHeight > flick.height
                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                onWheel: function (event) {
                    if (flick.hasNestedScrollable(event)) {
                        event.accepted = false;
                        return;
                    }
                    const maxY = Math.max(0, flick.contentHeight - flick.height);
                    if (event.pixelDelta.y !== 0) {
                        scrollAnim.stop();
                        flick.cancelFlick();
                        flick.contentY = Math.max(0, Math.min(maxY, flick.contentY - event.pixelDelta.y));
                        event.accepted = true;
                        return;
                    }
                    if (event.angleDelta.y !== 0) {
                        const step = (event.angleDelta.y / 120.0) * (Chrome.Tokens.s24 * 2);
                        const base = scrollAnim.running ? scrollAnim.to : flick.contentY;
                        scrollAnim.stop();
                        flick.cancelFlick();
                        scrollAnim.to = Math.max(0, Math.min(maxY, base - step));
                        scrollAnim.start();
                        event.accepted = true;
                        return;
                    }
                    event.accepted = false;
                }
            }

            Column {
                id: body
                width: flick.width
                height: page.scrollable ? implicitHeight : scroller.availableHeight
                spacing: page.scrollable ? Chrome.Tokens.s8 : 0
            }
        }
    }
}
