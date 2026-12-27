// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// AppLibraryPage — Full-page D-104 offline rich game library for a PC, pushed
// on the main shell StackView. Provides instant search, source/state filter
// chips, sorting, pinned 16:9 Desktop/launcher strip, responsive 2:3 portrait
// poster grid with non-blocking AppArtworkImageProvider cover art and
// deterministic typographic fallback tiles, right-click & Shift+F10 context
// menus, a trailing 340 px Game Detail & Per-Game Stream Settings Drawer, and
// full D-100 GamepadNavBridge (A Play · X Game settings · Y Filter · B Back).

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
import Dish.Chrome
import Dish.Kit.Face as Face
import "../kit" as Kit

Kit.Page {
    id: page
    scrollable: false
    title: qsTr("All apps")

    property string pcId: ""
    property string pcLabel: qsTr("PC")
    property string searchQuery: ""
    property string activeFilterChip: "all"
    property string sortMode: "default"
    property int libraryRevision: 0
    property int settingsRevision: 0

    property bool inspectorOpen: false
    property string selectedAppId: ""
    property string focusedAppId: ""

    property string pendingCloseAppId: ""
    property string pendingCloseAppName: ""
    property string pendingForceCloseAppId: ""
    property string pendingForceCloseAppName: ""

    readonly property string headerTitle: qsTr("All apps")
    readonly property string headerSub: page.pcLabel
    readonly property string headerProgress: page.isScanning ? qsTr("Scanning library…") : ""

    // Contextual Handheld Mode ButtonPromptBar bindings read by AppShell.
    readonly property string promptConfirmLabel: qsTr("Play")
    readonly property string promptSecondaryLabel: page.inspectorOpen
        ? qsTr("Close settings") : qsTr("Game settings")
    readonly property string promptTertiaryLabel: qsTr("Filter")
    readonly property bool promptShowTertiary: true

    readonly property var shellStack: StackView.view
    readonly property var shellApi: shellStack ? shellStack.shellApi : null

    readonly property var sortOptions: [
        qsTr("Default"),
        qsTr("Recently played"),
        qsTr("Most played"),
        qsTr("Name (A to Z)")
    ]
    readonly property var sortTokens: ["default", "recently_played", "most_played", "name"]

    readonly property var libraryView: {
        void page.libraryRevision;
        void page.settingsRevision;
        return App.appLibraryView(page.pcId, page.searchQuery, page.activeFilterChip, page.sortMode);
    }
    readonly property bool isScanning: Boolean(page.libraryView.scanning)
    readonly property int totalCount: Number(page.libraryView.totalCount || 0)
    readonly property var availableSources: page.libraryView.availableSources || []
    readonly property var pinnedTop: page.libraryView.pinnedTop || []
    readonly property var posters: page.libraryView.posters || []
    readonly property bool hasAnyFilteredResults: page.pinnedTop.length > 0 || page.posters.length > 0
    readonly property bool hasActiveFilter: page.searchQuery.trim().length > 0
                                            || page.activeFilterChip !== "all"

    readonly property var filterChips: {
        const out = [
            { token: "all", label: qsTr("All") },
            { token: "installed", label: qsTr("Installed") },
            { token: "running", label: qsTr("Running") }
        ];
        const srcs = page.availableSources || [];
        for (let i = 0; i < srcs.length; ++i) {
            const s = String(srcs[i] || "");
            if (s.length > 0)
                out.push({ token: s, label: page.sourceDisplayName(s) });
        }
        out.push({ token: "custom_settings", label: qsTr("Custom settings") });
        return out;
    }

    readonly property var selectedApp: {
        const target = page.selectedAppId;
        if (target.length === 0)
            return null;
        for (let i = 0; i < page.pinnedTop.length; ++i) {
            if (String(page.pinnedTop[i].id || "") === target)
                return page.pinnedTop[i];
        }
        for (let i = 0; i < page.posters.length; ++i) {
            if (String(page.posters[i].id || "") === target)
                return page.posters[i];
        }
        const all = App.allAppsForPc(page.pcId);
        for (let i = 0; i < all.length; ++i) {
            if (String(all[i].id || "") === target)
                return all[i];
        }
        return null;
    }

    readonly property var selectedGameSettings: {
        void page.settingsRevision;
        if (page.pcId.length === 0 || page.selectedAppId.length === 0)
            return ({});
        return App.perGameStreamSettings(page.pcId, page.selectedAppId);
    }

    readonly property bool narrowViewport: page.width < Math.round(860 * Tokens.textScale)

    function sourceDisplayName(src) {
        const s = String(src || "").toLowerCase();
        if (s === "steam") return qsTr("Steam");
        if (s === "epic") return qsTr("Epic");
        if (s === "gog") return qsTr("GOG");
        if (s === "xbox") return qsTr("Xbox");
        if (s === "battlenet") return qsTr("Battle.net");
        if (s === "ea") return qsTr("EA");
        if (s === "ubisoft") return qsTr("Ubisoft");
        if (s === "playnite") return qsTr("Playnite");
        if (s === "moonlight") return qsTr("Moonlight");
        if (s === "custom") return qsTr("Custom");
        return src;
    }

    function fallbackTintFor(accentIdx) {
        const idx = ((Number(accentIdx || 0) % 6) + 6) % 6;
        if (idx === 0) return Theme.primaryFill;
        if (idx === 1) return Theme.successFill;
        if (idx === 2) return Theme.warningFill;
        if (idx === 3) return Theme.primaryHover;
        if (idx === 4) return Theme.surfaceDim;
        return Theme.controlFill;
    }

    function openInspectorFor(appId) {
        if (!appId || appId.length === 0)
            return;
        page.selectedAppId = appId;
        page.inspectorOpen = true;
    }

    function closeInspector() {
        page.inspectorOpen = false;
    }

    function clearFilters() {
        page.searchQuery = "";
        searchField.text = "";
        page.activeFilterChip = "all";
    }

    function cycleFilterChip() {
        const chips = page.filterChips;
        if (!chips || chips.length === 0)
            return;
        let idx = 0;
        for (let i = 0; i < chips.length; ++i) {
            if (chips[i].token === page.activeFilterChip) {
                idx = i;
                break;
            }
        }
        page.activeFilterChip = chips[(idx + 1) % chips.length].token;
    }

    // D-100 GamepadNavBridge page hooks invoked by AppShell.
    function handleGamepadSecondary() {
        if (page.inspectorOpen) {
            page.closeInspector();
            return true;
        }
        const candidate = page.focusedAppId.length > 0
            ? page.focusedAppId
            : (page.posters.length > 0
               ? String(page.posters[0].id || "")
               : (page.pinnedTop.length > 0 ? String(page.pinnedTop[0].id || "") : ""));
        if (candidate.length > 0) {
            page.openInspectorFor(candidate);
            return true;
        }
        return false;
    }

    function handleGamepadTertiary() {
        page.cycleFilterChip();
        return true;
    }

    function handleGamepadBack() {
        if (page.inspectorOpen) {
            page.closeInspector();
            return true;
        }
        return false;
    }

    function appContextMenuItems(item) {
        const raw = App.libraryAppContextMenuItems(
            Boolean(item.running), Boolean(item.closable),
            Boolean(item.stillRunning), Boolean(item.isDesktop));
        const out = [];
        for (let i = 0; i < raw.length; ++i) {
            const id = String(raw[i].id || "");
            let label = "";
            if (id === "play") label = qsTr("Play");
            else if (id === "gameSettings") label = qsTr("Game settings");
            else if (id === "closeApp") label = qsTr("Close app");
            else if (id === "forceClose") label = qsTr("Force close");
            if (label.length > 0) {
                out.push({
                    id: id,
                    label: label,
                    group: Number(raw[i].group || 0),
                    destructive: Boolean(raw[i].destructive)
                });
            }
        }
        return out;
    }

    function runAppContextAction(item, actionId) {
        const appId = String(item.id || "");
        const appName = String(item.name || appId);
        if (actionId === "play") {
            App.playScreenApp(page.pcId, appId);
        } else if (actionId === "gameSettings") {
            page.openInspectorFor(appId);
        } else if (actionId === "closeApp") {
            page.pendingCloseAppId = appId;
            page.pendingCloseAppName = appName;
            closeAppConfirm.open();
        } else if (actionId === "forceClose") {
            page.pendingForceCloseAppId = appId;
            page.pendingForceCloseAppName = appName;
            forceCloseConfirm.open();
        }
    }

    function badgeListFor(item) {
        const badges = [];
        if (Boolean(item.running))
            badges.push({ text: qsTr("Running"), tone: "success" });
        else if (Boolean(item.hdrSupported))
            badges.push({ text: qsTr("HDR"), tone: "neutral" });
        if (badges.length < 2 && Boolean(item.hasCustomSettings))
            badges.push({ text: qsTr("Custom"), tone: "primary" });
        else if (badges.length < 2 && String(item.source || "").length > 0
                 && String(item.source || "") !== "moonlight")
            badges.push({ text: page.sourceDisplayName(item.source), tone: "neutral" });
        return badges;
    }

    Component.onCompleted: {
        if (page.pcId.length > 0)
            App.refreshAppLibrary(page.pcId);
    }

    Connections {
        target: App
        function onAppLibraryChanged(changedPcId) {
            if (changedPcId.length === 0 || changedPcId === page.pcId)
                page.libraryRevision += 1;
        }
        function onMoonlightAppsChanged(changedPcId) {
            if (changedPcId === page.pcId)
                page.libraryRevision += 1;
        }
        function onScreenStateChanged() {
            page.libraryRevision += 1;
        }
        function onStreamSettingsChanged() {
            page.settingsRevision += 1;
        }
    }

    Keys.onEscapePressed: function (event) {
        if (page.inspectorOpen) {
            page.closeInspector();
            event.accepted = true;
        }
    }

    component FilterChipButton: AbstractButton {
        id: fChip
        property bool selected: false
        leftPadding: Tokens.s4
        rightPadding: Tokens.s4
        topPadding: Tokens.s2
        bottomPadding: Tokens.s2
        implicitHeight: Math.max(Tokens.minTouch, fChipLbl.implicitHeight + Tokens.s3)
        hoverEnabled: true
        focusPolicy: Qt.StrongFocus
        Accessible.role: Accessible.RadioButton
        Accessible.checked: fChip.selected
        Accessible.name: fChip.text

        HoverHandler { cursorShape: Qt.ArrowCursor }

        background: Item {
            Rectangle {
                anchors.fill: parent
                radius: Tokens.radiusPill
                color: fChip.selected ? Theme.primaryFill
                     : fChip.hovered ? Theme.hoverWash
                     : Theme.surfaceDim
                border.width: 1
                border.color: fChip.selected ? Theme.primary : Theme.outline
            }
            Face.FocusFace {
                anchors.fill: parent
                active: fChip.visualFocus
                cornerRadius: Tokens.radiusPill
                contrastThemeActive: Theme.contrastThemeActive
                ringColor: Theme.focusRing
                innerColor: Theme.surface
            }
        }
        contentItem: Text {
            id: fChipLbl
            text: fChip.text
            font.pixelSize: Tokens.textDetail
            font.weight: fChip.selected ? Font.DemiBold : Font.Normal
            color: fChip.selected ? Theme.onPrimaryFill : Theme.onSurface
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }

    Item {
        id: splitRoot
        width: parent ? parent.width : Tokens.contentMaxGrid
        height: parent ? parent.height : Tokens.windowHeightMedium

        RowLayout {
            anchors.fill: parent
            spacing: Tokens.s6

            // ── Primary scrollable library pane ──────────────────────────────
            ScrollView {
                id: libraryScroll
                Layout.fillWidth: true
                Layout.fillHeight: true
                visible: !(page.narrowViewport && page.inspectorOpen)
                contentWidth: availableWidth
                clip: true

                ColumnLayout {
                    id: libraryColumn
                    width: Math.min(Tokens.contentMaxGrid, libraryScroll.availableWidth)
                    spacing: Tokens.s6

                    // ── Toolbar: Search, Sort, Refresh ───────────────────────
                    GridLayout {
                        Layout.fillWidth: true
                        columns: libraryColumn.width < Math.round(620 * Tokens.textScale) ? 1 : 3
                        columnSpacing: Tokens.s4
                        rowSpacing: Tokens.s3

                        Kit.KitTextField {
                            id: searchField
                            objectName: "librarySearchField"
                            Layout.fillWidth: true
                            placeholderText: qsTr("Search library")
                            Accessible.name: qsTr("Search library")
                            onTextChanged: page.searchQuery = searchField.text
                        }

                        Kit.ComboButton {
                            id: sortCombo
                            objectName: "librarySortCombo"
                            options: page.sortOptions
                            value: page.sortOptions[Math.max(0, page.sortTokens.indexOf(page.sortMode))]
                            onPicked: function (option) {
                                const idx = page.sortOptions.indexOf(option);
                                if (idx >= 0)
                                    page.sortMode = page.sortTokens[idx];
                            }
                        }

                        Kit.OutlineButton {
                            objectName: "libraryRefreshButton"
                            size: Kit.DishButton.Small
                            text: qsTr("Refresh library")
                            enabled: !page.isScanning
                            onClicked: App.refreshAppLibrary(page.pcId)
                        }
                    }

                    // ── Filter chips ─────────────────────────────────────────
                    Flow {
                        Layout.fillWidth: true
                        spacing: Tokens.s2

                        Repeater {
                            model: page.filterChips
                            delegate: FilterChipButton {
                                id: chipBtn
                                required property var modelData
                                objectName: "libraryFilterChip_" + String(chipBtn.modelData.token || "")
                                text: String(chipBtn.modelData.label || "")
                                selected: page.activeFilterChip === String(chipBtn.modelData.token || "")
                                onClicked: page.activeFilterChip = String(chipBtn.modelData.token || "all")
                            }
                        }
                    }

                    // ── Calm scanning indicator ──────────────────────────────
                    Kit.LoadingSpinner {
                        visible: page.isScanning && !page.hasAnyFilteredResults
                        running: visible
                        text: qsTr("Scanning library…")
                        Layout.fillWidth: true
                    }

                    // ── Pinned 16:9 Desktop & Full-Screen Launchers Strip ────
                    ColumnLayout {
                        visible: page.pinnedTop.length > 0
                        Layout.fillWidth: true
                        spacing: Tokens.s3

                        Kit.SectionHeader {
                            label: qsTr("Desktop and launchers")
                            Layout.fillWidth: true
                        }

                        Kit.CardGrid {
                            id: pinnedGrid
                            Layout.fillWidth: true

                            readonly property int cols: Math.max(
                                1,
                                Math.floor((pinnedGrid.width + Tokens.cardGap)
                                           / (Tokens.posterCardMinWidth * 1.6 + Tokens.cardGap)))
                            readonly property real tileW: pinnedGrid.width > 0
                                ? Math.max(Tokens.posterCardMinWidth,
                                           Math.floor((pinnedGrid.width - (pinnedGrid.cols - 1) * Tokens.cardGap)
                                                      / pinnedGrid.cols))
                                : Tokens.cardWidth
                            readonly property real tileH: Math.round(pinnedGrid.tileW * 9 / 16)

                            Repeater {
                                model: page.pinnedTop

                                delegate: Item {
                                    id: pinCell
                                    required property var modelData
                                    width: pinnedGrid.tileW
                                    height: pinnedGrid.tileH

                                    AbstractButton {
                                        id: pinCard
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        focusPolicy: Qt.StrongFocus
                                        Accessible.role: Accessible.Button
                                        Accessible.name: String(pinCell.modelData.name || pinCell.modelData.id || "")

                                        readonly property string coverSrc: String(
                                            pinCell.modelData.artHeroUrl || pinCell.modelData.artCoverUrl || "")
                                        readonly property bool hasLoadedArt: pinCard.coverSrc.length > 0
                                            && pinArtImg.status === Image.Ready
                                            && !Theme.contrastThemeActive

                                        onActiveFocusChanged: {
                                            if (pinCard.activeFocus)
                                                page.focusedAppId = String(pinCell.modelData.id || "");
                                        }
                                        onClicked: App.playScreenApp(page.pcId, String(pinCell.modelData.id || ""))
                                        Keys.onPressed: function (event) {
                                            if (event.key === Qt.Key_Menu
                                                    || (event.key === Qt.Key_F10 && (event.modifiers & Qt.ShiftModifier))) {
                                                if (pinMenu.popup(Tokens.s4, pinCard.height - Tokens.s4))
                                                    event.accepted = true;
                                            }
                                        }

                                        HoverHandler { id: pinHover; cursorShape: Qt.ArrowCursor }
                                        TapHandler {
                                            acceptedButtons: Qt.RightButton
                                            onTapped: function (pt) { pinMenu.popup(pt.position.x, pt.position.y); }
                                        }

                                        Kit.DishContextMenu {
                                            id: pinMenu
                                            itemsProvider: function () { return page.appContextMenuItems(pinCell.modelData); }
                                            onActionTriggered: function (act) { page.runAppContextAction(pinCell.modelData, act); }
                                        }

                                        background: Item {
                                            Rectangle {
                                                anchors.fill: parent
                                                radius: Tokens.radiusTile
                                                color: page.fallbackTintFor(pinCell.modelData.fallbackAccentIndex)
                                                border.width: pinCard.hovered || pinCard.visualFocus ? 2 : 1
                                                border.color: pinCard.hovered || pinCard.visualFocus
                                                              ? Theme.primary : Theme.outline
                                                clip: true

                                                Image {
                                                    id: pinArtImg
                                                    anchors.fill: parent
                                                    source: pinCard.coverSrc
                                                    asynchronous: true
                                                    cache: true
                                                    fillMode: Image.PreserveAspectCrop
                                                    sourceSize.width: Math.max(1, Math.ceil(pinCard.width * Math.max(1.0, Screen.devicePixelRatio)))
                                                    sourceSize.height: Math.max(1, Math.ceil(pinCard.height * Math.max(1.0, Screen.devicePixelRatio)))
                                                    visible: pinCard.hasLoadedArt
                                                    Accessible.ignored: true
                                                }

                                                Rectangle {
                                                    anchors.fill: parent
                                                    visible: pinCard.hasLoadedArt
                                                    color: Tokens.artScrim
                                                    Accessible.ignored: true
                                                }
                                            }

                                            Face.FocusFace {
                                                anchors.fill: parent
                                                active: pinCard.visualFocus
                                                cornerRadius: Tokens.radiusTile
                                                contrastThemeActive: Theme.contrastThemeActive
                                                ringColor: Theme.focusRing
                                                innerColor: Theme.surface
                                            }
                                        }

                                        contentItem: Item {
                                            Kit.BrandGlyph {
                                                visible: !pinCard.hasLoadedArt
                                                glyph: String(pinCell.modelData.glyph || "app-desktop")
                                                width: Tokens.glyphLg
                                                height: Tokens.glyphLg
                                                anchors.centerIn: parent
                                                anchors.verticalCenterOffset: -Tokens.s4
                                            }

                                            RowLayout {
                                                anchors.left: parent.left
                                                anchors.right: parent.right
                                                anchors.bottom: parent.bottom
                                                anchors.margins: Tokens.s4
                                                spacing: Tokens.s2

                                                Label {
                                                    text: String(pinCell.modelData.name || pinCell.modelData.id || "")
                                                    color: pinCard.hasLoadedArt ? Tokens.artOnScrim : Theme.onSurface
                                                    font.pixelSize: Tokens.textBase
                                                    font.weight: Font.DemiBold
                                                    elide: Text.ElideRight
                                                    Layout.fillWidth: true
                                                }

                                                Label {
                                                    visible: Boolean(pinCell.modelData.hasCustomSettings)
                                                    text: qsTr("Custom")
                                                    color: pinCard.hasLoadedArt ? Tokens.artOnScrim : Theme.primary
                                                    font.pixelSize: Tokens.textCaption
                                                    font.weight: Font.DemiBold
                                                }
                                            }

                                            // Hover/focus 32x32 game settings gear button.
                                            AbstractButton {
                                                id: pinGearBtn
                                                objectName: "appSettingsGear_" + String(pinCell.modelData.id || "")
                                                visible: pinHover.hovered || pinCard.visualFocus || pinGearBtn.hovered || pinGearBtn.visualFocus || App.handheldMode
                                                anchors.top: parent.top
                                                anchors.right: parent.right
                                                anchors.margins: Tokens.s2
                                                implicitWidth: Tokens.minTouch
                                                implicitHeight: Tokens.minTouch
                                                hoverEnabled: true
                                                focusPolicy: Qt.StrongFocus
                                                Accessible.role: Accessible.Button
                                                Accessible.name: qsTr("Game settings")
                                                onClicked: page.openInspectorFor(String(pinCell.modelData.id || ""))

                                                background: Rectangle {
                                                    radius: Tokens.radiusControl
                                                    color: pinGearBtn.hovered ? Theme.primaryFill : Tokens.artScrim
                                                    border.width: 1
                                                    border.color: Theme.outline
                                                }
                                                contentItem: Item {
                                                    Kit.BrandGlyph {
                                                        glyph: "gear"
                                                        useCustomTint: true
                                                        tintColor: pinGearBtn.hovered ? Theme.onPrimaryFill : Tokens.artOnScrim
                                                        width: Tokens.glyphSm
                                                        height: Tokens.glyphSm
                                                        anchors.centerIn: parent
                                                    }
                                                }
                                                Kit.DishToolTip {
                                                    visible: pinGearBtn.hovered || pinGearBtn.visualFocus
                                                    text: qsTr("Game settings")
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // ── Responsive 2:3 Portrait Poster Grid ──────────────────
                    ColumnLayout {
                        visible: page.posters.length > 0
                        Layout.fillWidth: true
                        spacing: Tokens.s3

                        Kit.SectionHeader {
                            label: qsTr("Games and apps")
                            Layout.fillWidth: true
                        }

                        Kit.CardGrid {
                            id: posterGrid
                            objectName: "libraryPosterGrid"
                            Layout.fillWidth: true

                            readonly property int cols: Math.max(
                                2,
                                Math.floor((posterGrid.width + Tokens.cardGap)
                                           / (Tokens.posterCardMinWidth + Tokens.cardGap)))
                            readonly property real cardW: posterGrid.width > 0
                                ? Math.max(Tokens.posterCardMinWidth,
                                           Math.floor((posterGrid.width - (posterGrid.cols - 1) * Tokens.cardGap)
                                                      / posterGrid.cols))
                                : Tokens.posterCardMinWidth
                            readonly property real cardH: Math.round(posterGrid.cardW * 1.5)

                            Repeater {
                                model: page.posters

                                delegate: Item {
                                    id: posterCell
                                    required property var modelData
                                    width: posterGrid.cardW
                                    height: posterGrid.cardH

                                    AbstractButton {
                                        id: posterCard
                                        objectName: "libraryPosterCard_" + String(posterCell.modelData.id || "")
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        focusPolicy: Qt.StrongFocus
                                        Accessible.role: Accessible.Button
                                        Accessible.name: String(posterCell.modelData.name || posterCell.modelData.id || "")

                                        readonly property string coverUrl: String(posterCell.modelData.artCoverUrl || "")
                                        readonly property bool artReady: posterCard.coverUrl.length > 0
                                            && posterImage.status === Image.Ready
                                            && !Theme.contrastThemeActive
                                        readonly property bool isSelectedInInspector: page.inspectorOpen
                                            && page.selectedAppId === String(posterCell.modelData.id || "")
                                        readonly property var cornerBadges: page.badgeListFor(posterCell.modelData)

                                        onActiveFocusChanged: {
                                            if (posterCard.activeFocus)
                                                page.focusedAppId = String(posterCell.modelData.id || "");
                                        }
                                        onClicked: App.playScreenApp(page.pcId, String(posterCell.modelData.id || ""))
                                        Keys.onPressed: function (event) {
                                            if (event.key === Qt.Key_Menu
                                                    || (event.key === Qt.Key_F10 && (event.modifiers & Qt.ShiftModifier))) {
                                                if (posterMenu.popup(Tokens.s4, posterCard.height - Tokens.s4))
                                                    event.accepted = true;
                                            }
                                        }

                                        HoverHandler { id: posterHover; cursorShape: Qt.ArrowCursor }
                                        TapHandler {
                                            acceptedButtons: Qt.RightButton
                                            onTapped: function (pt) { posterMenu.popup(pt.position.x, pt.position.y); }
                                        }

                                        Kit.DishContextMenu {
                                            id: posterMenu
                                            itemsProvider: function () { return page.appContextMenuItems(posterCell.modelData); }
                                            onActionTriggered: function (act) { page.runAppContextAction(posterCell.modelData, act); }
                                        }

                                        background: Item {
                                            Rectangle {
                                                anchors.fill: parent
                                                radius: Tokens.radiusTile
                                                color: page.fallbackTintFor(posterCell.modelData.fallbackAccentIndex)
                                                border.width: posterCard.isSelectedInInspector
                                                              || posterCard.hovered
                                                              || posterCard.visualFocus ? 2 : 1
                                                border.color: posterCard.isSelectedInInspector
                                                              || posterCard.hovered
                                                              || posterCard.visualFocus
                                                              ? Theme.primary : Theme.outline
                                                clip: true

                                                // Deterministic typographic fallback monogram when no cover art exists.
                                                Text {
                                                    visible: !posterCard.artReady
                                                    anchors.centerIn: parent
                                                    anchors.verticalCenterOffset: -Tokens.s8
                                                    text: String(posterCell.modelData.fallbackMonogram || "")
                                                    font.pixelSize: Tokens.textTitle
                                                    font.weight: Font.Bold
                                                    color: Theme.mutedStrong
                                                    Accessible.ignored: true
                                                }

                                                Image {
                                                    id: posterImage
                                                    anchors.fill: parent
                                                    source: posterCard.coverUrl
                                                    asynchronous: true
                                                    cache: true
                                                    fillMode: Image.PreserveAspectCrop
                                                    sourceSize.width: Math.max(1, Math.ceil(posterCard.width * Math.max(1.0, Screen.devicePixelRatio)))
                                                    sourceSize.height: Math.max(1, Math.ceil(posterCard.height * Math.max(1.0, Screen.devicePixelRatio)))
                                                    visible: posterCard.artReady
                                                    Accessible.ignored: true
                                                }

                                                // Bottom title legibility scrim.
                                                Rectangle {
                                                    anchors.left: parent.left
                                                    anchors.right: parent.right
                                                    anchors.bottom: parent.bottom
                                                    height: Math.round(parent.height * 0.44)
                                                    color: posterCard.artReady ? Tokens.artScrim : Theme.surface
                                                    opacity: posterCard.artReady ? 1.0 : 0.92
                                                    Accessible.ignored: true
                                                }
                                            }

                                            Face.FocusFace {
                                                anchors.fill: parent
                                                active: posterCard.visualFocus
                                                cornerRadius: Tokens.radiusTile
                                                contrastThemeActive: Theme.contrastThemeActive
                                                ringColor: Theme.focusRing
                                                innerColor: Theme.surface
                                            }
                                        }

                                        contentItem: Item {
                                            // Top-left max-2 corner badges.
                                            Row {
                                                anchors.top: parent.top
                                                anchors.left: parent.left
                                                anchors.margins: Tokens.s2
                                                spacing: Tokens.s1

                                                Repeater {
                                                    model: posterCard.cornerBadges
                                                    delegate: Rectangle {
                                                        id: badgeRect
                                                        required property var modelData
                                                        radius: Tokens.radiusChip
                                                        color: String(badgeRect.modelData.tone) === "success"
                                                               ? Theme.success
                                                               : String(badgeRect.modelData.tone) === "primary"
                                                                 ? Theme.primary
                                                                 : Tokens.artScrim
                                                        implicitWidth: badgeTxt.implicitWidth + Tokens.s3
                                                        implicitHeight: badgeTxt.implicitHeight + Tokens.s1

                                                        Text {
                                                            id: badgeTxt
                                                            anchors.centerIn: parent
                                                            text: String(badgeRect.modelData.text || "")
                                                            font.pixelSize: Tokens.textCaption
                                                            font.weight: Font.DemiBold
                                                            color: String(badgeRect.modelData.tone) === "primary"
                                                                   ? Theme.onPrimary
                                                                   : Tokens.artOnScrim
                                                        }
                                                    }
                                                }
                                            }

                                            // Top-right 32x32 game settings gear button revealed on hover/focus.
                                            AbstractButton {
                                                id: gearBtn
                                                objectName: "posterGearBtn_" + String(posterCell.modelData.id || "")
                                                visible: posterHover.hovered || posterCard.visualFocus || gearBtn.hovered || gearBtn.visualFocus || App.handheldMode
                                                anchors.top: parent.top
                                                anchors.right: parent.right
                                                anchors.margins: Tokens.s2
                                                implicitWidth: Tokens.minTouch
                                                implicitHeight: Tokens.minTouch
                                                hoverEnabled: true
                                                focusPolicy: Qt.StrongFocus
                                                Accessible.role: Accessible.Button
                                                Accessible.name: qsTr("Game settings")
                                                onClicked: page.openInspectorFor(String(posterCell.modelData.id || ""))

                                                background: Rectangle {
                                                    radius: Tokens.radiusControl
                                                    color: gearBtn.hovered ? Theme.primaryFill : Tokens.artScrim
                                                    border.width: 1
                                                    border.color: Theme.outline
                                                }
                                                contentItem: Item {
                                                    Kit.BrandGlyph {
                                                        glyph: "gear"
                                                        useCustomTint: true
                                                        tintColor: gearBtn.hovered ? Theme.onPrimaryFill : Tokens.artOnScrim
                                                        width: Tokens.glyphSm
                                                        height: Tokens.glyphSm
                                                        anchors.centerIn: parent
                                                    }
                                                }
                                                Kit.DishToolTip {
                                                    visible: gearBtn.hovered || gearBtn.visualFocus
                                                    text: qsTr("Game settings")
                                                }
                                            }

                                            // Bottom title + hover Play cue.
                                            ColumnLayout {
                                                anchors.left: parent.left
                                                anchors.right: parent.right
                                                anchors.bottom: parent.bottom
                                                anchors.margins: Tokens.s3
                                                spacing: Tokens.s1

                                                Label {
                                                    text: String(posterCell.modelData.name || posterCell.modelData.id || "")
                                                    color: posterCard.artReady ? Tokens.artOnScrim : Theme.onSurface
                                                    font.pixelSize: Tokens.textDetail
                                                    font.weight: Font.DemiBold
                                                    maximumLineCount: 2
                                                    wrapMode: Text.Wrap
                                                    elide: Text.ElideRight
                                                    Layout.fillWidth: true
                                                }

                                                Label {
                                                    visible: posterHover.hovered || posterCard.visualFocus
                                                    text: qsTr("Play")
                                                    color: posterCard.artReady ? Tokens.artOnScrim : Theme.primary
                                                    font.pixelSize: Tokens.textCaption
                                                    font.weight: Font.DemiBold
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // ── Empty filtered state ─────────────────────────────────
                    Kit.Card {
                        visible: !page.isScanning && !page.hasAnyFilteredResults
                        Layout.fillWidth: true
                        contentItem: Kit.EmptyState {
                            glyph: "apps"
                            title: page.hasActiveFilter
                                   ? qsTr("No matching apps")
                                   : qsTr("No apps found on %1").arg(page.pcLabel)
                            body: page.hasActiveFilter
                                  ? qsTr("Try clearing your search or choosing another filter.")
                                  : qsTr("Refresh the library or check Satellite on this PC.")
                            actionText: page.hasActiveFilter ? qsTr("Clear filters") : qsTr("Refresh library")
                            showAction: true
                            onActionRequested: {
                                if (page.hasActiveFilter)
                                    page.clearFilters();
                                else
                                    App.refreshAppLibrary(page.pcId);
                            }
                        }
                    }
                }
            }

            // ── Trailing 340 px Game Detail & Per-Game Settings Drawer ───────
            Rectangle {
                id: inspectorDrawer
                objectName: "gameInspectorDrawer"
                visible: page.inspectorOpen && page.selectedApp !== null
                Layout.preferredWidth: page.narrowViewport ? splitRoot.width : Tokens.desktopInspectorWidth
                Layout.fillWidth: page.narrowViewport
                Layout.fillHeight: true
                radius: Tokens.radiusCard
                color: Theme.surface
                border.width: Theme.contrastThemeActive ? 2 : 1
                border.color: Theme.outline

                ScrollView {
                    id: inspectorScroll
                    anchors.fill: parent
                    anchors.margins: Tokens.s5
                    contentWidth: availableWidth
                    clip: true

                    ColumnLayout {
                        width: inspectorScroll.availableWidth
                        spacing: Tokens.s5

                        // Header bar with Close button.
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s3

                            Label {
                                text: qsTr("Game settings")
                                font.pixelSize: Tokens.textHeading
                                font.weight: Font.DemiBold
                                color: Theme.onSurface
                                Layout.fillWidth: true
                            }

                            Kit.OutlineButton {
                                objectName: "gameInspectorCloseButton"
                                size: Kit.DishButton.Small
                                text: qsTr("Close")
                                onClicked: page.closeInspector()
                            }
                        }

                        // 16:9 Hero artwork banner.
                        Rectangle {
                            id: heroBanner
                            Layout.fillWidth: true
                            implicitHeight: Math.round(inspectorScroll.availableWidth * 9 / 16)
                            radius: Tokens.radiusTile
                            color: page.selectedApp
                                   ? page.fallbackTintFor(page.selectedApp.fallbackAccentIndex)
                                   : Theme.surfaceDim
                            border.width: 1
                            border.color: Theme.outline
                            clip: true

                            readonly property string heroUrl: page.selectedApp
                                ? String(page.selectedApp.artHeroUrl || page.selectedApp.artCoverUrl || "")
                                : ""
                            readonly property string logoUrl: page.selectedApp
                                ? String(page.selectedApp.artLogoUrl || "")
                                : ""
                            readonly property bool heroReady: heroBanner.heroUrl.length > 0
                                && heroImage.status === Image.Ready
                                && !Theme.contrastThemeActive
                            readonly property bool logoReady: heroBanner.logoUrl.length > 0
                                && logoImage.status === Image.Ready
                                && !Theme.contrastThemeActive

                            Image {
                                id: heroImage
                                anchors.fill: parent
                                source: heroBanner.heroUrl
                                asynchronous: true
                                cache: true
                                fillMode: Image.PreserveAspectCrop
                                sourceSize.width: Math.max(1, Math.ceil(heroBanner.width * Math.max(1.0, Screen.devicePixelRatio)))
                                sourceSize.height: Math.max(1, Math.ceil(heroBanner.height * Math.max(1.0, Screen.devicePixelRatio)))
                                visible: heroBanner.heroReady
                                Accessible.ignored: true
                            }

                            Rectangle {
                                anchors.fill: parent
                                visible: heroBanner.heroReady
                                color: Tokens.artScrim
                                Accessible.ignored: true
                            }

                            Image {
                                id: logoImage
                                anchors.left: parent.left
                                anchors.bottom: parent.bottom
                                anchors.margins: Tokens.s4
                                width: Math.round(parent.width * 0.65)
                                height: Math.round(parent.height * 0.45)
                                source: heroBanner.logoUrl
                                asynchronous: true
                                cache: true
                                fillMode: Image.PreserveAspectFit
                                horizontalAlignment: Image.AlignLeft
                                verticalAlignment: Image.AlignBottom
                                sourceSize.width: Math.max(1, Math.ceil(width * Math.max(1.0, Screen.devicePixelRatio)))
                                sourceSize.height: Math.max(1, Math.ceil(height * Math.max(1.0, Screen.devicePixelRatio)))
                                visible: heroBanner.logoReady
                                Accessible.ignored: true
                            }

                            Label {
                                visible: !heroBanner.logoReady
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.bottom: parent.bottom
                                anchors.margins: Tokens.s4
                                text: page.selectedApp ? String(page.selectedApp.name || page.selectedApp.id || "") : ""
                                color: heroBanner.heroReady ? Tokens.artOnScrim : Theme.onSurface
                                font.pixelSize: Tokens.textHeading
                                font.weight: Font.DemiBold
                                wrapMode: Text.WordWrap
                            }
                        }

                        // Primary Play + Running close actions.
                        Flow {
                            Layout.fillWidth: true
                            spacing: Tokens.s3

                            Kit.DishButton {
                                objectName: "gameInspectorPlayButton"
                                text: qsTr("Play")
                                variant: Kit.DishButton.Primary
                                onClicked: {
                                    if (page.selectedApp)
                                        App.playScreenApp(page.pcId, String(page.selectedApp.id || ""));
                                }
                            }

                            Kit.DishButton {
                                visible: page.selectedApp !== null && Boolean(page.selectedApp.canClose)
                                text: qsTr("Close app")
                                variant: Kit.DishButton.Outline
                                onClicked: {
                                    page.pendingCloseAppId = String(page.selectedApp.id || "");
                                    page.pendingCloseAppName = String(page.selectedApp.name || page.selectedApp.id || "");
                                    closeAppConfirm.open();
                                }
                            }

                            Kit.DishButton {
                                visible: page.selectedApp !== null && Boolean(page.selectedApp.canForceClose)
                                text: qsTr("Force close")
                                variant: Kit.DishButton.Destructive
                                onClicked: {
                                    page.pendingForceCloseAppId = String(page.selectedApp.id || "");
                                    page.pendingForceCloseAppName = String(page.selectedApp.name || page.selectedApp.id || "");
                                    forceCloseConfirm.open();
                                }
                            }
                        }

                        // Metadata facts strip (omits absent facts cleanly).
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s2
                            visible: page.selectedApp !== null

                            Flow {
                                Layout.fillWidth: true
                                spacing: Tokens.s2

                                Kit.CapabilityChip {
                                    visible: page.selectedApp !== null && String(page.selectedApp.source || "").length > 0
                                    text: page.selectedApp ? page.sourceDisplayName(page.selectedApp.source) : ""
                                    tone: Kit.CapabilityChip.Present
                                }
                                Kit.CapabilityChip {
                                    visible: page.selectedApp !== null && Boolean(page.selectedApp.hdrSupported)
                                    text: qsTr("HDR")
                                    tone: Kit.CapabilityChip.Present
                                }
                                Kit.CapabilityChip {
                                    visible: page.selectedApp !== null && Number(page.selectedApp.releaseYear || 0) > 0
                                    text: page.selectedApp ? String(page.selectedApp.releaseYear) : ""
                                    tone: Kit.CapabilityChip.Absent
                                }
                            }

                            Label {
                                visible: page.selectedApp !== null
                                         && String(page.selectedApp.lastPlayedText || "").length > 0
                                text: qsTr("Last played %1").arg(page.selectedApp ? String(page.selectedApp.lastPlayedText || "") : "")
                                font.pixelSize: Tokens.textDetail
                                color: Theme.mutedStrong
                                Layout.fillWidth: true
                            }

                            Label {
                                visible: page.selectedApp !== null
                                         && String(page.selectedApp.playtimeText || "").length > 0
                                text: qsTr("Playtime %1").arg(page.selectedApp ? String(page.selectedApp.playtimeText || "") : "")
                                font.pixelSize: Tokens.textDetail
                                color: Theme.mutedStrong
                                Layout.fillWidth: true
                            }

                            Label {
                                visible: page.selectedApp !== null
                                         && String(page.selectedApp.sizeText || "").length > 0
                                text: qsTr("Install size %1").arg(page.selectedApp ? String(page.selectedApp.sizeText || "") : "")
                                font.pixelSize: Tokens.textDetail
                                color: Theme.mutedStrong
                                Layout.fillWidth: true
                            }

                            Label {
                                visible: page.selectedApp !== null
                                         && (page.selectedApp.genres || []).length > 0
                                text: page.selectedApp ? (page.selectedApp.genres || []).join(" · ") : ""
                                font.pixelSize: Tokens.textDetail
                                color: Theme.muted
                                wrapMode: Text.WordWrap
                                Layout.fillWidth: true
                            }
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: 1
                            color: Theme.outlineSubtle
                        }

                        // Sparse per-game D-103 overrides.
                        StreamSettingsEditor {
                            id: perGameEditor
                            objectName: "perGameStreamSettingsEditor"
                            Layout.fillWidth: true
                            tier: "game"
                            compact: true
                            isMoonlight: App.isMoonlightHost(page.pcId)
                            settingsMap: page.selectedGameSettings
                            autoDisplaySummary: App.autoDisplaySummary
                            onSaveRequested: function (nextOverrides) {
                                App.savePerGameStreamSettings(page.pcId, page.selectedAppId, nextOverrides);
                            }
                            onResetRequested: {
                                App.resetPerGameStreamSettings(page.pcId, page.selectedAppId);
                            }
                        }
                    }
                }
            }
        }
    }

    Kit.ConfirmDialog {
        id: closeAppConfirm
        eyebrow: qsTr("Close app")
        heading: qsTr("Close %1?").arg(page.pendingCloseAppName)
        bodyText: qsTr("The PC asks the app to close. Anything not saved in the app may be lost.")
        acceptText: qsTr("Close app")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onAccepted: {
            closeAppConfirm.close();
            if (page.pcId.length > 0 && page.pendingCloseAppId.length > 0)
                App.closeScreenApp(page.pcId, page.pendingCloseAppId);
        }
    }

    Kit.ConfirmDialog {
        id: forceCloseConfirm
        eyebrow: qsTr("Force close")
        heading: qsTr("Force close %1?").arg(page.pendingForceCloseAppName)
        bodyText: qsTr("Unsaved progress in %1 will be lost.").arg(page.pendingForceCloseAppName)
        acceptText: qsTr("Force close")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onAccepted: {
            forceCloseConfirm.close();
            if (page.pcId.length > 0 && page.pendingForceCloseAppId.length > 0)
                App.forceCloseScreenApp(page.pcId, page.pendingForceCloseAppId);
        }
    }
}
