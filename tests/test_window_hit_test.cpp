// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Every rect is half-open on its high edges, which is where the off-by-one cases
// below come from.

#include "qml/chrome/WindowHitTest.h"

#include <catch2/catch_test_macros.hpp>

using dish::chrome::adjustMaximizedClientRect;
using dish::chrome::HitRegion;
using dish::chrome::hitTest;
using dish::chrome::HitTestInput;
using dish::chrome::isWin11OrLater;
using dish::chrome::Point;
using dish::chrome::Rect;

namespace {

// A 800x600 window; a 40px-tall caption strip across the full width; a 46px
// maximize button at x in [600,646) inside the caption; an 8px resize border.
HitTestInput make(int x, int y, bool maximized = false) {
    HitTestInput in{};
    in.cursor = Point{x, y};
    in.window = Rect{0, 0, 800, 600};
    in.caption = Rect{0, 0, 800, 40};
    in.maximizeButton = Rect{600, 0, 646, 40};
    in.resizeBorder = 8;
    in.maximized = maximized;
    return in;
}

} // namespace

TEST_CASE("center of window is client", "[hittest]") {
    CHECK(hitTest(make(400, 300)) == HitRegion::Client);
}

TEST_CASE("caption strip away from buttons is draggable caption", "[hittest]") {
    // y=20 is below the 8px top-resize band, x=200 is left of the max button.
    CHECK(hitTest(make(200, 20)) == HitRegion::Caption);
}

TEST_CASE("maximize button wins over caption (needed for snap)", "[hittest]") {
    CHECK(hitTest(make(620, 20)) == HitRegion::MaximizeButton);
}

TEST_CASE("all four resize edges", "[hittest]") {
    CHECK(hitTest(make(0, 300)) == HitRegion::Left);
    CHECK(hitTest(make(799, 300)) == HitRegion::Right);
    // Top edge mid-width: the top band wins even though it overlaps the caption.
    CHECK(hitTest(make(400, 0)) == HitRegion::Top);
    CHECK(hitTest(make(400, 599)) == HitRegion::Bottom);
}

TEST_CASE("all four resize corners", "[hittest]") {
    CHECK(hitTest(make(0, 0)) == HitRegion::TopLeft);
    CHECK(hitTest(make(799, 0)) == HitRegion::TopRight);
    CHECK(hitTest(make(0, 599)) == HitRegion::BottomLeft);
    CHECK(hitTest(make(799, 599)) == HitRegion::BottomRight);
}

TEST_CASE("resize border thickness boundary (8px band)", "[hittest]") {
    // x=7 is inside the left band (< 0+8); x=8 is just outside it.
    CHECK(hitTest(make(7, 300)) == HitRegion::Left);
    CHECK(hitTest(make(8, 300)) == HitRegion::Client);
    // Right band: x>=800-8=792 is Right; x=791 is not.
    CHECK(hitTest(make(792, 300)) == HitRegion::Right);
    CHECK(hitTest(make(791, 300)) == HitRegion::Client);
}

TEST_CASE("top band still overlaps caption, then caption below it", "[hittest]") {
    // y=7 within top band at a caption x -> Top (resize wins).
    CHECK(hitTest(make(200, 7)) == HitRegion::Top);
    // y=8 below the band but within the 40px caption -> Caption.
    CHECK(hitTest(make(200, 8)) == HitRegion::Caption);
}

TEST_CASE("maximize button half-open edges (off-by-one)", "[hittest]") {
    // Left edge x=600 is inside; x=599 is caption.
    CHECK(hitTest(make(600, 20)) == HitRegion::MaximizeButton);
    CHECK(hitTest(make(599, 20)) == HitRegion::Caption);
    // Right edge x=645 is the last inside pixel; x=646 falls back to caption.
    CHECK(hitTest(make(645, 20)) == HitRegion::MaximizeButton);
    CHECK(hitTest(make(646, 20)) == HitRegion::Caption);
    // Bottom edge of the button at y=39 inside; y=40 is below the caption too.
    CHECK(hitTest(make(620, 39)) == HitRegion::MaximizeButton);
    CHECK(hitTest(make(620, 40)) == HitRegion::Client);
}

