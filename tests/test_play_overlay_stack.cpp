// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/reducer/PlayOverlayStack.h"

#include <catch2/catch_test_macros.hpp>

using namespace dish::reducer;

TEST_CASE("PlayOverlayStack enforces strict Z-order Back precedence and focus return (D-111)",
          "[reducer][navigation][play]") {
    PlayOverlayStackState st{};
    CHECK_FALSE(st.isChromeInteractive());
    CHECK_FALSE(st.commandOverlayOpen());

    // Summon CommandOverlay -> open AudioStream -> open CloseAppConfirm.
    st = summonPlayOverlay(st);
    CHECK(st.isChromeInteractive());
    CHECK(st.commandOverlayOpen());
    CHECK(st.commandOverlayInteractive());

    st = openPlaySubDrawer(st, PlaySubDrawerKind::AudioStream, OverlayControlToken::SoundBtn, true);
    CHECK(st.isChromeInteractive());
    CHECK_FALSE(st.commandOverlayOpen());
    CHECK_FALSE(st.commandOverlayInteractive());
    CHECK(st.activeSubDrawer() == PlaySubDrawerKind::AudioStream);
    CHECK(st.autoHideOverlayPaused());

    st = openPlayConfirm(st, PlayConfirmKind::CloseApp, OverlayControlToken::CloseAppBtn);
    CHECK(st.activeConfirm() == PlayConfirmKind::CloseApp);

    // 1st Back pops ConfirmDialog ONLY (strict Z-order: Confirm > SubDrawer > Overlay).
    auto r1 = handlePlayBack(st, PlayBackSource::GamepadB, false);
    CHECK(r1.effect == PlayBackEffect::Handled);
    CHECK(r1.next.activeConfirm() == PlayConfirmKind::None);
    CHECK(r1.next.activeSubDrawer() == PlaySubDrawerKind::AudioStream);

    // 2nd Back pops AudioStream -> reveals CommandOverlay and restores SoundBtn focus!
    auto r2 = handlePlayBack(r1.next, PlayBackSource::MouseBack, false);
    CHECK(r2.effect == PlayBackEffect::Handled);
    CHECK(r2.next.activeSubDrawer() == PlaySubDrawerKind::None);
    CHECK(r2.next.commandOverlayOpen());
    CHECK(r2.next.commandOverlayInteractive());
    CHECK(r2.next.pendingOverlayFocus == OverlayControlToken::SoundBtn);

    // 3rd Back dismisses CommandOverlay -> returns focus to root video.
    auto r3 = handlePlayBack(r2.next, PlayBackSource::Escape, false);
    CHECK(r3.effect == PlayBackEffect::Handled);
    CHECK_FALSE(r3.next.isChromeInteractive());
    CHECK(r3.next.focusRootVideo);
}

TEST_CASE("PlayOverlayStack handles SpecialKeysMenu, direct OSK, atomic chord, Layer-0 purity, "
          "and pointer-lock clicks",
          "[reducer][navigation][play]") {
    // SpecialKeysMenu closes without dismissing CommandOverlay underneath.
    auto st = summonPlayOverlay(PlayOverlayStackState{});
    st = openSpecialKeysMenu(st);
    CHECK(st.specialKeysMenuOpen());
    CHECK(st.commandOverlayOpen());
    CHECK_FALSE(st.commandOverlayInteractive());
    auto afterMenu = handlePlayBack(st, PlayBackSource::Escape, false);
    CHECK(afterMenu.next.commandOverlayOpen());
    CHECK_FALSE(afterMenu.next.specialKeysMenuOpen());

    // Direct OSK opened from Desktop Mode Y (returnToOverlay = false) returns straight to video.
    auto directOsk = openPlaySubDrawer(PlayOverlayStackState{}, PlaySubDrawerKind::VirtualKeyboard,
                                       OverlayControlToken::None, false);
    CHECK(directOsk.activeSubDrawer() == PlaySubDrawerKind::VirtualKeyboard);
    auto afterOsk = handlePlayBack(directOsk, PlayBackSource::Escape, false);
    CHECK_FALSE(afterOsk.next.isChromeInteractive());
    CHECK(afterOsk.next.focusRootVideo);

    // Atomic chord dismiss closes ALL stacked layers in one press.
    auto stacked =
        openPlaySubDrawer(summonPlayOverlay(PlayOverlayStackState{}),
                          PlaySubDrawerKind::VideoStream, OverlayControlToken::VideoBtn, true);
    stacked = openPlayConfirm(stacked, PlayConfirmKind::ForceClose);
    const auto cleared = handlePlayToggleChord(stacked);
    CHECK_FALSE(cleared.isChromeInteractive());
    CHECK(cleared.focusRootVideo);

    // Layer-0 purity: Gamepad B and Mouse Back at Layer 0 are strictly NoOp.
    CHECK(handlePlayBack(PlayOverlayStackState{}, PlayBackSource::GamepadB, true).effect ==
          PlayBackEffect::NoOp);
    CHECK(handlePlayBack(PlayOverlayStackState{}, PlayBackSource::MouseBack, false).effect ==
          PlayBackEffect::NoOp);
    CHECK(handlePlayBack(PlayOverlayStackState{}, PlayBackSource::Escape, true).effect ==
          PlayBackEffect::ExitFullScreen);
    CHECK(handlePlayBack(PlayOverlayStackState{}, PlayBackSource::Escape, false).effect ==
          PlayBackEffect::SummonedOverlay);

    // Pointer-lock click safety (DESK-EDGE-21): click while locked is strictly NoOp.
    CHECK(handlePlayPictureClick(PlayOverlayStackState{}, /*pointerLocked=*/true).effect ==
          PlayBackEffect::NoOp);
    // Unlocked single click while a sub-drawer is open closes ONLY the sub-drawer.
    auto drawerOnly =
        openPlaySubDrawer(summonPlayOverlay(PlayOverlayStackState{}),
                          PlaySubDrawerKind::AudioStream, OverlayControlToken::SoundBtn, true);
    auto afterClick = handlePlayPictureClick(drawerOnly, /*pointerLocked=*/false);
    CHECK(afterClick.effect == PlayBackEffect::Handled);
    CHECK(afterClick.next.commandOverlayOpen());
    CHECK(afterClick.next.pendingOverlayFocus == OverlayControlToken::SoundBtn);
}
