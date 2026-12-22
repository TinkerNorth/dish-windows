// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Renders `:/brand/*.svg` by bare name. A glyph re-tints by PALETTE, never by
// state: the shipped SVGs bake #8FCFE3, so only a palette whose glyph tint
// differs pays for the colorization pass.
//
// The root id must NOT be named `glyph`: an id shadows a same-named property in
// its own component scope, so `"qrc:/brand/" + glyph` would concatenate the
// Image OBJECT and every glyph in the app would silently render nothing.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Window
import Dish.Chrome

Image {
    id: root

    // Bare brand asset name, e.g. "satellite-connected" (no dir, no ".svg").
    property string glyph: "satellite"
    property bool tinted: true
    // Optional explicit tint (e.g. Theme.muted for capability glyphs or Theme.onSurface for buttons).
    property bool useCustomTint: false
    property color tintColor: Theme.glyph
    // Empty leaves the glyph decorative and ignored by accessibility.
    property string accessibleName: ""

    // The `*-animated.svg` files hold no <animate> and Qt runs no SMIL, so an
    // "-animated" name falls back to its family base; express the transient in
    // QML instead.
    readonly property string asset: root.glyph.indexOf("-animated") >= 0
                                    ? root.glyph.substring(0, root.glyph.indexOf("-"))
                                    : root.glyph

    readonly property bool recolour: root.tinted && (root.useCustomTint || Theme.glyphTinted)
    readonly property color resolvedTint: root.useCustomTint ? root.tintColor : Theme.glyph
    readonly property string tintToken: String(root.resolvedTint).replace("#", "")

    // An empty glyph must not attempt a load — "qrc:/brand/.svg" warns on
    // every create.
    // Pre-tinted and untinted SVGs are rasterized asynchronously on Qt's image
    // loader pool and cached via BrandGlyphImageProvider so scrolling and tab
    // switches pay zero GUI-thread SVG stalls or per-glyph GPU FBO passes.
    source: root.asset.length === 0 ? ""
          : root.recolour ? ("image://brand/" + root.asset + "/" + root.tintToken)
          : ("image://brand/" + root.asset)
    // Request the exact target device px so the SVG rasterises crisp. Never
    // read root.implicitWidth/implicitHeight here: on HiDPI displays Image
    // derives implicitWidth from sourceSize, which would otherwise feed back
    // exponentially on every async load.
    readonly property real targetLogicalWidth: root.width > 0 ? root.width : Tokens.glyphSm
    readonly property real targetLogicalHeight: root.height > 0 ? root.height : Tokens.glyphSm
    sourceSize.width: Math.max(1, Math.ceil(root.targetLogicalWidth
                                            * Math.max(1.0, Screen.devicePixelRatio)))
    sourceSize.height: Math.max(1, Math.ceil(root.targetLogicalHeight
                                             * Math.max(1.0, Screen.devicePixelRatio)))
    fillMode: Image.PreserveAspectFit
    asynchronous: true
    smooth: true
    cache: true

    Accessible.role: Accessible.Graphic
    Accessible.name: root.accessibleName
    Accessible.ignored: root.accessibleName.length === 0

    // Resolve a ConnectionListModel `glyph` role token to a brand asset name.
    function glyphForToken(token) {
        if (token === "satelliteConnected")
            return "satellite-connected";
        if (token === "satelliteOff")
            return "satellite-off";
        return "satellite";            // "satelliteBase" + fallback
    }
}
