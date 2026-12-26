// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Red-first pure C++20 tests for D-91 & D-94 desktop play surface decisions:
// - Play card desktop state A34 ("Showing here") and its action rules
// - Play card context menu (D-49 / D-91)
// - Play pill status priority, 3 s auto-hide, screen-reader keep-visible, and menu
// - PC Detail Screen and sound section states
// - Play window opening/restored geometry clamping (1280x720, 85% 16:9 clamp, 480x270 floor)
// - Play card DPI scaling heights matching dish-design/renderers/qtkit.py
// - Auto-bind candidate selection and toast gating
// - Tabular Picture figures formatting
// - TrayPresentation background sound-alone state

#include "core/reducer/CardContextMenu.h"
#include "core/reducer/TrayPresentation.h"
#include "core/screen/PlayLayout.h"
#include "core/screen/ScreenDecisions.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <string>
#include <vector>

namespace scr = dish::screen;
namespace red = dish::reducer;

TEST_CASE("A34 Showing here on desktop shows Stop alone with attached sound and Sound here when "
          "sound is off or elsewhere",
          "[screen][decisions][d94]") {
    scr::ScreenGrantInput granted{};
    granted.protocolSpeaksScreen = true;
    granted.hostScreenSupported = true;
    granted.hostSoundSupported = true;
    granted.grantAsked = true;
    granted.granted = true;

    // A34 with sound following the picture here -> Stop alone.
    {
        scr::ScreenStateInput st{};
        st.currentAppState = scr::AppRunState::Running;
        st.currentAppId = "steamBigPicture";
        st.videoOn = scr::PlaceKind::Self;
        st.audioOn = scr::PlaceKind::Self;
        st.audioRoute = scr::AudioRoute::Picture;
        st.holdsViewer = true;

        const auto card = scr::derivePlayCard(scr::PcLinkStatus::Connected, granted, st, false);
        CHECK(card.status == scr::CardStatus::ShowingHere);
        CHECK(card.mark == scr::CardMark::Dot);
        CHECK(card.tone == scr::CardTone::Success);
        CHECK(card.tilesEnabled);
        CHECK(card.pictureSelectedApp);
        CHECK(card.showStop);
        CHECK(card.stopEnabled);
        CHECK_FALSE(card.showSoundHere);
        CHECK_FALSE(card.soundOff);
    }

    // A34 with sound off everywhere -> Sound here (struck) + Stop.
    {
        scr::ScreenStateInput st{};
        st.currentAppState = scr::AppRunState::Running;
        st.currentAppId = "desktop";
        st.videoOn = scr::PlaceKind::Self;
        st.audioOn = scr::PlaceKind::None;
        st.audioRoute = scr::AudioRoute::None;
        st.holdsViewer = true;

        const auto card = scr::derivePlayCard(scr::PcLinkStatus::Connected, granted, st, false);
        CHECK(card.status == scr::CardStatus::ShowingHere);
        CHECK(card.showStop);
        CHECK(card.stopEnabled);
        CHECK(card.showSoundHere);
        CHECK_FALSE(card.soundHereOn);
        CHECK(card.soundHereEnabled);
        CHECK(card.soundOff);
    }

    // A34 with sound on another device -> Sound here (not struck) + Stop.
    {
        scr::ScreenStateInput st{};
        st.currentAppState = scr::AppRunState::Running;
        st.currentAppId = "playnite";
        st.videoOn = scr::PlaceKind::Self;
        st.audioOn = scr::PlaceKind::Other;
        st.audioRoute = scr::AudioRoute::Device;
        st.holdsViewer = true;

        const auto card = scr::derivePlayCard(scr::PcLinkStatus::Connected, granted, st, false);
        CHECK(card.status == scr::CardStatus::ShowingHere);
        CHECK(card.showStop);
        CHECK(card.showSoundHere);
        CHECK_FALSE(card.soundHereOn);
        CHECK(card.soundHereEnabled);
        CHECK_FALSE(card.soundOff);
    }

    // Faltering while A34 -> tiles and Stop stay visible but disabled.
    {
        scr::ScreenStateInput st{};
        st.currentAppState = scr::AppRunState::Running;
        st.currentAppId = "steamBigPicture";
        st.videoOn = scr::PlaceKind::Self;
        st.audioOn = scr::PlaceKind::Self;
        st.audioRoute = scr::AudioRoute::Picture;
        st.holdsViewer = true;

        const auto card = scr::derivePlayCard(scr::PcLinkStatus::Faltering, granted, st, false);
        CHECK(card.status == scr::CardStatus::StoppedResponding);
        CHECK_FALSE(card.tilesEnabled);
        CHECK(card.showStop);
        CHECK_FALSE(card.stopEnabled);
    }

    // On a PC without sound support, soundOff is suppressed because Sound not supported takes over.
    {
        scr::ScreenGrantInput noSound = granted;
        noSound.hostSoundSupported = false;
        scr::ScreenStateInput st{};
        st.videoOn = scr::PlaceKind::Cast;
        st.castTargetName = "Living room TV";
        st.audioRoute = scr::AudioRoute::None;
        const auto a29 = scr::derivePlayCard(scr::PcLinkStatus::Connected, noSound, st, false);
        CHECK(a29.soundNotSupported);
        CHECK_FALSE(a29.soundOff);
    }
}