TEST_CASE("caption strip half-open bottom edge", "[hittest]") {
    // y=39 last caption row; y=40 is client (below the 40px strip).
    CHECK(hitTest(make(200, 39)) == HitRegion::Caption);
    CHECK(hitTest(make(200, 40)) == HitRegion::Client);
}

TEST_CASE("cursor outside the window is client (defensive)", "[hittest]") {
    CHECK(hitTest(make(-1, 300)) == HitRegion::Client);
    CHECK(hitTest(make(800, 300)) == HitRegion::Client);
    CHECK(hitTest(make(400, 600)) == HitRegion::Client);
}

TEST_CASE("maximized window suppresses all resize regions", "[hittest]") {
    CHECK(hitTest(make(0, 0, /*maximized=*/true)) == HitRegion::Caption);
    CHECK(hitTest(make(799, 0, true)) == HitRegion::Caption);
    CHECK(hitTest(make(0, 300, true)) == HitRegion::Client);
    CHECK(hitTest(make(799, 599, true)) == HitRegion::Client);
    CHECK(hitTest(make(200, 20, true)) == HitRegion::Caption);
    CHECK(hitTest(make(620, 20, true)) == HitRegion::MaximizeButton);
}

TEST_CASE("zero resize border behaves like no resize frame", "[hittest]") {
    HitTestInput in = make(0, 0);
    in.resizeBorder = 0;
    // Corner with no border -> falls through to caption (it's in the strip).
    CHECK(hitTest(in) == HitRegion::Caption);
}

TEST_CASE("maximize-button rect outside the caption still wins over client", "[hittest]") {
    // The button check is independent of the caption check.
    HitTestInput in = make(620, 100);
    in.maximizeButton = Rect{600, 80, 646, 120};
    in.caption = Rect{0, 0, 800, 40};
    CHECK(hitTest(in) == HitRegion::MaximizeButton);
}

TEST_CASE("Win11 gate: 22000 boundary", "[win11gate]") {
    CHECK_FALSE(isWin11OrLater(21999)); // last Windows 10 insider build
    CHECK(isWin11OrLater(22000));       // Windows 11 RTM
    CHECK(isWin11OrLater(22621));       // Win11 22H2
    CHECK(isWin11OrLater(26100));       // Win11 24H2
}

TEST_CASE("Win11 gate: Windows 10 builds are false", "[win11gate]") {
    CHECK_FALSE(isWin11OrLater(0));
    CHECK_FALSE(isWin11OrLater(10240)); // Win10 1507
    CHECK_FALSE(isWin11OrLater(19045)); // Win10 22H2
}

// The hamburger, minimize and close are QML buttons, so their regions must
// resolve Client: HTCAPTION there starts a native drag and the press never
// reaches Qt.

namespace {
HitTestInput makeWithCarves(int x, int y) {
    HitTestInput in = make(x, y);
    in.leftClient = Rect{0, 0, 48, 40};        // hamburger cell
    in.minimizeButton = Rect{554, 0, 600, 40}; // left of maximize
    in.closeButton = Rect{646, 0, 692, 40};    // right of maximize
    return in;
}
} // namespace

TEST_CASE("hamburger cell resolves Client, not Caption", "[hittest][carve]") {
    CHECK(hitTest(makeWithCarves(24, 20)) == HitRegion::Client);
}

TEST_CASE("minimize and close resolve Client; maximize keeps its native region",
          "[hittest][carve]") {
    CHECK(hitTest(makeWithCarves(570, 20)) == HitRegion::Client);         // minimize
    CHECK(hitTest(makeWithCarves(660, 20)) == HitRegion::Client);         // close
    CHECK(hitTest(makeWithCarves(620, 20)) == HitRegion::MaximizeButton); // snap flyout intact
}

TEST_CASE("the strip between carves still drags", "[hittest][carve]") {
    CHECK(hitTest(makeWithCarves(300, 20)) == HitRegion::Caption); // wordmark area
    CHECK(hitTest(makeWithCarves(50, 20)) == HitRegion::Caption);  // just past the hamburger
}

