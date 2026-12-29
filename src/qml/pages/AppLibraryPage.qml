// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// AppLibraryPage: Full-page D-104 virtualized offline rich game library for a
// PC, pushed on the main shell StackView. Uses a top-level virtualized QML
// GridView backed by typed C++ App.library.gamesModel (QAbstractListModel with surgical
// dataChanged) and a horizontal ListView launcher rail backed by
// App.library.launchersModel inside GridView.header. Features canonical FNV-1a 64-bit
// gradient fallbacks (Theme.fallbackStart / Theme.fallbackEnd + monogram),
// portrait-in-landscape blur+fit framing on 16:9 launcher cards, Favorites
// chip + toggle, trailing 340 px Game Detail & Per-Game Stream Settings Drawer,
// and full D-100 GamepadNavBridge (A Play · X Game settings · Y Filter · B Back).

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
    property int screenRevision: 0

    readonly property var multiStreamInfo: {
        void page.libraryRevision;
        void page.screenRevision;
        return page.pcId.length > 0 ? App.play.multiStreamInfoFor(page.pcId) : ({});
    }
    readonly property string primaryCtaToken: String(page.multiStreamInfo.primaryCta || "play")
    readonly property string secondaryCtaToken: String(page.multiStreamInfo.secondaryCta || "")

    property bool inspectorOpen: false
    property string selectedAppId: ""
    property string focusedAppId: ""
    property Item _inspectorOpener: null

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

    readonly property var libraryMeta: {
        void page.libraryRevision;
        void page.settingsRevision;
        return App.library.appLibraryView(page.pcId, "", "all", "default");
    }
    readonly property bool isScanning: Boolean(page.libraryMeta.scanning)
    readonly property var availableSources: page.libraryMeta.availableSources || []
    readonly property bool hasAnyFilteredResults: App.library.gamesModel.count > 0 || App.library.launchersModel.count > 0
    readonly property bool hasActiveFilter: page.searchQuery.trim().length > 0
                                            || page.activeFilterChip !== "all"

    readonly property var filterChips: {
        const out = [
            { token: "all", label: qsTr("All") },
            { token: "favorites", label: qsTr("Favorites") },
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
        void page.libraryRevision;
        void page.settingsRevision;
        const target = page.selectedAppId;
        if (target.length === 0)
            return null;
        const pinned = page.libraryMeta.pinnedTop || [];
        for (let i = 0; i < pinned.length; ++i) {
            if (String(pinned[i].id || "") === target)
                return pinned[i];
        }
        const posters = page.libraryMeta.posters || [];
        for (let i = 0; i < posters.length; ++i) {
            if (String(posters[i].id || "") === target)
                return posters[i];
        }
        const all = App.library.allAppsForPc(page.pcId);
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
        return App.streamSettings.perGameStreamSettings(page.pcId, page.selectedAppId);
    }

    readonly property bool narrowViewport: page.width < Math.round(860 * Tokens.textScale)

    function syncModelFilters() {
        App.library.gamesModel.searchQuery = page.searchQuery;
        App.library.launchersModel.searchQuery = page.searchQuery;
        App.library.gamesModel.favoritesOnly = (page.activeFilterChip === "favorites");
        App.library.launchersModel.favoritesOnly = (page.activeFilterChip === "favorites");
        App.library.gamesModel.sourceFilter = page.activeFilterChip;
        App.library.launchersModel.sourceFilter = page.activeFilterChip;
        App.library.gamesModel.sortBy = page.sortMode;
    }

    onSearchQueryChanged: page.syncModelFilters()
    onActiveFilterChipChanged: page.syncModelFilters()
    onSortModeChanged: page.syncModelFilters()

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

    function launchOrJoinApp(appId) {
        if (!page.pcId || !appId)
            return;
        const decision = App.play.requestPlayOrJoin(page.pcId, appId);
        if (decision && decision.action === "openJoinDialog") {
            libraryMultiStreamJoinDialog.openFor(page.pcId, page.pcLabel, appId);
        } else if (decision && decision.action === "openCompanionRemote" && page.shellApi) {
            page.shellApi.openPcDetail(page.pcId, page.pcLabel, true);
        }
    }

    function openInspectorFor(appId) {
        if (!appId || appId.length === 0)
            return;
        const win = page.Window.window;
        page._inspectorOpener = win ? win.activeFocusItem : null;
        page.selectedAppId = appId;
        page.inspectorOpen = true;
    }

    function closeInspector() {
        page.inspectorOpen = false;
        const opener = page._inspectorOpener;
        page._inspectorOpener = null;
        if (opener && opener.visible && opener.enabled
                && typeof opener.forceActiveFocus === "function") {
            Qt.callLater(function () {
                if (opener && opener.visible)
                    opener.forceActiveFocus(Qt.BacktabFocusReason);
            });
        }
    }

    function clearFilters() {
        page.searchQuery = "";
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
        let candidate = page.focusedAppId;
        if (candidate.length === 0 && App.library.gamesModel.count > 0) {
            const firstGame = App.library.gamesModel.get(0);
            candidate = String(firstGame.id || firstGame.appId || "");
        }
        if (candidate.length === 0 && App.library.launchersModel.count > 0) {
            const firstLauncher = App.library.launchersModel.get(0);
            candidate = String(firstLauncher.id || firstLauncher.appId || "");
        }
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
        if (libraryMultiStreamJoinDialog.visible) {
            libraryMultiStreamJoinDialog.close();
            return true;
        }
        if (page.inspectorOpen) {
            page.closeInspector();
            return true;
        }
        return false;
    }

    function appContextMenuItems(running, closable, stillRunning, isDesktop) {
        const raw = App.library.libraryAppContextMenuItems(running, closable, stillRunning, isDesktop);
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

    function runAppContextAction(appId, appName, actionId) {
        if (actionId === "play") {
            page.launchOrJoinApp(appId);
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

    function badgeListFor(running, hdrSupported, hasCustomSettings, source) {
        const badges = [];
        if (running)
            badges.push({ text: qsTr("Running"), tone: "success" });
        else if (hdrSupported)
            badges.push({ text: qsTr("HDR"), tone: "neutral" });
        if (badges.length < 2 && hasCustomSettings)
            badges.push({ text: qsTr("Custom"), tone: "primary" });
        else if (badges.length < 2 && source.length > 0 && source !== "moonlight")
            badges.push({ text: page.sourceDisplayName(source), tone: "neutral" });
        return badges;
    }

    Component.onCompleted: {
        if (page.pcId.length > 0) {
            App.library.bindLibraryPc(page.pcId);
            App.library.refreshAppLibrary(page.pcId);
        }
        page.syncModelFilters();
    }

    Connections { target: App.connections; function onMoonlightAppsChanged(changedPcId) { if (changedPcId === page.pcId) page.libraryRevision += 1; } }
    Connections { target: App.play; function onScreenStateChanged() { page.libraryRevision += 1; } }
    Connections {
        target: App.library
        function onAppLibraryChanged(changedPcId) { if (changedPcId.length === 0 || changedPcId === page.pcId) page.libraryRevision += 1; }
    }
    Connections {
        target: App.streamSettings
        function onStreamSettingsChanged() { page.settingsRevision += 1; if (page.pcId.length > 0) App.library.bindLibraryPc(page.pcId); }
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

            // ── Primary virtualized GridView library pane ────────────────────
            Item {
                id: gridHost
                Layout.fillWidth: true
                Layout.fillHeight: true
                visible: !(page.narrowViewport && page.inspectorOpen)

                GridView {
                    id: posterGrid
                    objectName: "libraryPosterGrid"
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    anchors.left: parent.left
                    width: Math.min(Tokens.contentMaxGrid, gridHost.width)
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    model: App.library.gamesModel

                    readonly property real gap: Tokens.cardGap
                    readonly property int cols: Math.max(
                        2,
                        Math.floor((posterGrid.width + posterGrid.gap)
                                   / (Tokens.posterCardMinWidth + posterGrid.gap)))
                    readonly property real cardW: posterGrid.width > 0
                        ? Math.max(Tokens.posterCardMinWidth,
                                   Math.floor((posterGrid.width - (posterGrid.cols - 1) * posterGrid.gap)
                                              / posterGrid.cols))
                        : Tokens.posterCardMinWidth
                    readonly property real cardH: Math.round(posterGrid.cardW * 1.5)

                    cellWidth: Math.floor(posterGrid.cardW + posterGrid.gap)
                    cellHeight: Math.floor(posterGrid.cardH + posterGrid.gap)
                    cacheBuffer: posterGrid.cellHeight * 2

                    ScrollBar.vertical: ScrollBar {
                        policy: ScrollBar.AsNeeded
                    }

                    header: ColumnLayout {
                        id: libraryHeader
                        width: posterGrid.width
                        spacing: Tokens.s5

                        // ── Toolbar: Search, Sort, Refresh ───────────────────
                        GridLayout {
                            Layout.fillWidth: true
                            columns: libraryHeader.width < Math.round(620 * Tokens.textScale) ? 1 : 3
                            columnSpacing: Tokens.s4
                            rowSpacing: Tokens.s3

                            Kit.KitTextField {
                                id: searchField
                                objectName: "librarySearchField"
                                Layout.fillWidth: true
                                text: page.searchQuery
                                placeholderText: qsTr("Search library")
                                Accessible.name: qsTr("Search library")
                                onTextChanged: {
                                    if (page.searchQuery !== searchField.text)
                                        page.searchQuery = searchField.text;
                                }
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
                                onClicked: App.library.refreshAppLibrary(page.pcId)
                            }
                        }

                        // ── Filter chips (All, Favorites, Installed, Running, Sources, Custom) ─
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

                        // ── Calm scanning indicator ──────────────────────────
                        Kit.LoadingSpinner {
                            visible: page.isScanning && !page.hasAnyFilteredResults
                            running: visible
                            text: qsTr("Scanning library…")
                            Layout.fillWidth: true
                        }

                        // ── Horizontal 16:9 Launchers & Desktop Rail ─────────
                        ColumnLayout {
                            visible: App.library.launchersModel.count > 0
                            Layout.fillWidth: true
                            spacing: Tokens.s3

                            Kit.SectionHeader {
                                label: qsTr("Desktop and launchers")
                                Layout.fillWidth: true
                            }

                            ListView {
                                id: launcherRail
                                objectName: "libraryLauncherRail"
                                Layout.fillWidth: true
                                readonly property real tileW: Math.min(
                                    Tokens.cardWidth,
                                    Math.max(Tokens.posterCardMinWidth * 1.5,
                                             Math.round(launcherRail.width / 3.1)))
                                readonly property real tileH: Math.round(launcherRail.tileW * 9 / 16)
                                implicitHeight: launcherRail.tileH
                                orientation: ListView.Horizontal
                                spacing: Tokens.cardGap
                                clip: true
                                boundsBehavior: Flickable.StopAtBounds
                                model: App.library.launchersModel

                                delegate: Item {
                                    id: pinCell
                                    required property string appId
                                    required property string name
                                    required property string kind
                                    required property bool running
                                    required property bool closable
                                    required property string closeState
                                    required property string artUrl
                                    required property string heroUrl
                                    required property string artAspect
                                    required property int fallbackIndex
                                    required property string monogram
                                    required property bool hasCustomSettings

                                    width: launcherRail.tileW
                                    height: launcherRail.tileH

                                    AbstractButton {
                                        id: pinCard
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        focusPolicy: Qt.StrongFocus
                                        Accessible.role: Accessible.Button
                                        Accessible.name: pinCell.name.length > 0 ? pinCell.name : pinCell.appId

                                        readonly property string coverSrc: pinCell.heroUrl.length > 0
                                            ? pinCell.heroUrl : pinCell.artUrl
                                        readonly property bool hasLoadedArt: pinCard.coverSrc.length > 0
                                            && pinArtImg.status === Image.Ready
                                            && !Theme.contrastThemeActive
                                        readonly property bool portraitInWide: pinCard.hasLoadedArt
                                            && pinCell.heroUrl.length === 0
                                            && (pinCell.artAspect === "2:3"
                                                || pinCell.artAspect === "portrait"
                                                || (pinCell.artAspect.length === 0
                                                    && pinArtImg.implicitHeight > pinArtImg.implicitWidth))

                                        onActiveFocusChanged: {
                                            if (pinCard.activeFocus)
                                                page.focusedAppId = pinCell.appId;
                                        }
                                        onClicked: page.launchOrJoinApp(pinCell.appId)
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
                                            itemsProvider: function () {
                                                return page.appContextMenuItems(
                                                    pinCell.running, pinCell.closable,
                                                    pinCell.closeState === "stillRunning",
                                                    pinCell.kind === "desktop" || pinCell.appId === "desktop");
                                            }
                                            onActionTriggered: function (act) {
                                                page.runAppContextAction(pinCell.appId, pinCell.name, act);
                                            }
                                        }

                                        background: Item {
                                            Rectangle {
                                                anchors.fill: parent
                                                radius: Tokens.radiusTile
                                                color: Theme.surfaceDim
                                                border.width: pinCard.hovered || pinCard.visualFocus ? 2 : 1
                                                border.color: pinCard.hovered || pinCard.visualFocus
                                                              ? Theme.primary : Theme.outline
                                                clip: true

                                                // Canonical FNV-1a 64-bit gradient fallback.
                                                Rectangle {
                                                    anchors.fill: parent
                                                    visible: !pinCard.hasLoadedArt && !Theme.contrastThemeActive
                                                    gradient: Gradient {
                                                        GradientStop { position: 0.0; color: Theme.fallbackStart(pinCell.fallbackIndex) }
                                                        GradientStop { position: 1.0; color: Theme.fallbackEnd(pinCell.fallbackIndex) }
                                                    }
                                                    Accessible.ignored: true
                                                }

                                                Image {
                                                    id: pinArtImg
                                                    anchors.fill: parent
                                                    source: pinCard.coverSrc
                                                    asynchronous: true
                                                    cache: true
                                                    fillMode: Image.PreserveAspectCrop
                                                    opacity: pinCard.portraitInWide ? 0.35 : 1.0
                                                    sourceSize.width: Math.max(1, Math.ceil(pinCard.width * Math.max(1.0, Screen.devicePixelRatio)))
                                                    sourceSize.height: Math.max(1, Math.ceil(pinCard.height * Math.max(1.0, Screen.devicePixelRatio)))
                                                    visible: pinCard.hasLoadedArt
                                                    Accessible.ignored: true
                                                }

                                                // Portrait-in-landscape blur+fit foreground when only 2:3 art exists.
                                                Image {
                                                    anchors.fill: parent
                                                    anchors.margins: Tokens.s2
                                                    source: pinCard.portraitInWide ? pinCard.coverSrc : ""
                                                    asynchronous: true
                                                    cache: true
                                                    fillMode: Image.PreserveAspectFit
                                                    visible: pinCard.portraitInWide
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
                                            Text {
                                                visible: !pinCard.hasLoadedArt && pinCell.monogram.length > 0
                                                text: pinCell.monogram
                                                font.pixelSize: Tokens.textTitle
                                                font.weight: Font.Bold
                                                color: Theme.contrastThemeActive ? Theme.onSurface : Tokens.artOnScrim
                                                anchors.centerIn: parent
                                                anchors.verticalCenterOffset: -Tokens.s4
                                                Accessible.ignored: true
                                            }

                                            RowLayout {
                                                anchors.left: parent.left
                                                anchors.right: parent.right
                                                anchors.bottom: parent.bottom
                                                anchors.margins: Tokens.s4
                                                spacing: Tokens.s2

                                                Label {
                                                    text: pinCell.name.length > 0 ? pinCell.name : pinCell.appId
                                                    color: Theme.contrastThemeActive ? Theme.onSurface : Tokens.artOnScrim
                                                    font.pixelSize: Tokens.textBase
                                                    font.weight: Font.DemiBold
                                                    elide: Text.ElideRight
                                                    Layout.fillWidth: true
                                                }

                                                Label {
                                                    visible: pinCell.hasCustomSettings
                                                    text: qsTr("Custom")
                                                    color: Theme.contrastThemeActive ? Theme.onSurface : Tokens.artOnScrim
                                                    font.pixelSize: Tokens.textCaption
                                                    font.weight: Font.DemiBold
                                                }
                                            }

                                            AbstractButton {
                                                id: pinGearBtn
                                                objectName: "appSettingsGear_" + pinCell.appId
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
                                                onClicked: page.openInspectorFor(pinCell.appId)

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

                        Kit.SectionHeader {
                            visible: App.library.gamesModel.count > 0
                            label: qsTr("Games and apps")
                            Layout.fillWidth: true
                            Layout.bottomMargin: Tokens.s2
                        }
                    }

                    delegate: Item {
                        id: posterCell
                        required property string appId
                        required property string name
                        required property string kind
                        required property string source
                        required property bool running
                        required property bool closable
                        required property string closeState
                        required property bool favorite
                        required property string artUrl
                        required property int fallbackIndex
                        required property string monogram
                        required property bool hdrSupported
                        required property bool hasCustomSettings

                        width: posterGrid.cellWidth
                        height: posterGrid.cellHeight

                        AbstractButton {
                            id: posterCard
                            objectName: "libraryPosterCard_" + posterCell.appId
                            x: 0
                            y: 0
                            width: posterGrid.cardW
                            height: posterGrid.cardH
                            hoverEnabled: true
                            focusPolicy: Qt.StrongFocus
                            Accessible.role: Accessible.Button
                            Accessible.name: posterCell.name.length > 0 ? posterCell.name : posterCell.appId

                            readonly property bool artReady: posterCell.artUrl.length > 0
                                && posterImage.status === Image.Ready
                                && !Theme.contrastThemeActive
                            readonly property bool isSelectedInInspector: page.inspectorOpen
                                && page.selectedAppId === posterCell.appId
                            readonly property var cornerBadges: page.badgeListFor(
                                posterCell.running, posterCell.hdrSupported,
                                posterCell.hasCustomSettings, posterCell.source)

                            onActiveFocusChanged: {
                                if (posterCard.activeFocus)
                                    page.focusedAppId = posterCell.appId;
                            }
                            onClicked: page.launchOrJoinApp(posterCell.appId)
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
                                itemsProvider: function () {
                                    return page.appContextMenuItems(
                                        posterCell.running, posterCell.closable,
                                        posterCell.closeState === "stillRunning",
                                        posterCell.kind === "desktop" || posterCell.appId === "desktop");
                                }
                                onActionTriggered: function (act) {
                                    page.runAppContextAction(posterCell.appId, posterCell.name, act);
                                }
                            }

                            background: Item {
                                Rectangle {
                                    anchors.fill: parent
                                    radius: Tokens.radiusTile
                                    color: Theme.surfaceDim
                                    border.width: posterCard.isSelectedInInspector
                                                  || posterCard.hovered
                                                  || posterCard.visualFocus ? 2 : 1
                                    border.color: posterCard.isSelectedInInspector
                                                  || posterCard.hovered
                                                  || posterCard.visualFocus
                                                  ? Theme.primary : Theme.outline
                                    clip: true

                                    // Canonical FNV-1a 64-bit gradient fallback.
                                    Rectangle {
                                        anchors.fill: parent
                                        visible: !posterCard.artReady && !Theme.contrastThemeActive
                                        gradient: Gradient {
                                            GradientStop { position: 0.0; color: Theme.fallbackStart(posterCell.fallbackIndex) }
                                            GradientStop { position: 1.0; color: Theme.fallbackEnd(posterCell.fallbackIndex) }
                                        }
                                        Accessible.ignored: true
                                    }

                                    Text {
                                        visible: !posterCard.artReady
                                        anchors.centerIn: parent
                                        anchors.verticalCenterOffset: -Tokens.s8
                                        text: posterCell.monogram
                                        font.pixelSize: Tokens.textTitle
                                        font.weight: Font.Bold
                                        color: Theme.contrastThemeActive ? Theme.onSurface : Tokens.artOnScrim
                                        Accessible.ignored: true
                                    }

                                    Image {
                                        id: posterImage
                                        anchors.fill: parent
                                        source: posterCell.artUrl
                                        asynchronous: true
                                        cache: true
                                        fillMode: Image.PreserveAspectCrop
                                        sourceSize.width: Math.max(1, Math.ceil(posterCard.width * Math.max(1.0, Screen.devicePixelRatio)))
                                        sourceSize.height: Math.max(1, Math.ceil(posterCard.height * Math.max(1.0, Screen.devicePixelRatio)))
                                        visible: posterCard.artReady
                                        Accessible.ignored: true
                                    }

                                    Rectangle {
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.bottom: parent.bottom
                                        height: Math.round(parent.height * 0.44)
                                        color: Theme.contrastThemeActive ? Theme.surface : Tokens.artScrim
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

                                // Top-right Favorite + Game settings buttons.
                                Row {
                                    anchors.top: parent.top
                                    anchors.right: parent.right
                                    anchors.margins: Tokens.s2
                                    spacing: Tokens.s1

                                    AbstractButton {
                                        id: favBtn
                                        objectName: "posterFavBtn_" + posterCell.appId
                                        visible: posterCell.favorite || posterHover.hovered || posterCard.visualFocus || favBtn.hovered || favBtn.visualFocus || App.handheldMode
                                        implicitWidth: Tokens.minTouch
                                        implicitHeight: Tokens.minTouch
                                        hoverEnabled: true
                                        focusPolicy: Qt.StrongFocus
                                        Accessible.role: Accessible.CheckBox
                                        Accessible.checked: posterCell.favorite
                                        Accessible.name: posterCell.favorite ? qsTr("Remove from favorites") : qsTr("Add to favorites")
                                        onClicked: App.library.toggleAppFavorite(page.pcId, posterCell.appId)

                                        background: Rectangle {
                                            radius: Tokens.radiusControl
                                            color: favBtn.hovered ? Theme.primaryFill : Tokens.artScrim
                                            border.width: 1
                                            border.color: Theme.outline
                                        }
                                        contentItem: Text {
                                            text: posterCell.favorite ? "★" : "☆"
                                            color: posterCell.favorite ? Theme.warning : Tokens.artOnScrim
                                            font.pixelSize: Tokens.textBody
                                            horizontalAlignment: Text.AlignHCenter
                                            verticalAlignment: Text.AlignVCenter
                                        }
                                    }

                                    AbstractButton {
                                        id: gearBtn
                                        objectName: "posterGearBtn_" + posterCell.appId
                                        visible: posterHover.hovered || posterCard.visualFocus || gearBtn.hovered || gearBtn.visualFocus || App.handheldMode
                                        implicitWidth: Tokens.minTouch
                                        implicitHeight: Tokens.minTouch
                                        hoverEnabled: true
                                        focusPolicy: Qt.StrongFocus
                                        Accessible.role: Accessible.Button
                                        Accessible.name: qsTr("Game settings")
                                        onClicked: page.openInspectorFor(posterCell.appId)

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
                                }

                                // Bottom title + hover Play cue.
                                ColumnLayout {
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.bottom: parent.bottom
                                    anchors.margins: Tokens.s3
                                    spacing: Tokens.s1

                                    Label {
                                        text: posterCell.name.length > 0 ? posterCell.name : posterCell.appId
                                        color: Theme.contrastThemeActive ? Theme.onSurface : Tokens.artOnScrim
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
                                        color: Theme.contrastThemeActive ? Theme.onSurface : Tokens.artOnScrim
                                        font.pixelSize: Tokens.textCaption
                                        font.weight: Font.DemiBold
                                    }
                                }
                            }
                        }
                    }

                    footer: Item {
                        width: posterGrid.width
                        implicitHeight: emptyLibCard.visible ? emptyLibCard.implicitHeight + Tokens.s6 : Tokens.s4

                        Kit.Card {
                            id: emptyLibCard
                            visible: !page.isScanning && !page.hasAnyFilteredResults
                            width: parent.width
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
                                        App.library.refreshAppLibrary(page.pcId);
                                }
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
                            color: Theme.surfaceDim
                            border.width: 1
                            border.color: Theme.outline
                            clip: true

                            readonly property int fallbackIdx: page.selectedApp
                                ? Number(page.selectedApp.fallbackAccentIndex || 0) : 0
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

                            Rectangle {
                                anchors.fill: parent
                                visible: !heroBanner.heroReady && !Theme.contrastThemeActive
                                gradient: Gradient {
                                    GradientStop { position: 0.0; color: Theme.fallbackStart(heroBanner.fallbackIdx) }
                                    GradientStop { position: 1.0; color: Theme.fallbackEnd(heroBanner.fallbackIdx) }
                                }
                                Accessible.ignored: true
                            }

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
                                color: Theme.contrastThemeActive ? Theme.onSurface : Tokens.artOnScrim
                                font.pixelSize: Tokens.textHeading
                                font.weight: Font.DemiBold
                                wrapMode: Text.WordWrap
                            }
                        }

                        Flow {
                            Layout.fillWidth: true
                            spacing: Tokens.s3

                            Kit.DishButton {
                                objectName: "gameInspectorPlayButton"
                                text: {
                                    if (page.primaryCtaToken === "returnToStream"
                                            && page.selectedApp && Boolean(page.selectedApp.running))
                                        return qsTr("Return to stream");
                                    if (page.primaryCtaToken === "joinStream")
                                        return qsTr("Join stream");
                                    if (page.primaryCtaToken === "startNewScreen")
                                        return qsTr("Start new screen");
                                    return qsTr("Play");
                                }
                                variant: Kit.DishButton.Primary
                                onClicked: {
                                    if (page.selectedApp)
                                        page.launchOrJoinApp(String(page.selectedApp.id || ""));
                                }
                            }

                            Kit.DishButton {
                                objectName: "gameInspectorLeaveStreamButton"
                                visible: page.secondaryCtaToken === "leaveStream"
                                text: qsTr("Leave stream")
                                variant: Kit.DishButton.Outline
                                onClicked: {
                                    if (page.pcId.length > 0)
                                        App.play.leaveOwnStream(page.pcId);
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

                        StreamSettingsEditor {
                            id: perGameEditor
                            objectName: "perGameStreamSettingsEditor"
                            Layout.fillWidth: true
                            tier: "game"
                            compact: true
                            isMoonlight: App.connections.isMoonlightHost(page.pcId)
                            settingsMap: page.selectedGameSettings
                            autoDisplaySummary: App.streamSettings.autoDisplaySummary
                            onSaveRequested: function (nextOverrides) {
                                App.streamSettings.savePerGameStreamSettings(page.pcId, page.selectedAppId, nextOverrides);
                            }
                            onResetRequested: {
                                App.streamSettings.resetPerGameStreamSettings(page.pcId, page.selectedAppId);
                            }
                        }
                    }
                }
            }
        }
    }

    MultiStreamJoinDialog {
        id: libraryMultiStreamJoinDialog
        objectName: "libraryMultiStreamJoinDialog"
    }

    Kit.ConfirmDialog {
        id: closeAppConfirm
        readonly property int viewerCount: Math.max(
            1, Number(page.multiStreamInfo.activeViewerCount
                      || page.multiStreamInfo.activeStreams || 1))
        eyebrow: qsTr("Close app")
        heading: qsTr("Close %1?").arg(page.pendingCloseAppName)
        bodyText: closeAppConfirm.viewerCount > 1
                  ? qsTr("Closes %1 for all %n viewers. Unsaved progress may be lost.",
                         "", closeAppConfirm.viewerCount).arg(page.pendingCloseAppName)
                  : qsTr("Closes %1 for %n viewer. Unsaved progress may be lost.",
                         "", 1).arg(page.pendingCloseAppName)
        acceptText: qsTr("Close app")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onAccepted: {
            closeAppConfirm.close();
            if (page.pcId.length > 0 && page.pendingCloseAppId.length > 0)
                App.play.closeScreenApp(page.pcId, page.pendingCloseAppId);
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
                App.play.closeScreenApp(page.pcId, page.pendingForceCloseAppId, true);
        }
    }
}