TEST_CASE("Play overlay follows D-96 zero-chrome-at-rest, status priority, 4 s auto-hide, "
          "sound actions, Escape precedence, and telemetry HUD formatting",
          "[screen][pill][d94][d96]") {
    // Priority: Starting > StoppedResponding > ScreenNotAvailable > Closing > StillRunning >
    // CouldNotPlaySound > SoundOff > Idle.
    {
        scr::PlayPillInput in{};
        in.hasFirstFrame = false;
        in.viewerStalled = true;
        in.cannotCapture = true;
        in.closingApp = true;
        in.stillRunningTransient = true;
        in.soundFailedTransient = true;
        in.soundOffTransient = true;
        in.lastActivityMs = 0;
        in.nowMs = 10'000;

        auto d = scr::derivePlayPill(in);
        CHECK(d.status == scr::PlayPillStatus::Starting);
        CHECK(d.visible);
        CHECK_FALSE(d.hideCursorInFullscreen);

        in.hasFirstFrame = true;
        d = scr::derivePlayPill(in);
        CHECK(d.status == scr::PlayPillStatus::StoppedResponding);
        CHECK(d.tone == scr::CardTone::Warning);
        CHECK(d.visible);

        in.viewerStalled = false;
        d = scr::derivePlayPill(in);
        CHECK(d.status == scr::PlayPillStatus::ScreenNotAvailable);
        CHECK(d.tone == scr::CardTone::Warning);
        CHECK(d.visible);

        in.cannotCapture = false;
        d = scr::derivePlayPill(in);
        CHECK(d.status == scr::PlayPillStatus::Closing);
        CHECK(d.visible);

        in.closingApp = false;
        d = scr::derivePlayPill(in);
        CHECK(d.status == scr::PlayPillStatus::StillRunning);
        CHECK(d.tone == scr::CardTone::Warning);
        CHECK(d.visible);

        in.stillRunningTransient = false;
        d = scr::derivePlayPill(in);
        CHECK(d.status == scr::PlayPillStatus::CouldNotPlaySound);
        CHECK(d.tone == scr::CardTone::Muted);
        CHECK(d.visible);

        in.soundFailedTransient = false;
        d = scr::derivePlayPill(in);
        CHECK(d.status == scr::PlayPillStatus::SoundOff);
        CHECK(d.tone == scr::CardTone::Muted);
        CHECK(d.visible);

        in.soundOffTransient = false;
        d = scr::derivePlayPill(in);
        CHECK(d.status == scr::PlayPillStatus::Idle);
        CHECK_FALSE(d.visible);
        CHECK(d.hideCursorInFullscreen);
    }

    // D-96 zero chrome at rest: recent pointer activity does NOT reveal overlay when !overlayOpen;
    // it only keeps the fullscreen cursor visible until 4 s elapse.
    {
        scr::PlayPillInput in{};
        in.hasFirstFrame = true;
        in.overlayOpen = false;
        in.lastActivityMs = 1000;
        in.nowMs = 2000;
        auto d = scr::derivePlayPill(in);
        CHECK_FALSE(d.visible);
        CHECK_FALSE(d.hideCursorInFullscreen);

        in.nowMs = 5000; // 4.0 s idle
        d = scr::derivePlayPill(in);
        CHECK_FALSE(d.visible);
        CHECK(d.hideCursorInFullscreen);
    }

    // When summoned (overlayOpen == true), auto-hides at 4.0 s; paused on hover, focus, confirm,
    // or active screen reader.
    {
        CHECK(scr::kPlayPillAutoHideMs == 4'000);
        CHECK(scr::kCloseAppStillRunningTimeoutMs == 8'000);

        scr::PlayPillInput in{};
        in.hasFirstFrame = true;
        in.overlayOpen = true;
        in.lastActivityMs = 1000;
        in.nowMs = 4999;
        CHECK(scr::derivePlayPill(in).visible);

        in.nowMs = 5000;
        CHECK_FALSE(scr::derivePlayPill(in).visible);
        CHECK(scr::derivePlayPill(in).hideCursorInFullscreen);

        in.hovered = true;
        CHECK(scr::derivePlayPill(in).visible);
        in.hovered = false;

        in.focused = true;
        CHECK(scr::derivePlayPill(in).visible);
        in.focused = false;

        in.confirmOpen = true;
        CHECK(scr::derivePlayPill(in).visible);
        in.confirmOpen = false;

        in.screenReaderActive = true;
        CHECK(scr::derivePlayPill(in).visible);
    }

    // D-96 overlay command bar sound & close rules.
    {
        // Sound playing here -> Mute; Desktop -> no Close app.
        const auto m1 = scr::derivePlayPillMenu(scr::AudioRoute::Picture, scr::PlaceKind::Self,
                                                true, false, "desktop", "desktop", false);
        CHECK(m1.soundAction == scr::PillSoundAction::Mute);
        CHECK(m1.showPictureFigures);
        CHECK_FALSE(m1.isFullScreen);
        CHECK_FALSE(m1.showCloseApp);
        CHECK(m1.showStop);

        // Muted locally -> Unmute; non-Desktop -> Close app visible.
        const auto mMuted =
            scr::derivePlayPillMenu(scr::AudioRoute::None, scr::PlaceKind::None, true, false,
                                    "steamBigPicture", "steamBigPicture", /*mutedLocally=*/true);
        CHECK(mMuted.soundAction == scr::PillSoundAction::Unmute);
        CHECK(mMuted.showCloseApp);

        // Sound off everywhere (not locally muted) -> Sound with the screen.
        const auto m2 = scr::derivePlayPillMenu(scr::AudioRoute::None, scr::PlaceKind::None, true,
                                                true, "steamBigPicture", "steamBigPicture", false);
        CHECK(m2.soundAction == scr::PillSoundAction::SoundWithScreen);
        CHECK(m2.isFullScreen);
        CHECK(m2.showCloseApp);

        // Another device holds sound -> Sound here.
        const auto m3 = scr::derivePlayPillMenu(scr::AudioRoute::Device, scr::PlaceKind::Other,
                                                true, false, "playnite", "playnite", false);
        CHECK(m3.soundAction == scr::PillSoundAction::SoundHere);
        CHECK(m3.showCloseApp);

        // Host sound unsupported -> disabled Sound not supported.
        const auto m4 = scr::derivePlayPillMenu(scr::AudioRoute::Picture, scr::PlaceKind::None,
                                                false, false, "desktop", "desktop", false);
        CHECK(m4.soundAction == scr::PillSoundAction::SoundNotSupported);
    }

    // D-96 exact Escape precedence (never stops stream or closes window).
    {
        CHECK(scr::resolvePlayEscape(true, true, true) == scr::PlayEscapeAction::CloseDialog);
        CHECK(scr::resolvePlayEscape(false, true, true) == scr::PlayEscapeAction::DismissOverlay);
        CHECK(scr::resolvePlayEscape(false, false, true) == scr::PlayEscapeAction::ExitFullScreen);
        CHECK(scr::resolvePlayEscape(false, false, false) == scr::PlayEscapeAction::SummonOverlay);
    }

    // D-96 4-line tabular telemetry HUD formatting.
    {
        scr::TelemetryHudInput hud{};
        hud.width = 1920;
        hud.height = 1080;
        hud.fps = 60;
        hud.codec = "hevc";
        hud.captureStrategy = "virtual";
        hud.latencyUs = 14'200ULL;
        hud.roundTripUs = 2'100ULL;
        hud.decodeUs = 3'000ULL;
        hud.bitsPerSecond = 24'500'000ULL;
        hud.hasLossSample = true;
        hud.lossPercent = 0.0;
        hud.audio = scr::TelemetryAudioState::On;

        const auto lines = scr::formatTelemetryHud(hud);
        CHECK(lines.resolutionFps == "1920x1080 \xC2\xB7 60 fps");
        CHECK(lines.codecStrategy == "HEVC \xC2\xB7 Virtual");
        CHECK(lines.latency == "14 ms \xC2\xB7 RTT 2 ms \xC2\xB7 dec 3 ms");
        CHECK(lines.bitrateLossAudio == "24.5 Mbps \xC2\xB7 0.0% loss \xC2\xB7 Sound on");

        // Unmeasured sub-fields are cleanly omitted.
        scr::TelemetryHudInput partial{};
        partial.width = 2560;
        partial.height = 1440;
        partial.fps = 120;
        partial.codec = "h264";
        partial.latencyUs = 9'600ULL;
        partial.audio = scr::TelemetryAudioState::Off;
        const auto partialLines = scr::formatTelemetryHud(partial);
        CHECK(partialLines.codecStrategy == "H.264");
        CHECK(partialLines.latency == "10 ms");
        CHECK(partialLines.bitrateLossAudio == "Sound off");
    }
}

TEST_CASE("PC Detail Screen and sound section derives state and remembered-apps fallback",
          "[screen][detail][d91]") {
    scr::ScreenGrantInput granted{};
    granted.protocolSpeaksScreen = true;
    granted.hostScreenSupported = true;
    granted.hostSoundSupported = true;
    granted.grantAsked = true;
    granted.granted = true;

    // Connected & allowed -> full controls; non-Ready status surfaces under Allowed.
    {
        const auto s = scr::deriveScreenSection(scr::PcLinkStatus::Connected, granted, true, false,
                                                scr::CardStatus::OnCastTarget);
        CHECK(s.state == scr::ScreenSectionState::Allowed);
        CHECK(s.showFullControls);
        CHECK_FALSE(s.showRememberedApps);
        CHECK(s.showStatusUnderAllowed);
    }

    // Not connected with remembered apps -> NotAvailable + remembered apps live; pending press
    // replaces Not available with Starting…
    {
        const auto idle = scr::deriveScreenSection(scr::PcLinkStatus::NotConnected, granted, true,
                                                   false, scr::CardStatus::NotConnected);
        CHECK(idle.state == scr::ScreenSectionState::NotAvailable);
        CHECK_FALSE(idle.showFullControls);
        CHECK(idle.showRememberedApps);
        CHECK_FALSE(idle.showPendingStart);

        const auto pressed = scr::deriveScreenSection(scr::PcLinkStatus::Connecting, granted, true,
                                                      true, scr::CardStatus::Starting);
        CHECK(pressed.state == scr::ScreenSectionState::NotAvailable);
        CHECK(pressed.showRememberedApps);
        CHECK(pressed.showPendingStart);
    }

    // Connected, older Satellite -> NeedsSatelliteForScreen.
    {
        scr::ScreenGrantInput oldSat{};
        oldSat.protocolSpeaksScreen = false;
        const auto s = scr::deriveScreenSection(scr::PcLinkStatus::Connected, oldSat, false, false,
                                                scr::CardStatus::NeedsSatelliteForScreen);
        CHECK(s.state == scr::ScreenSectionState::NeedsSatelliteForScreen);
        CHECK_FALSE(s.showFullControls);
    }

    // Connected, disabledByHost -> ScreenOffOnPc.
    {
        scr::ScreenGrantInput off = granted;
        off.granted = false;
        off.denyReason = "disabledByHost";
        const auto s = scr::deriveScreenSection(scr::PcLinkStatus::Connected, off, false, false,
                                                scr::CardStatus::ScreenOffOnPc);
        CHECK(s.state == scr::ScreenSectionState::ScreenOffOnPc);
        CHECK_FALSE(s.showFullControls);
    }
}

TEST_CASE("PlayCard context menu omits disabled actions and never mixes connection fix with media "
          "actions",
          "[screen][menu][d49][d91]") {
    // Picture on Cast TV with sound off -> Open | Show here, Sound here, Sound with the screen,
    // Stop.
    {
        red::PlayMenuState st{};
        st.pictureElsewhere = true;
        st.showSoundHere = true;
        st.soundHereEnabled = true;
        st.soundOff = true;
        st.hostSoundSupported = true;
        st.showStop = true;
        st.stopEnabled = true;

        const auto items = red::derivePlayContextMenu(st);
        REQUIRE(items.size() == 5);
        CHECK(items[0].action == red::PlayContextAction::Open);
        CHECK(items[0].group == red::CardMenuGroup::Primary);
        CHECK(items[1].action == red::PlayContextAction::ShowHere);
        CHECK(items[2].action == red::PlayContextAction::SoundHere);
        CHECK(items[3].action == red::PlayContextAction::SoundWithScreen);
        CHECK(items[4].action == red::PlayContextAction::Stop);
    }

    // Connection trouble with ReconnectNow fix -> Open | Reconnect now only.
    {
        red::PlayMenuState st{};
        st.fix = red::PlayMenuFix::ReconnectNow;
        const auto items = red::derivePlayContextMenu(st);
        REQUIRE(items.size() == 2);
        CHECK(items[0].action == red::PlayContextAction::Open);
        CHECK(items[1].action == red::PlayContextAction::ReconnectNow);
    }

    // A34 Showing here (sound attached) -> Open | Stop.
    {
        red::PlayMenuState st{};
        st.pictureElsewhere = false;
        st.showStop = true;
        st.stopEnabled = true;
        const auto items = red::derivePlayContextMenu(st);
        REQUIRE(items.size() == 2);
        CHECK(items[0].action == red::PlayContextAction::Open);
        CHECK(items[1].action == red::PlayContextAction::Stop);
    }

    // Faltering -> Open only (disabled actions omitted).
    {
        red::PlayMenuState st{};
        st.pictureElsewhere = true;
        st.faltering = true;
        st.showSoundHere = true;
        st.soundHereEnabled = false;
        st.showStop = true;
        st.stopEnabled = false;
        const auto items = red::derivePlayContextMenu(st);
        REQUIRE(items.size() == 1);
        CHECK(items[0].action == red::PlayContextAction::Open);
    }
}

TEST_CASE("D-94 Play window geometry clamps 1280x720 to 85% 16:9 and enforces 480x270 floor",
          "[screen][layout][d94]") {
    using dish::screen::clampPlayWindowRect;
    using dish::screen::PlayScreenWorkArea;
    using dish::screen::PlayWindowRect;

    // 1920x1040 display: 85% is 1632x884 -> fits full 1280x720 centered.
    const PlayScreenWorkArea fhd{0, 0, 1920, 1040};
    const PlayWindowRect defFhd = clampPlayWindowRect(PlayWindowRect{}, {fhd}, fhd);
    CHECK(defFhd.width == 1280);
    CHECK(defFhd.height == 720);
    CHECK(defFhd.x == 320);
    CHECK(defFhd.y == 160);

    // 1366x728 laptop: 85% is 1161x618 -> clamped to 16:9 preserving ratio (~1098x618).
    const PlayScreenWorkArea hd{0, 0, 1366, 728};
    const PlayWindowRect defHd = clampPlayWindowRect(PlayWindowRect{}, {hd}, hd);
    CHECK(defHd.width <= 1161);
    CHECK(defHd.height <= 618);
    CHECK(defHd.width >= dish::screen::kPlayWindowMinWidth);
    CHECK(defHd.height >= dish::screen::kPlayWindowMinHeight);
    // 16:9 ratio check within 2 px rounding.
    CHECK(std::abs((defHd.width * 9) - (defHd.height * 16)) <= 16);

    // Undersized restored window clamps up to 480x270 floor.
    const PlayWindowRect tiny = clampPlayWindowRect(PlayWindowRect{100, 100, 200, 150}, {fhd}, fhd);
    CHECK(tiny.width == 480);
    CHECK(tiny.height == 270);
}

TEST_CASE("Play card heights and tile side padding match dish-design qtkit.py across 1.00..2.25",
          "[screen][layout][qtkit]") {
    constexpr std::array<double, 6> kScales{1.0, 1.25, 1.50, 1.75, 2.00, 2.25};
    constexpr std::array<int, 6> kExpectedHeights{206, 230, 252, 276, 296, 320};
    constexpr std::array<int, 6> kExpectedSidePads{8, 10, 12, 14, 16, 18};

    for (std::size_t i = 0U; i < kScales.size(); ++i) {
        CHECK(dish::screen::playCardHeightForScale(kScales[i]) == kExpectedHeights[i]);
        CHECK(dish::screen::playTileSidePaddingForScale(kScales[i]) == kExpectedSidePads[i]);
    }
}

TEST_CASE("Auto-bind selects only connected unbound physical controllers and gates Undo toast",
          "[screen][autobind][d91]") {
    const std::vector<scr::AutoBindCandidate> candidates{
        {"pad-unbound", true, true, false, false},
        {"pad-already-bound", true, true, true, false},
        {"pad-disconnected", false, true, false, false},
        {"pad-receiver-idle", true, false, false, true},
        {"pad-unbound-2", true, true, false, false},
    };
    const auto picked = scr::selectAutoBindSlots(candidates);
    REQUIRE(picked.size() == 2);
    CHECK(picked[0] == "pad-unbound");
    CHECK(picked[1] == "pad-unbound-2");

    // Toast fires ONLY when card stays in view (picture does NOT open here).
    CHECK(scr::shouldShowAutoBindToast(/*pictureOpensHere=*/false, 1U));
    CHECK(scr::shouldShowAutoBindToast(/*pictureOpensHere=*/false, 2U));
    CHECK_FALSE(scr::shouldShowAutoBindToast(/*pictureOpensHere=*/true, 1U));
    CHECK_FALSE(scr::shouldShowAutoBindToast(/*pictureOpensHere=*/false, 0U));
}

TEST_CASE("formatPictureFigures produces tabular resolution, fps, and rounded ms delay",
          "[screen][metrics][d91]") {
    CHECK(scr::formatPictureFigures(1920, 1080, 60, 14'200ULL) ==
          "1920 \xC3\x97 1080 \xC2\xB7 60 fps \xC2\xB7 14 ms");
    CHECK(scr::formatPictureFigures(2560, 1440, 120, scr::kUnknownUs) ==
          "2560 \xC3\x97 1440 \xC2\xB7 120 fps");
    CHECK(scr::formatPictureFigures(0, 1080, 60, 10'000ULL).empty());
}

TEST_CASE("TrayPresentation carries background sound-alone PC name in equality and derivation",
          "[tray][screen][d94]") {
    const auto quiet = red::deriveTrayPresentation(false, 0, 1, false, false, false);
    CHECK(quiet.soundAlonePcName.empty());

    const auto withSound = red::deriveTrayPresentation(false, 0, 1, false, false, false, "Den PC");
    CHECK(withSound.soundAlonePcName == "Den PC");
    CHECK(withSound != quiet);

    red::TrayContext ctx{};
    ctx.onlinePcs = 1;
    ctx.soundAlonePcName = "Den PC";
    const auto fromCtx = red::deriveTrayPresentationWithContext(false, 0, ctx);
    CHECK(fromCtx == withSound);
}