TEST_CASE("carve edges are half-open like every other rect", "[hittest][carve]") {
    CHECK(hitTest(makeWithCarves(47, 20)) == HitRegion::Client);  // last hamburger px
    CHECK(hitTest(makeWithCarves(48, 20)) == HitRegion::Caption); // first px past it
}

TEST_CASE("resize corners still beat a carve that touches the top edge", "[hittest][carve]") {
    // The 8px top band overlaps the carves' first rows, and the frame must win so
    // the window stays resizable from the very top.
    CHECK(hitTest(makeWithCarves(24, 4)) == HitRegion::Top);
}

TEST_CASE("empty carves change nothing (defaults are inert)", "[hittest][carve]") {
    CHECK(hitTest(make(24, 20)) == HitRegion::Caption);
    CHECK(hitTest(make(570, 20)) == HitRegion::Caption);
}

// The update pill is the FIRST child of the caption-button row (left of
// minimize) and it is a QML control: a click has to reach Qt, so its rect
// resolves Client like the other carve-outs. It is published EMPTY whenever no
// update exists, which is what makes a build that never sees one provably
// identical to a build without the pill.

namespace {
HitTestInput makeWithPill(int x, int y, bool maximized = false) {
    HitTestInput in = make(x, y, maximized);
    in.leftClient = Rect{0, 0, 48, 40};    // hamburger cell
    in.updatePill = Rect{520, 0, 554, 40}; // 0.75 * caption button width
    in.minimizeButton = Rect{554, 0, 600, 40};
    in.closeButton = Rect{646, 0, 692, 40};
    return in;
}
} // namespace

TEST_CASE("update pill resolves Client, not Caption", "[hittest][carve][update]") {
    CHECK(hitTest(makeWithPill(537, 20)) == HitRegion::Client);
}

TEST_CASE("update pill carve is half-open like every other rect", "[hittest][carve][update]") {
    CHECK(hitTest(makeWithPill(519, 20)) == HitRegion::Caption); // last caption px before it
    CHECK(hitTest(makeWithPill(520, 20)) == HitRegion::Client);  // first pill px
    CHECK(hitTest(makeWithPill(553, 20)) == HitRegion::Client);  // last pill px
    CHECK(hitTest(makeWithPill(554, 20)) == HitRegion::Client);  // minimize starts here
    CHECK(hitTest(makeWithPill(537, 39)) == HitRegion::Client);  // last pill row
    CHECK(hitTest(makeWithPill(537, 40)) == HitRegion::Client);  // below the caption strip
}

TEST_CASE("an empty update-pill rect carves nothing", "[hittest][carve][update]") {
    // The hidden state: the same coordinates drag the window again.
    HitTestInput hidden = makeWithPill(537, 20);
    hidden.updatePill = Rect{};
    CHECK(hitTest(hidden) == HitRegion::Caption);
}

TEST_CASE("the strip on either side of the pill still drags", "[hittest][carve][update]") {
    CHECK(hitTest(makeWithPill(300, 20)) == HitRegion::Caption); // wordmark area
    CHECK(hitTest(makeWithPill(510, 20)) == HitRegion::Caption); // just left of the pill
}

TEST_CASE("the resize frame still beats the pill at the very top", "[hittest][carve][update]") {
    // The 8px top band overlaps the pill's first rows, and the frame has to win
    // so the window stays resizable from the top edge.
    CHECK(hitTest(makeWithPill(537, 4)) == HitRegion::Top);
}

TEST_CASE("the pill keeps carving on a maximized window", "[hittest][carve][update]") {
    // No resize frame when maximized, so the pill owns its rows outright.
    CHECK(hitTest(makeWithPill(537, 4, /*maximized=*/true)) == HitRegion::Client);
    CHECK(hitTest(makeWithPill(537, 20, true)) == HitRegion::Client);
}

TEST_CASE("maximize still wins if a pill rect ever overlapped it", "[hittest][carve][update]") {
    // Defensive ordering pin: HTMAXBUTTON is the only way Win11 shows the Snap
    // Layouts flyout, so it is checked before any client carve-out.
    HitTestInput overlapping = makeWithPill(620, 20);
    overlapping.updatePill = Rect{600, 0, 646, 40};
    CHECK(hitTest(overlapping) == HitRegion::MaximizeButton);
}

