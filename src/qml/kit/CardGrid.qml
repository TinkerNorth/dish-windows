// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// CardGrid — single-Tab-stop roving Flow grid (D-65). Pure kit component:
// Tab enters the active card once, while Arrow keys, Home, and End navigate
// spatially across rows and columns at any responsive column count.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Window
import Dish.Chrome

Flow {
    id: grid

    property int activeIndex: 0
    readonly property Window hostWindow: Window.window

    spacing: Tokens.cardGap

    function _resolveCard(child) {
        if (!child || !child.visible || child.width <= 0 || child.height <= 0)
            return null;
        if (child.focusPolicy !== undefined && child.focusPolicy !== Qt.NoFocus)
            return child;
        const kids = child.children;
        if (!kids)
            return null;
        for (let i = 0; i < kids.length; ++i) {
            const c = kids[i];
            if (c && c.visible && c.focusPolicy !== undefined && c.focusPolicy !== Qt.NoFocus)
                return c;
        }
        return null;
    }

    function _cards() {
        const result = [];
        const kids = grid.children;
        for (let i = 0; i < kids.length; ++i) {
            const card = grid._resolveCard(kids[i]);
            if (card)
                result.push(card);
        }
        return result;
    }

    function _syncTabStops(preserveFocus) {
        const cards = grid._cards();
        if (cards.length === 0)
            return;
        const focused = preserveFocus ? cards.findIndex(card => card.activeFocus) : -1;
        const clamped = focused >= 0 ? focused : Math.max(0, Math.min(grid.activeIndex, cards.length - 1));
        if (clamped !== grid.activeIndex)
            grid.activeIndex = clamped;
        for (let i = 0; i < cards.length; ++i)
            cards[i].activeFocusOnTab = (i === clamped);
    }

    function ensureVisible(item) {
        if (!item)
            return;
        let ancestor = item.parent;
        while (ancestor) {
            if (ancestor.contentY !== undefined && ancestor.contentHeight !== undefined
                    && ancestor.contentItem !== undefined && ancestor.height > 0) {
                const pos = item.mapToItem(ancestor.contentItem, 0, 0);
                const pad = Tokens.s6;
                const itemTop = pos.y - pad;
                const itemBottom = pos.y + item.height + pad;
                const maxY = Math.max(0, ancestor.contentHeight - ancestor.height);
                if (itemTop < ancestor.contentY) {
                    ancestor.contentY = Math.max(0, itemTop);
                } else if (itemBottom > ancestor.contentY + ancestor.height) {
                    ancestor.contentY = Math.min(maxY, itemBottom - ancestor.height);
                }
                return;
            }
            ancestor = ancestor.parent;
        }
    }

    function _syncFocusedCard() {
        const win = grid.hostWindow;
        const focused = win ? win.activeFocusItem : null;
        if (!focused)
            return;
        const cards = grid._cards();
        for (let i = 0; i < cards.length; ++i) {
            if (cards[i] === focused) {
                if (grid.activeIndex !== i)
                    grid.activeIndex = i;
                grid._syncTabStops();
                grid.ensureVisible(cards[i]);
                return;
            }
        }
    }

    function _cardOrigin(card) {
        return card.mapToItem(grid, 0, 0);
    }

    function _findVerticalNeighbor(cards, curIdx, direction) {
        const curPos = grid._cardOrigin(cards[curIdx]);
        let bestIdx = -1;
        let bestRowDelta = 1e9;
        let bestXDelta = 1e9;
        for (let i = 0; i < cards.length; ++i) {
            if (i === curIdx)
                continue;
            const pos = grid._cardOrigin(cards[i]);
            const dy = direction > 0 ? (pos.y - curPos.y) : (curPos.y - pos.y);
            if (dy <= 4)
                continue;
            const dx = Math.abs(pos.x - curPos.x);
            if (dy < bestRowDelta - 4 || (Math.abs(dy - bestRowDelta) <= 4 && dx < bestXDelta)) {
                bestRowDelta = dy;
                bestXDelta = dx;
                bestIdx = i;
            }
        }
        return bestIdx;
    }

    function _moveFocusTo(cards, targetIdx) {
        if (targetIdx < 0 || targetIdx >= cards.length)
            return false;
        grid.activeIndex = targetIdx;
        grid._syncTabStops();
        cards[targetIdx].forceActiveFocus(Qt.TabFocusReason);
        grid.ensureVisible(cards[targetIdx]);
        return true;
    }

    onChildrenChanged: Qt.callLater(grid._syncTabStops, true)
    onVisibleChildrenChanged: Qt.callLater(grid._syncTabStops, true)
    onActiveIndexChanged: grid._syncTabStops()
    Component.onCompleted: Qt.callLater(grid._syncTabStops)

    Connections {
        target: grid.hostWindow
        function onActiveFocusItemChanged() { grid._syncFocusedCard(); }
    }

    Keys.onPressed: function (event) {
        const win = grid.hostWindow;
        const focused = win ? win.activeFocusItem : null;
        if (!focused)
            return;
        const cards = grid._cards();
        const curIdx = cards.indexOf(focused);
        if (curIdx < 0)
            return;

        if (event.key === Qt.Key_Left) {
            if (grid._moveFocusTo(cards, curIdx - 1))
                event.accepted = true;
        } else if (event.key === Qt.Key_Right) {
            if (grid._moveFocusTo(cards, curIdx + 1))
                event.accepted = true;
        } else if (event.key === Qt.Key_Home) {
            if (grid._moveFocusTo(cards, 0))
                event.accepted = true;
        } else if (event.key === Qt.Key_End) {
            if (grid._moveFocusTo(cards, cards.length - 1))
                event.accepted = true;
        } else if (event.key === Qt.Key_Down) {
            const nextIdx = grid._findVerticalNeighbor(cards, curIdx, 1);
            if (grid._moveFocusTo(cards, nextIdx))
                event.accepted = true;
        } else if (event.key === Qt.Key_Up) {
            const prevIdx = grid._findVerticalNeighbor(cards, curIdx, -1);
            if (grid._moveFocusTo(cards, prevIdx))
                event.accepted = true;
        }
    }
}