TEST_CASE("maximized NCCALCSIZE clamps off-screen sizing frame to monitor work area",
          "[nccalcsize][maximized]") {
    // 1080p at 100% DPI with a 40 px bottom taskbar: Windows proposes an 8 px
    // overshoot on all 4 sides around rcWork {0, 0, 1920, 1040}.
    const Rect p100{-8, -8, 1928, 1048};
    const Rect w100{0, 0, 1920, 1040};
    const Rect r100 = adjustMaximizedClientRect(p100, w100, 8, 8);
    CHECK(r100.left == 0);
    CHECK(r100.top == 0);
    CHECK(r100.right == 1920);
    CHECK(r100.bottom == 1040);

    // 4K at 150% DPI: 12 px frame overshoot clamps cleanly to rcWork.
    const Rect p150{-12, -12, 3852, 2100};
    const Rect w150{0, 0, 3840, 2088};
    const Rect r150 = adjustMaximizedClientRect(p150, w150, 12, 12);
    CHECK(r150.left == 0);
    CHECK(r150.top == 0);
    CHECK(r150.right == 3840);
    CHECK(r150.bottom == 2088);

    // Secondary monitor at negative coordinates.
    const Rect pLeftMon{-1928, -8, 8, 1048};
    const Rect wLeftMon{-1920, 0, 0, 1040};
    const Rect rLeftMon = adjustMaximizedClientRect(pLeftMon, wLeftMon, 8, 8);
    CHECK(rLeftMon.left == -1920);
    CHECK(rLeftMon.top == 0);
    CHECK(rLeftMon.right == 0);
    CHECK(rLeftMon.bottom == 1040);

    // Left-docked taskbar (rcWork starts at x=60).
    const Rect pLeftBar{52, -8, 1928, 1088};
    const Rect wLeftBar{60, 0, 1920, 1080};
    const Rect rLeftBar = adjustMaximizedClientRect(pLeftBar, wLeftBar, 8, 8);
    CHECK(rLeftBar.left == 60);
    CHECK(rLeftBar.top == 0);
    CHECK(rLeftBar.right == 1920);
    CHECK(rLeftBar.bottom == 1080);
}

TEST_CASE("maximized NCCALCSIZE falls back to DPI frame inset when work area is unavailable",
          "[nccalcsize][maximized]") {
    const Rect proposed{-8, -8, 1928, 1048};
    const Rect emptyWork{0, 0, 0, 0};
    const Rect fallback = adjustMaximizedClientRect(proposed, emptyWork, 8, 8);
    CHECK(fallback.left == 0);
    CHECK(fallback.top == 0);
    CHECK(fallback.right == 1920);
    CHECK(fallback.bottom == 1040);

    // Defensive: never invert a tiny rect.
    const Rect tiny = adjustMaximizedClientRect(Rect{0, 0, 10, 10}, emptyWork, 8, 8);
    CHECK(tiny.left == 0);
    CHECK(tiny.top == 0);
    CHECK(tiny.right == 10);
    CHECK(tiny.bottom == 10);
}

TEST_CASE("system menu enable flags toggle Restore/Move/Size/Maximize by zoomed state",
          "[hittest][sysmenu]") {
    const auto windowed = dish::chrome::systemMenuEnableFlags(false);
    CHECK_FALSE(windowed.restoreEnabled);
    CHECK(windowed.moveEnabled);
    CHECK(windowed.sizeEnabled);
    CHECK(windowed.minimizeEnabled);
    CHECK(windowed.maximizeEnabled);
    CHECK(windowed.closeEnabled);

    const auto maximized = dish::chrome::systemMenuEnableFlags(true);
    CHECK(maximized.restoreEnabled);
    CHECK_FALSE(maximized.moveEnabled);
    CHECK_FALSE(maximized.sizeEnabled);
    CHECK(maximized.minimizeEnabled);
    CHECK_FALSE(maximized.maximizeEnabled);
    CHECK(maximized.closeEnabled);
}
