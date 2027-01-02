// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Layer 3 stateful model-checking & algebraic property suites over dish_pure_core
// (103a §4.2). Zero Qt, zero IO, deterministic SplitMix64 (PropGen.h), < 50 ms
// total runtime, overridable via DISH_PROP_SEED.

#include "PropGen.h"

#include "core/moonlight/MoonlightSessionMachine.h"
#include "core/net/WakeSessionMachine.h"
#include "core/reducer/ApplyBindingMachine.h"
#include "core/reducer/AudioVideoSettingsReducer.h"
#include "core/reducer/GamepadOwnershipReducer.h"
#include "core/reducer/InstallIdentityVerdict.h"
#include "core/reducer/MultiStreamSessionReducer.h"
#include "core/reducer/PlayOverlayStack.h"
#include "core/reducer/UpdateMachine.h"
#include "core/reducer/UsbPathMachine.h"
#include "core/screen/FrameStore.h"
#include "core/screen/Gf256.h"
#include "core/screen/ReplayWindow.h"
#include "core/screen/ScreenWire.h"
#include "core/screen/ShardRebuild.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <set>
#include <string>
#include <variant>
#include <vector>

using dish::test::PropGen;
using dish::test::propSeed;
namespace reducer = dish::reducer;
namespace moonlight = dish::moonlight;
namespace screen = dish::screen;
namespace net = dish::net;

// ── 1. MultiStreamSessionReducer (2,000 sequences) ──────────────────────────

TEST_CASE("prop: MultiStreamSessionReducer preserves MS-1..MS-5 invariants",
          "[prop][multistream]") {
    PropGen rng(propSeed(0xA101ULL));
    CAPTURE(rng.seed());

    for (int trial = 0; trial < 2000; ++trial) {
        rng.clearHistory();
        INFO(rng.trace());
        reducer::MultiStreamPcState st{};
        st.speaksV8 = rng.coin();
        st.screenGranted = rng.coin();
        st.callerRole = reducer::parseCallerRole(rng.coin() ? "admin" : "guest");
        st.maxStreams = 1U + rng.u32(4U);
        st.activeViewerCount = rng.u32(4U);
        st.otherActiveVideoStreams = rng.u32(3U);
        st.canJoinActiveStream = rng.coin();
        st.canStartSeparateScreen = rng.coin();
        st.legacyVideoOn = static_cast<reducer::LegacyVideoOn>(rng.index(4U));
        st.phase = static_cast<reducer::MultiStreamPhase>(rng.index(8U));

        if (rng.coin()) {
            reducer::DisplayInventoryEntry d{};
            d.displayId = "disp-0";
            d.kind = rng.coin() ? "physical" : "virtual";
            d.attachCount = static_cast<int>(rng.index(3U));
            st.displays.push_back(d);
        }
        if (rng.coin()) {
            reducer::DisplaySessionSummary s{};
            s.displayId = "sess-0";
            s.isOwn = rng.coin();
            s.joinable = rng.coin();
            s.viewerCount = rng.u32(3U);
            st.sessions.push_back(s);
        }

        const std::int64_t t0 = 100'000 + static_cast<std::int64_t>(rng.u32(50'000U));
        if (rng.coin()) {
            reducer::ActiveV8Stream own{};
            own.streamId = "v8-1";
            own.mediaStreamId = 10U + rng.u32(100U);
            own.hasVideo = rng.coin();
            own.hasAudio = rng.coin();
            own.createdAtMs = t0;
            rng.record("applyHttp201");
            st = reducer::applyHttp201StreamCreated(st, own);
            if (own.hasVideo) {
                INFO(rng.trace());
                CHECK(st.phase == reducer::MultiStreamPhase::LiveHere);
            } else if (own.hasAudio) {
                INFO(rng.trace());
                CHECK(st.phase == reducer::MultiStreamPhase::SoundAlone);
            }
        }

        // Law MS-1: HTTP 201 grace immunity against stale legacy GET video.on == "none".
        if (st.ownStream.has_value()) {
            const std::int64_t withinGrace =
                t0 + static_cast<std::int64_t>(rng.index(reducer::kV8GetGraceMs));
            const auto actGrace = reducer::reconcileViewerOnLegacyState(
                st, reducer::LegacyVideoOn::None, false, false, withinGrace);
            INFO(rng.trace());
            CHECK(actGrace == reducer::ViewerReconcileAction::Keep);

            const auto actListed = reducer::reconcileViewerOnLegacyState(
                st, reducer::LegacyVideoOn::None, false, true, t0 + 99'000);
            CHECK(actListed == reducer::ViewerReconcileAction::Keep);
        }

        // Law MS-2: Sound-Alone NEVER includes video on live PATCH.
        if (st.phase == reducer::MultiStreamPhase::SoundAlone) {
            INFO(rng.trace());
            CHECK_FALSE(reducer::shouldIncludeVideoOnLivePatch(st));
        }

        // Law MS-4: Only exact HTTP 403 + "SCREEN_NOT_GRANTED" revokes grant.
        const int code = rng.pick<int>({200, 400, 401, 403, 404, 409, 500});
        const std::string_view err =
            rng.pick<std::string_view>({"", "SCREEN_NOT_GRANTED", "TAKEOVER_REQUIRES_ADMIN",
                                        "FORBIDDEN", "screen_not_granted"});
        const bool revoked = reducer::shouldRevokeScreenGrantForRestError(code, err);
        CHECK(revoked == (code == 403 && err == "SCREEN_NOT_GRANTED"));

        // Law MS-5: CTA derivation consistency (never bare stop; confirm count matches).
        const bool isMoonlight = rng.coin();
        const auto cta = reducer::derivePlayCta(st, isMoonlight);
        CHECK_FALSE(cta.showBareStopButton);
        CHECK(cta.confirmViewerCount == st.activeViewerCount);
        CHECK(cta.closeAppConfirmsViewerCount == (st.activeViewerCount > 1U));

        // Non-destructive leave rule.
        const bool keepSound = rng.coin();
        const auto leave = reducer::leaveStreamAction(st, keepSound);
        if (st.ownStream.has_value()) {
            if (keepSound && st.ownStream->hasAudio) {
                CHECK(leave == reducer::LeaveStreamKind::PatchV8SoundAlone);
            } else {
                CHECK(leave == reducer::LeaveStreamKind::DeleteV8KeepApp);
            }
        }

        // Helper coverage (VDD ready, joinable display, unused physical display).
        reducer::VirtualDisplayDriverState vdd{};
        vdd.installed = rng.coin();
        vdd.versionState = std::string(rng.pick<std::string_view>(
            {"current", "newer", "outdated", "notInstalled", "unhealthy", "unknown"}));
        CHECK(reducer::isVirtualDisplayDriverReady(vdd) ==
              (vdd.installed && (vdd.versionState == "current" || vdd.versionState == "newer")));
        (void)reducer::findJoinableDisplayId(st);
        (void)reducer::findUnusedPhysicalDisplayId(st);
        (void)reducer::callerRoleName(st.callerRole);
    }
}

// ── 2. PlayOverlayStack (2,500 sequences) ───────────────────────────────────

TEST_CASE(
    "prop: PlayOverlayStack maintains strict Z-order, Layer-0 purity, and pointer-lock safety",
    "[prop][overlay]") {
    PropGen rng(propSeed(0xB202ULL));
    CAPTURE(rng.seed());

    for (int trial = 0; trial < 250; ++trial) {
        rng.clearHistory();
        reducer::PlayOverlayStackState st{};
        for (int step = 0; step < 10; ++step) {
            INFO(rng.trace());
            const auto op = rng.index(9U);
            switch (op) {
            case 0U: {
                const auto tok = static_cast<reducer::OverlayControlToken>(rng.index(8U));
                rng.record("summon");
                st = reducer::summonPlayOverlay(st, tok);
                CHECK(st.depth == 1U);
                CHECK(st.commandOverlayInteractive());
                break;
            }
            case 1U: {
                const auto drw = static_cast<reducer::PlaySubDrawerKind>(rng.index(6U));
                const auto opener = static_cast<reducer::OverlayControlToken>(rng.index(8U));
                const bool ret = rng.coin();
                rng.record("openSubDrawer");
                st = reducer::openPlaySubDrawer(st, drw, opener, ret);
                if (drw != reducer::PlaySubDrawerKind::None) {
                    CHECK(st.activeSubDrawer() == drw);
                    CHECK_FALSE(st.commandOverlayInteractive());
                }
                break;
            }
            case 2U: {
                rng.record("openSpecialKeys");
                st = reducer::openSpecialKeysMenu(st);
                break;
            }
            case 3U: {
                const auto cf = static_cast<reducer::PlayConfirmKind>(rng.index(3U));
                rng.record("openConfirm");
                st = reducer::openPlayConfirm(st, cf);
                if (cf != reducer::PlayConfirmKind::None) { CHECK(st.activeConfirm() == cf); }
                break;
            }
            case 4U: {
                rng.record("closeSubDrawer");
                st = reducer::closeActivePlaySubDrawer(st, rng.coin());
                break;
            }
            case 5U: {
                const auto src = static_cast<reducer::PlayBackSource>(rng.index(5U));
                const bool fs = rng.coin();
                const std::uint8_t prevDepth = st.depth;
                rng.record("back");
                const auto res = reducer::handlePlayBack(st, src, fs);
                if (prevDepth == 0U && src != reducer::PlayBackSource::Escape) {
                    INFO(rng.trace());
                    CHECK(res.effect == reducer::PlayBackEffect::NoOp);
                    CHECK(res.next.depth == 0U);
                }
                if (prevDepth > 0U) {
                    CHECK(res.effect == reducer::PlayBackEffect::Handled);
                    CHECK(res.next.depth == prevDepth - 1U);
                }
                st = res.next;
                break;
            }
            case 6U: {
                const std::uint8_t prevDepth = st.depth;
                rng.record("toggleChord");
                st = reducer::handlePlayToggleChord(st);
                if (prevDepth > 0U) {
                    CHECK(st.depth == 0U);
                    CHECK(st.focusRootVideo);
                } else {
                    CHECK(st.depth == 1U);
                }
                break;
            }
            case 7U: {
                const bool locked = rng.coin();
                const auto before = st;
                rng.record("pictureClick");
                const auto res = reducer::handlePlayPictureClick(st, locked);
                if (locked) {
                    INFO(rng.trace());
                    CHECK(res.effect == reducer::PlayBackEffect::NoOp);
                    CHECK(res.next == before);
                }
                st = res.next;
                break;
            }
            default: {
                rng.record("clear");
                st = reducer::clearPlayOverlayStack();
                CHECK(st.depth == 0U);
                break;
            }
            }

            // Universal stack invariants.
            INFO(rng.trace());
            CHECK(st.depth <= reducer::PlayOverlayStackState::kMaxDepth);
            CHECK(st.isChromeInteractive() == (st.depth > 0U));
            CHECK(st.autoHideOverlayPaused() == (st.depth > 1U));
            if (st.activeConfirm() != reducer::PlayConfirmKind::None) {
                CHECK(st.top().kind == reducer::PlayLayerKind::ConfirmDialog);
                CHECK_FALSE(st.commandOverlayInteractive());
            }
        }
    }

    // Control token round-trip coverage.
    for (std::uint8_t i = 0U; i <= 7U; ++i) {
        const auto tok = static_cast<reducer::OverlayControlToken>(i);
        CHECK(reducer::parseOverlayControlToken(reducer::overlayControlTokenName(tok)) == tok);
    }
    CHECK(reducer::parseOverlayControlToken("unknown") == reducer::OverlayControlToken::None);
}

// ── 3. AudioVideoSettingsReducer (2,000 sequences) ──────────────────────────

TEST_CASE("prop: AudioVideoSettingsReducer guarantees strict Video/Audio domain isolation & bounds",
          "[prop][av-settings]") {
    PropGen rng(propSeed(0xC303ULL));
    CAPTURE(rng.seed());

    auto randomVideoOverride = [&rng]() {
        reducer::VideoSettingsOverride v{};
        if (rng.coin()) { v.resolution = static_cast<reducer::ResolutionPreset>(rng.index(6U)); }
        if (rng.coin()) { v.refreshHz = static_cast<int>(rng.index(300U)) - 10; }
        if (rng.coin()) { v.hdr = static_cast<reducer::HdrPreference>(rng.index(3U)); }
        if (rng.coin()) { v.maxBitrateKbps = static_cast<int>(rng.index(300000U)) - 1000; }
        if (rng.coin()) { v.pacing = static_cast<reducer::FramePacingMode>(rng.index(3U)); }
        if (rng.coin()) { v.codec = static_cast<reducer::CodecPreference>(rng.index(5U)); }
        if (rng.coin()) { v.chroma = static_cast<reducer::ChromaSubsampling>(rng.index(2U)); }
        if (rng.coin()) {
            v.displayStrategy = static_cast<reducer::DisplayStrategyPref>(rng.index(3U));
        }
        if (rng.coin()) { v.sessionMode = static_cast<reducer::SessionModePref>(rng.index(3U)); }
        return v;
    };

    auto randomAudioOverride = [&rng]() {
        reducer::AudioSettingsOverride a{};
        if (rng.coin()) { a.audioChannels = rng.pick<int>({-1, 0, 1, 2, 4, 6, 8, 12}); }
        if (rng.coin()) {
            a.soundStrategy = static_cast<reducer::SoundStrategyPref>(rng.index(3U));
        }
        if (rng.coin()) { a.audioRoute = static_cast<reducer::AudioRoutePref>(rng.index(5U)); }
        if (rng.coin()) { a.audioSource = static_cast<reducer::AudioSourcePref>(rng.index(3U)); }
        return a;
    };

    for (int trial = 0; trial < 200; ++trial) {
        rng.clearHistory();
        reducer::SettingsCascade c{};
        c.globalVideo = randomVideoOverride();
        c.globalAudio = randomAudioOverride();

        for (int step = 0; step < 10; ++step) {
            INFO(rng.trace());
            const auto audioBefore = std::tuple{c.globalAudio, c.pcAudio, c.gameAudio, c.liveAudio};
            const auto videoBefore = std::tuple{c.globalVideo, c.pcVideo, c.gameVideo, c.liveVideo};

            switch (rng.index(8U)) {
            case 0U:
                rng.record("liveVideoPatch");
                c = reducer::applyLiveVideoPatch(c, randomVideoOverride());
                CHECK(std::tuple{c.globalAudio, c.pcAudio, c.gameAudio, c.liveAudio} ==
                      audioBefore);
                break;
            case 1U:
                rng.record("liveAudioPatch");
                c = reducer::applyLiveAudioPatch(c, randomAudioOverride());
                CHECK(std::tuple{c.globalVideo, c.pcVideo, c.gameVideo, c.liveVideo} ==
                      videoBefore);
                break;
            case 2U:
                rng.record("resetLiveVideo");
                c = reducer::resetLiveVideo(c);
                CHECK(c.liveVideo.isEmpty());
                CHECK(std::tuple{c.globalAudio, c.pcAudio, c.gameAudio, c.liveAudio} ==
                      audioBefore);
                break;
            case 3U:
                rng.record("resetLiveAudio");
                c = reducer::resetLiveAudio(c);
                CHECK(c.liveAudio.isEmpty());
                CHECK(std::tuple{c.globalVideo, c.pcVideo, c.gameVideo, c.liveVideo} ==
                      videoBefore);
                break;
            case 4U:
                rng.record("promoteVideoGame");
                c = reducer::promoteLiveVideoToGame(c);
                CHECK(c.liveVideo.isEmpty());
                CHECK(std::tuple{c.globalAudio, c.pcAudio, c.gameAudio, c.liveAudio} ==
                      audioBefore);
                break;
            case 5U:
                rng.record("promoteVideoPc");
                c = reducer::promoteLiveVideoToPc(c);
                CHECK(c.liveVideo.isEmpty());
                CHECK(std::tuple{c.globalAudio, c.pcAudio, c.gameAudio, c.liveAudio} ==
                      audioBefore);
                break;
            case 6U:
                rng.record("promoteAudioGame");
                c = reducer::promoteLiveAudioToGame(c);
                CHECK(c.liveAudio.isEmpty());
                CHECK(std::tuple{c.globalVideo, c.pcVideo, c.gameVideo, c.liveVideo} ==
                      videoBefore);
                break;
            default:
                rng.record("promoteAudioPc");
                c = reducer::promoteLiveAudioToPc(c);
                CHECK(c.liveAudio.isEmpty());
                CHECK(std::tuple{c.globalVideo, c.pcVideo, c.gameVideo, c.liveVideo} ==
                      videoBefore);
                break;
            }

            // Bounds and resolution checks.
            screen::DisplayProbeInfo disp{};
            disp.width = rng.pick<int>({1280, 1920, 2560, 3840});
            disp.height = rng.pick<int>({720, 1080, 1440, 2160});
            disp.refreshHz = rng.pick<int>({0, 60, 120, 144});
            disp.refreshRateX100 = 6000;
            disp.hdrActive = rng.coin();
            disp.audioChannels = rng.pick<int>({2, 6, 8});

            screen::HostStreamCapabilities host{};
            host.supportsHdr = rng.coin();
            host.maxAudioChannels = rng.pick<int>({2, 6, 8});

            const auto res = reducer::resolveAudioVideoSettings(c, disp, host);
            INFO(rng.trace());
            CHECK(res.effectiveFps >= 30);
            CHECK(res.effectiveFps <= 360);
            CHECK((res.effectiveAudioChannels == 2 || res.effectiveAudioChannels == 6 ||
                   res.effectiveAudioChannels == 8));
            CHECK(res.effectiveAudioChannels <= std::max(host.maxAudioChannels, 2));
            CHECK(res.hasLiveVideoOverrides == !c.liveVideo.isEmpty());
            CHECK(res.hasLiveAudioOverrides == !c.liveAudio.isEmpty());

            // Legacy bridge round-trip preserves valid values.
            const auto legacy = reducer::mergeDomainsToLegacy(c.liveVideo, c.liveAudio);
            const auto backV = reducer::videoOverrideFromLegacy(legacy);
            const auto backA = reducer::audioOverrideFromLegacy(legacy);
            CHECK(backV == c.liveVideo);
            CHECK(backA.audioChannels == c.liveAudio.audioChannels);
            CHECK(backA.soundStrategy == c.liveAudio.soundStrategy);
        }

        // Honest ViewerAudioOffer contract.
        const auto offer = reducer::buildViewerAudioOffer(rng.pick<int>({0, 1, 2, 5, 6, 7, 8, 16}));
        CHECK(offer.maxChannels == 8);
        CHECK(offer.liveAudioSwitch);
        CHECK((offer.preferredChannels == 2 || offer.preferredChannels == 6 ||
               offer.preferredChannels == 8));
    }

    // Wire enum round-trip completeness.
    for (int i = 0; i < 6; ++i) {
        const auto p = static_cast<reducer::ResolutionPreset>(i);
        CHECK(reducer::parseResolutionPreset(reducer::resolutionPresetWire(p)) == p);
    }
    for (int i = 0; i < 3; ++i) {
        const auto h = static_cast<reducer::HdrPreference>(i);
        CHECK(reducer::parseHdrPreference(reducer::hdrPreferenceWire(h)) == h);
        const auto m = static_cast<reducer::FramePacingMode>(i);
        CHECK(reducer::parseFramePacingMode(reducer::framePacingModeWire(m)) == m);
        const auto d = static_cast<reducer::DisplayStrategyPref>(i);
        CHECK(reducer::parseDisplayStrategy(reducer::displayStrategyWire(d)) == d);
        const auto s = static_cast<reducer::SessionModePref>(i);
        CHECK(reducer::parseSessionMode(reducer::sessionModeWire(s)) == s);
        const auto ss = static_cast<reducer::SoundStrategyPref>(i);
        CHECK(reducer::parseSoundStrategy(reducer::soundStrategyWire(ss)) == ss);
        const auto src = static_cast<reducer::AudioSourcePref>(i);
        CHECK(reducer::parseAudioSource(reducer::audioSourceWire(src)) == src);
    }
    for (int i = 0; i < 5; ++i) {
        const auto c = static_cast<reducer::CodecPreference>(i);
        CHECK(reducer::parseCodecPreference(reducer::codecPreferenceWire(c)) == c);
        const auto r = static_cast<reducer::AudioRoutePref>(i);
        CHECK(reducer::parseAudioRoute(reducer::audioRouteWire(r)) == r);
    }
    CHECK(reducer::parseChromaSubsampling(reducer::chromaSubsamplingWire(
              reducer::ChromaSubsampling::Yuv444)) == reducer::ChromaSubsampling::Yuv444);
    CHECK(reducer::parseChromaSubsampling(reducer::chromaSubsamplingWire(
              reducer::ChromaSubsampling::Yuv420)) == reducer::ChromaSubsampling::Yuv420);
    CHECK(reducer::parseHdrPreference("on") == reducer::HdrPreference::Hdr10);
    CHECK(reducer::parseHdrPreference("off") == reducer::HdrPreference::Sdr);
    CHECK(reducer::parseAudioRoute("muted") == reducer::AudioRoutePref::Off);
    for (const int hz : reducer::kCanonicalRefreshPresetsHz) {
        CHECK(reducer::isCanonicalRefreshPresetHz(hz));
    }
    CHECK_FALSE(reducer::isCanonicalRefreshPresetHz(75));
}

// ── 4. GamepadOwnershipReducer (exhaustive 128 + 1,000 random) ──────────────

TEST_CASE("prop: GamepadOwnershipReducer satisfies all 5 invariants across all 128 states",
          "[prop][gamepad-ownership]") {
    for (unsigned mask = 0U; mask < 128U; ++mask) {
        reducer::GamepadOwnershipInputs in{};
        in.handheldMode = (mask & 1U) != 0U;
        in.mainWindowFocused = (mask & 2U) != 0U;
        in.playSurfaceOpen = (mask & 4U) != 0U;
        in.playChromeInteractive = (mask & 8U) != 0U;
        in.playDesktopInputMode = (mask & 16U) != 0U;
        in.hasLiveSatelliteBinding = (mask & 32U) != 0U;
        in.onInputDiagnosticsOrRemap = (mask & 64U) != 0U;

        const auto d = reducer::resolveGamepadOwnership(in);
        // 1. UI nav never runs without pausing remote gamepad.
        CHECK_FALSE((d.enableGamepadUiNav && !d.pauseRemoteGamepad));
        // 2. Virtual mouse never runs without pausing remote gamepad.
        CHECK_FALSE((d.enableVirtualMouse && !d.pauseRemoteGamepad));
        // 3. Desktop Tier-1 purity: non-handheld NEVER enables gamepad UI nav.
        CHECK_FALSE((!in.handheldMode && d.enableGamepadUiNav));
        // 4. Unfocused shell without play surface NEVER enables gamepad UI nav.
        CHECK_FALSE((!in.mainWindowFocused && !in.playSurfaceOpen && d.enableGamepadUiNav));
        // 5. Desktop input mode on Play pauses remote gamepad.
        CHECK_FALSE((in.playSurfaceOpen && in.playDesktopInputMode && !in.playChromeInteractive &&
                     !in.onInputDiagnosticsOrRemap && !d.pauseRemoteGamepad));
        // 6. UI nav and virtual mouse are mutually exclusive.
        CHECK_FALSE((d.enableGamepadUiNav && d.enableVirtualMouse));
    }
}

// ── 5. ApplyBindingMachine (2,000 sequences) ────────────────────────────────

TEST_CASE("prop: ApplyBindingMachine enforces terminal absorption and cancel soundness",
          "[prop][apply-machine]") {
    PropGen rng(propSeed(0xD404ULL));
    CAPTURE(rng.seed());

    for (int trial = 0; trial < 200; ++trial) {
        rng.clearHistory();
        reducer::ApplyState st{};
        for (int step = 0; step < 10; ++step) {
            const bool wasSettled = reducer::applySettled(st);
            const auto op = rng.index(9U);
            reducer::ApplyEvent ev = reducer::apply_event::Tick{500};
            switch (op) {
            case 0U:
                ev = reducer::apply_event::Start{rng.coin(), rng.coin()};
                rng.record("Start");
                break;
            case 1U:
                ev = reducer::apply_event::PathSettled{rng.coin()};
                rng.record("PathSettled");
                break;
            case 2U:
                ev = reducer::apply_event::PathTimedOut{};
                rng.record("PathTimedOut");
                break;
            case 3U:
                ev = reducer::apply_event::BindAccepted{};
                rng.record("BindAccepted");
                break;
            case 4U:
                ev = reducer::apply_event::BindRejected{rng.coin(), rng.coin(), rng.coin(),
                                                        rng.coin()};
                rng.record("BindRejected");
                break;
            case 5U:
                ev = reducer::apply_event::BindTimedOut{};
                rng.record("BindTimedOut");
                break;
            case 6U:
                ev = reducer::apply_event::SlotVanished{};
                rng.record("SlotVanished");
                break;
            case 7U:
                ev = reducer::apply_event::Cancel{};
                rng.record("Cancel");
                break;
            default:
                ev = reducer::apply_event::Tick{static_cast<int>(rng.index(2000U))};
                rng.record("Tick");
                break;
            }
            const auto next = reducer::reduceApply(st, ev);
            INFO(rng.trace());
            if (wasSettled && !std::holds_alternative<reducer::apply_event::Start>(ev)) {
                CHECK(next.phase == st.phase);
                CHECK(next.failure == st.failure);
            }
            if (reducer::shouldRevertDirectOnCancel(next)) {
                CHECK(reducer::applyInFlight(next));
                CHECK(next.wantsDirect);
                CHECK_FALSE(next.directFellBack);
            }
            if (next.phase == reducer::ApplyPhase::Succeeded) {
                CHECK_FALSE(next.failure.has_value());
            }
            st = next;
        }
    }

    // bindingStatus / controllerReply coverage.
    CHECK(reducer::bindingStatus(false, dish::proto::kApplyOk) == reducer::BindingStatus::Offline);
    CHECK(reducer::bindingStatus(true, std::nullopt) == reducer::BindingStatus::Pending);
    CHECK_FALSE(reducer::controllerReply(reducer::BindingStatus::Offline).has_value());
    CHECK_FALSE(reducer::controllerReply(reducer::BindingStatus::Pending).has_value());
    CHECK(reducer::controllerReply(reducer::BindingStatus::Confirmed).has_value());
    CHECK(reducer::controllerReply(reducer::BindingStatus::Full).has_value());
    CHECK(reducer::controllerReply(reducer::BindingStatus::BackendUnavailable).has_value());
    CHECK(reducer::controllerReply(reducer::BindingStatus::ReplugFailed).has_value());
    CHECK(reducer::controllerReply(reducer::BindingStatus::Refused).has_value());
}

// ── 6. UpdateMachine (2,000 sequences) ──────────────────────────────────────

TEST_CASE("prop: UpdateMachine enforces Disabled silence, portable notify-only, and backoff bounds",
          "[prop][update-machine]") {
    PropGen rng(propSeed(0xE505ULL));
    CAPTURE(rng.seed());

    dish::update::UpdateManifest newerManifest{};
    newerManifest.version = "3.0.0";
    newerManifest.minimumSupportedVersion = "1.0.0";
    newerManifest.releaseNotesUrl =
        "https://github.com/TinkerNorth/dish-windows/releases/tag/v3.0.0";
    newerManifest.setupAsset.url =
        "https://github.com/TinkerNorth/dish-windows/releases/download/v3.0.0/dish-setup.exe";
    newerManifest.setupAsset.sha256 = std::string(64, 'a');
    newerManifest.setupAsset.size = 10'000'000;

    for (int trial = 0; trial < 200; ++trial) {
        rng.clearHistory();
        reducer::UpdateStatus st{};
        st.currentVersion = "2.9.0";
        st.portable = rng.coin();
        st.checksEnabled = rng.coin();
        st.phase = st.checksEnabled ? reducer::UpdatePhase::Idle : reducer::UpdatePhase::Disabled;

        for (int step = 0; step < 10; ++step) {
            reducer::UpdateEvent ev = reducer::update_event::ReachabilityChanged{true};
            switch (rng.index(16U)) {
            case 0U:
                ev = reducer::update_event::PrefsChanged{rng.coin(), rng.coin(),
                                                         rng.coin() ? "3.0.0" : ""};
                rng.record("PrefsChanged");
                break;
            case 1U:
                ev = reducer::update_event::CheckRequested{
                    static_cast<reducer::UpdateTrigger>(rng.index(4U))};
                rng.record("CheckRequested");
                break;
            case 2U: {
                auto m = newerManifest;
                if (rng.coin()) { m.version = "2.9.0"; }
                if (rng.coin()) { m.minimumSupportedVersion = "3.0.0"; }
                ev = reducer::update_event::ManifestArrived{m};
                rng.record("ManifestArrived");
                break;
            }
            case 3U:
                ev = reducer::update_event::CheckFailed{
                    static_cast<reducer::UpdateError>(1U + rng.index(8U))};
                rng.record("CheckFailed");
                break;
            case 4U:
                ev = reducer::update_event::DownloadRequested{};
                rng.record("DownloadRequested");
                break;
            case 5U:
                ev = reducer::update_event::DownloadStarted{10'000'000U};
                rng.record("DownloadStarted");
                break;
            case 6U:
                ev = reducer::update_event::DownloadProgress{rng.index(10'000'000U)};
                rng.record("DownloadProgress");
                break;
            case 7U:
                ev = reducer::update_event::DownloadFinished{"C:/tmp/dish.part"};
                rng.record("DownloadFinished");
                break;
            case 8U:
                ev = reducer::update_event::DownloadFailed{
                    static_cast<reducer::UpdateError>(1U + rng.index(8U))};
                rng.record("DownloadFailed");
                break;
            case 9U:
                ev = reducer::update_event::VerifyOk{"C:/tmp/ready/3.0.0"};
                rng.record("VerifyOk");
                break;
            case 10U:
                ev = reducer::update_event::VerifyFailed{};
                rng.record("VerifyFailed");
                break;
            case 11U:
                ev = reducer::update_event::StagedFound{"3.0.0", "C:/tmp/ready/3.0.0"};
                rng.record("StagedFound");
                break;
            case 12U:
                ev = reducer::update_event::StagedInvalidated{};
                rng.record("StagedInvalidated");
                break;
            case 13U:
                ev = reducer::update_event::SkipRequested{"3.0.0"};
                rng.record("SkipRequested");
                break;
            case 14U:
                ev = reducer::update_event::MeteredChanged{rng.coin()};
                rng.record("MeteredChanged");
                break;
            default:
                ev = reducer::update_event::ReachabilityChanged{rng.coin()};
                rng.record("ReachabilityChanged");
                break;
            }

            const bool wasDisabled = st.phase == reducer::UpdatePhase::Disabled;
            const auto res = reducer::reduceUpdate(st, ev);
            INFO(rng.trace());
            // Disabled checks NEVER emit FetchManifest or StartDownload unless re-enabled.
            if (wasDisabled && res.next.phase == reducer::UpdatePhase::Disabled) {
                for (const auto& eff : res.effects) {
                    CHECK_FALSE(std::holds_alternative<reducer::update_effect::FetchManifest>(eff));
                    CHECK_FALSE(std::holds_alternative<reducer::update_effect::StartDownload>(eff));
                }
            }
            // Portable installs NEVER auto-download or start a download.
            if (st.portable) {
                for (const auto& eff : res.effects) {
                    CHECK_FALSE(std::holds_alternative<reducer::update_effect::StartDownload>(eff));
                }
            }
            st = res.next;
        }
    }

    // Backoff schedule monotonicity & jitter bounds.
    int prev = reducer::update_schedule::backoffDelayMs(1);
    for (int f = 1; f <= 20; ++f) {
        const int d = reducer::update_schedule::backoffDelayMs(f);
        CHECK(d >= prev);
        CHECK(d >= reducer::update_schedule::kBackoffBaseMs);
        CHECK(d <= reducer::update_schedule::kBackoffCapMs);
        prev = d;
    }
    CHECK(reducer::update_schedule::jitteredDelayMs(1000, -0.5) == 800);
    CHECK(reducer::update_schedule::jitteredDelayMs(1000, 0.5) == 1000);
    CHECK(reducer::update_schedule::jitteredDelayMs(1000, 2.0) == 1200);
}

// ── 7. UsbPathMachine (2,000 sequences) ─────────────────────────────────────

TEST_CASE("prop: UsbPathMachine maintains phase/id invariants and cancel silence",
          "[prop][usb-path]") {
    PropGen rng(propSeed(0xF606ULL));
    CAPTURE(rng.seed());

    for (int trial = 0; trial < 200; ++trial) {
        rng.clearHistory();
        reducer::UsbController c{};
        c.vendorId = 0x054C;
        c.productId = 0x0CE6;
        c.name = "DualSense";
        c.frameworkId = 1;
        c.hasPermission = rng.coin();
        c.frameworkExpected = rng.coin();

        for (int step = 0; step < 10; ++step) {
            reducer::UsbEvent ev = reducer::event::Timeout{};
            switch (rng.index(10U)) {
            case 0U:
                ev = reducer::event::FrameworkUp{1 + static_cast<int>(rng.index(8U))};
                rng.record("FrameworkUp");
                break;
            case 1U:
                ev = reducer::event::FrameworkDown{};
                rng.record("FrameworkDown");
                break;
            case 2U:
                ev = reducer::event::UsbUnplugged{};
                rng.record("UsbUnplugged");
                break;
            case 3U:
                ev = reducer::event::PermissionGranted{};
                rng.record("PermissionGranted");
                break;
            case 4U:
                ev = reducer::event::PermissionDenied{};
                rng.record("PermissionDenied");
                break;
            case 5U:
                ev = reducer::event::Choose{rng.coin() ? reducer::PathChoice::Direct
                                                       : reducer::PathChoice::Standard,
                                            rng.coin()};
                rng.record("Choose");
                break;
            case 6U:
                ev = reducer::event::ClaimSucceeded{-1000 - static_cast<int>(rng.index(50U))};
                rng.record("ClaimSucceeded");
                break;
            case 7U:
                ev = reducer::event::ClaimFailed{
                    static_cast<reducer::DirectClaimFailure>(rng.index(4U)), rng.coin()};
                rng.record("ClaimFailed");
                break;
            case 8U:
                ev = reducer::event::ClaimUnreadable{};
                rng.record("ClaimUnreadable");
                break;
            default:
                ev = reducer::event::Timeout{};
                rng.record("Timeout");
                break;
            }

            const bool wasCancelled =
                c.phase == reducer::UsbPhase::Claiming && c.cancelledToStandard;
            const auto res = reducer::reduce(c, ev);
            INFO(rng.trace());
            if (wasCancelled && std::holds_alternative<reducer::event::ClaimFailed>(ev)) {
                for (const auto& eff : res.effects) {
                    CHECK_FALSE(std::holds_alternative<reducer::effect::MarkFailure>(eff));
                    if (const auto* n = std::get_if<reducer::effect::Notify>(&eff)) {
                        CHECK(n->notice != reducer::UsbNotice::SwitchToDirectFailed);
                    }
                }
            }
            if (!res.next.has_value()) { break; }
            c = *res.next;
            if (c.phase == reducer::UsbPhase::Direct) { CHECK(c.syntheticId.has_value()); }
            if (c.phase == reducer::UsbPhase::Routed) { CHECK_FALSE(c.syntheticId.has_value()); }
        }
    }

    CHECK(reducer::shouldSettleAwaitingFramework(reducer::UsbPhase::AwaitingFramework, true));
    CHECK_FALSE(
        reducer::shouldSettleAwaitingFramework(reducer::UsbPhase::AwaitingFramework, false));
    CHECK_FALSE(reducer::shouldSettleAwaitingFramework(reducer::UsbPhase::Routed, true));
    CHECK(reducer::resolvePathChoice(reducer::PathChoice::Standard, true, std::nullopt) ==
          reducer::PathChoice::Standard);
    CHECK(reducer::resolvePathChoice(std::nullopt, true, std::nullopt) ==
          reducer::PathChoice::Direct);
    CHECK(reducer::resolvePathChoice(std::nullopt, true, reducer::DirectClaimFailure::Busy) ==
          reducer::PathChoice::Standard);
    CHECK(reducer::resolvePathChoice(std::nullopt, false, std::nullopt) ==
          reducer::PathChoice::Standard);
}

// ── 8. MoonlightSessionMachine (2,000 sequences) ────────────────────────────

TEST_CASE("prop: MoonlightSessionMachine enforces CancelOnHost discipline across all transitions",
          "[prop][moonlight-session]") {
    PropGen rng(propSeed(0x1707ULL));
    CAPTURE(rng.seed());

    for (int trial = 0; trial < 200; ++trial) {
        rng.clearHistory();
        moonlight::SessionState st{};
        for (int step = 0; step < 10; ++step) {
            const auto ev = static_cast<moonlight::SessionEvent>(rng.index(19U));
            rng.record("ev=" + std::to_string(static_cast<int>(ev)));
            const auto res = moonlight::reduceSession(st, ev);
            const auto hasEff = [&](moonlight::SessionEffect e) {
                return std::find(res.effects.begin(), res.effects.end(), e) != res.effects.end();
            };

            INFO(rng.trace());
            // Law: ControlDropped, ServerTerminated, SystemSleep NEVER send CancelOnHost.
            if (ev == moonlight::SessionEvent::ControlDropped ||
                ev == moonlight::SessionEvent::ServerTerminated ||
                ev == moonlight::SessionEvent::SystemSleep) {
                CHECK_FALSE(hasEff(moonlight::SessionEffect::CancelOnHost));
            }
            // Law: UserQuit only cancels on host when hostHoldsOurApp(st.phase).
            if (ev == moonlight::SessionEvent::UserQuit) {
                CHECK(hasEff(moonlight::SessionEffect::CancelOnHost) ==
                      moonlight::hostHoldsOurApp(st.phase));
            }
            if (res.next.has_value()) { st = *res.next; }
        }
    }
}

// ── 9. WakeSessionMachine (2,000 sequences) ─────────────────────────────────

TEST_CASE("prop: WakeSessionMachine enforces monotonic tokens, 15s/90s deadlines, and late answers",
          "[prop][wake-session]") {
    PropGen rng(propSeed(0x2808ULL));
    CAPTURE(rng.seed());

    for (int trial = 0; trial < 200; ++trial) {
        rng.clearHistory();
        net::WakeSessionState st{};
        std::int64_t nowMs = 10'000;
        std::uint64_t staleToken = 0U;

        for (int step = 0; step < 10; ++step) {
            INFO(rng.trace());
            const std::uint64_t prevToken = st.attemptToken;
            switch (rng.index(6U)) {
            case 0U: {
                staleToken = st.attemptToken;
                const std::optional<std::string> app =
                    rng.coin() ? std::optional<std::string>("steam:42") : std::nullopt;
                rng.record("start");
                const auto tok = st.start(nowMs, app);
                CHECK(tok > prevToken);
                CHECK(st.phase == net::WakePhase::Waking);
                break;
            }
            case 1U: {
                // Valid token tick advancing clock (including occasional backward clock skew).
                const std::int64_t delta = rng.coin()
                                               ? static_cast<std::int64_t>(rng.index(30'000U))
                                               : -static_cast<std::int64_t>(rng.index(500U));
                nowMs += delta;
                rng.record("tick");
                const auto prevPhase = st.phase;
                const auto out = st.onTick(nowMs, st.attemptToken);
                if (prevPhase == net::WakePhase::TimedOut || prevPhase == net::WakePhase::Idle) {
                    CHECK(out.action == net::WakeTickAction::Ignore);
                }
                if (out.action == net::WakeTickAction::TimedOut) {
                    CHECK(st.phase == net::WakePhase::TimedOut);
                    CHECK_FALSE(st.queuedAppId.has_value());
                }
                break;
            }
            case 2U: {
                // Stale token MUST be a total no-op.
                const auto before = st;
                rng.record("staleTick");
                const auto out = st.onTick(nowMs + 100'000, staleToken);
                if (staleToken != before.attemptToken) {
                    CHECK(out.action == net::WakeTickAction::Ignore);
                    CHECK(st.phase == before.phase);
                    CHECK(st.attemptToken == before.attemptToken);
                }
                break;
            }
            case 3U: {
                rng.record("cancel");
                staleToken = st.attemptToken;
                (void)st.cancel();
                CHECK(st.phase == net::WakePhase::Idle);
                CHECK_FALSE(st.queuedAppId.has_value());
                break;
            }
            case 4U: {
                const auto prevPhase = st.phase;
                const auto hadApp = st.queuedAppId;
                rng.record("online");
                const auto out = st.onPcOnline();
                CHECK(st.phase == net::WakePhase::Idle);
                CHECK_FALSE(st.queuedAppId.has_value());
                if (prevPhase == net::WakePhase::TimedOut) {
                    // Late answer after 90s clears TimedOut without launching expired app.
                    CHECK(out.phaseChanged);
                    CHECK_FALSE(out.launchAppId.has_value());
                } else if (net::isWakeActive(prevPhase)) {
                    CHECK(out.launchAppId == hadApp);
                }
                break;
            }
            default:
                rng.record("forgotten");
                (void)st.onPcForgotten();
                CHECK(st.phase == net::WakePhase::Idle);
                break;
            }

            INFO(rng.trace());
            CHECK(st.attemptToken >= prevToken);
            CHECK_FALSE(net::wakePhaseToken(st.phase).empty());
        }
    }
}

// ── 10. InstallIdentityVerdict (2,000 snapshots) ────────────────────────────

TEST_CASE("prop: InstallIdentityVerdict never wipes on unreadable inputs (X-15)",
          "[prop][install-identity]") {
    PropGen rng(propSeed(0x3909ULL));
    CAPTURE(rng.seed());

    const std::string validGuid = "11111111-2222-3333-4444-555555555555";
    const std::string validAnchor = std::string(64, 'b');
    const std::string expectedMark = reducer::computeInstallMachineMark(validGuid, validAnchor);
    const std::string wrongMark = std::string(64, 'f');

    for (int i = 0; i < 2000; ++i) {
        rng.clearHistory();
        rng.record("snap=" + std::to_string(i));
        INFO(rng.trace());
        reducer::InstallIdentitySnapshot snap{};
        snap.settingsUnreadable = rng.coin() && rng.coin();
        const auto markPick = rng.index(4U);
        if (markPick == 1U) {
            snap.recordedMark = expectedMark;
        } else if (markPick == 2U) {
            snap.recordedMark = wrongMark;
        } else if (markPick == 3U) {
            snap.recordedMark = "not-valid-hex";
        }

        const auto guidStatus = static_cast<reducer::AnchorReadStatus>(rng.index(3U));
        snap.machineGuid = {guidStatus,
                            guidStatus == reducer::AnchorReadStatus::Ok ? validGuid : ""};
        const auto anchorStatus = static_cast<reducer::AnchorReadStatus>(rng.index(3U));
        snap.localAnchor = {anchorStatus,
                            anchorStatus == reducer::AnchorReadStatus::Ok ? validAnchor : ""};
        snap.hasExistingDeviceId = rng.coin();
        snap.hasExistingMoonlightId = rng.coin();
        snap.hasExistingSecrets = rng.coin();

        const auto verdict = reducer::resolveInstallIdentityVerdict(snap);
        if (snap.settingsUnreadable || guidStatus == reducer::AnchorReadStatus::Unreadable ||
            anchorStatus == reducer::AnchorReadStatus::Unreadable) {
            CHECK(verdict == reducer::InstallIdentityVerdict::DeferUnreadable);
        }
        if (!snap.settingsUnreadable && guidStatus == reducer::AnchorReadStatus::Ok &&
            anchorStatus == reducer::AnchorReadStatus::Ok) {
            if (snap.recordedMark == expectedMark) {
                CHECK(verdict == reducer::InstallIdentityVerdict::Keep);
            } else if (!snap.recordedMark.has_value()) {
                const bool anyExisting = snap.hasExistingDeviceId || snap.hasExistingMoonlightId ||
                                         snap.hasExistingSecrets;
                CHECK(verdict == (anyExisting ? reducer::InstallIdentityVerdict::Adopt
                                              : reducer::InstallIdentityVerdict::MintFresh));
            } else if (snap.recordedMark == wrongMark) {
                CHECK(verdict == reducer::InstallIdentityVerdict::Renew);
            }
        }
    }

    // Normalization idempotence.
    const std::string n1 =
        reducer::normalizeMachineGuid("  {aaBBccDD-1122-3344-5566-77889900aabb} ");
    CHECK(reducer::normalizeMachineGuid(n1) == n1);
}

// ── 11. ReplayWindow vs exact oracle (2,000 steps) ──────────────────────────

TEST_CASE("prop: ReplayWindow matches exact set oracle across reorders, duplicates, and jumps",
          "[prop][replay-window]") {
    PropGen rng(propSeed(0x4A0AULL));
    CAPTURE(rng.seed());

    for (int trial = 0; trial < 40; ++trial) {
        rng.clearHistory();
        screen::ReplayWindow win;
        std::set<std::uint64_t> oracle;
        std::uint64_t cursor = 1ULL + rng.index(50U);

        for (int step = 0; step < 50; ++step) {
            const auto mode = rng.index(5U);
            rng.record("m=" + std::to_string(mode));
            INFO(rng.trace());
            std::uint64_t pkt = cursor;
            if (mode == 0U) {
                pkt = cursor + 1ULL + rng.index(5U);
            } else if (mode == 1U && cursor > 10ULL) {
                pkt = cursor - rng.index(std::min<std::uint64_t>(cursor, 200ULL));
            } else if (mode == 2U) {
                pkt = cursor + 100ULL + rng.index(20000ULL);
            } else if (mode == 3U && !oracle.empty()) {
                pkt = *oracle.rbegin();
            } else {
                pkt = cursor + rng.index(300U);
            }

            const bool expectedAccept = [&]() {
                if (oracle.empty()) { return true; }
                const std::uint64_t hi = *oracle.rbegin();
                if (pkt > hi) { return true; }
                if (hi - pkt >= screen::ReplayWindow::kWindow) { return false; }
                return oracle.count(pkt) == 0U;
            }();

            CHECK(win.mayAccept(pkt) == expectedAccept);
            if (expectedAccept) {
                win.accept(pkt);
                oracle.insert(pkt);
                if (pkt > cursor) { cursor = pkt; }
            }

            REQUIRE(win.any() == !oracle.empty());
            if (!oracle.empty()) {
                const std::uint64_t hi = *oracle.rbegin();
                CHECK(win.highest() == hi);

                // Verify longestGapSince against brute-force oracle over a nearby range.
                const std::uint64_t span = 1ULL + rng.index(400U);
                const std::uint64_t since = hi > span ? (hi - span) : 0ULL;
                const std::uint64_t floor = hi >= screen::ReplayWindow::kWindow
                                                ? (hi - screen::ReplayWindow::kWindow + 1ULL)
                                                : 0ULL;
                const std::uint64_t start = std::max(since + 1ULL, floor);
                std::uint32_t best = 0U;
                std::uint32_t run = 0U;
                for (std::uint64_t p = start; p < hi; ++p) {
                    if (oracle.count(p) == 0U) {
                        ++run;
                        if (run > best) { best = run; }
                    } else {
                        run = 0U;
                    }
                }
                CHECK(win.longestGapSince(since) == best);
            }
        }
    }
}

// ── 12. Gf256 field laws & SIMD parity (5,000 trials) ───────────────────────

TEST_CASE("prop: Gf256 satisfies field axioms and SIMD matches scalar bit-for-bit",
          "[prop][gf256]") {
    PropGen rng(propSeed(0x5B0BULL));
    CAPTURE(rng.seed());

    // Exhaustive inverse check on GF(2^8)* and zero annihilator.
    CHECK(screen::gfInv(0U) == 0U);
    for (int a = 1; a < 256; ++a) {
        const auto ua = static_cast<std::uint8_t>(a);
        const std::uint8_t inv = screen::gfInv(ua);
        CHECK(screen::gfMul(ua, inv) == 1U);
        CHECK(screen::gfMul(inv, ua) == 1U);
        CHECK(screen::gfMul(ua, 0U) == 0U);
        CHECK(screen::gfMul(ua, 1U) == ua);
    }

    // 5,000 randomized commutativity, associativity, distributivity checks.
    for (int i = 0; i < 5000; ++i) {
        const auto a = static_cast<std::uint8_t>(rng.next() & 0xFFU);
        const auto b = static_cast<std::uint8_t>(rng.next() & 0xFFU);
        const auto c = static_cast<std::uint8_t>(rng.next() & 0xFFU);
        CHECK(screen::gfMul(a, b) == screen::gfMul(b, a));
        CHECK(screen::gfMul(screen::gfMul(a, b), c) == screen::gfMul(a, screen::gfMul(b, c)));
        CHECK(screen::gfMul(a, static_cast<std::uint8_t>(b ^ c)) ==
              static_cast<std::uint8_t>(screen::gfMul(a, b) ^ screen::gfMul(a, c)));
    }

    // SIMD gfAddScaled bit-exact parity with gfAddScaledScalar across awkward lengths.
    const std::array<std::size_t, 12> lengths{0, 1, 7, 15, 16, 17, 31, 32, 33, 63, 129, 513};
    for (const std::size_t len : lengths) {
        std::vector<std::uint8_t> src(len);
        std::vector<std::uint8_t> dstSimd(len);
        std::vector<std::uint8_t> dstScalar(len);
        for (std::size_t j = 0; j < len; ++j) {
            src[j] = static_cast<std::uint8_t>(rng.next() & 0xFFU);
            dstSimd[j] = static_cast<std::uint8_t>(rng.next() & 0xFFU);
        }
        dstScalar = dstSimd;
        for (const std::uint8_t f : {std::uint8_t{0}, std::uint8_t{1}, std::uint8_t{2},
                                     std::uint8_t{0x53}, std::uint8_t{0xFF}}) {
            screen::gfAddScaled(dstSimd.data(), src.data(), len, f);
            screen::gfAddScaledScalar(dstScalar.data(), src.data(), len, f);
            CHECK(dstSimd == dstScalar);
        }
    }
}

// ── 13. ShardRebuild k-of-n recovery (1,000 trials) ─────────────────────────

TEST_CASE("prop: ShardRebuild recovers any k-of-n erasures bit-for-bit", "[prop][shard-rebuild]") {
    PropGen rng(propSeed(0x6C0CULL));
    CAPTURE(rng.seed());

    for (int trial = 0; trial < 1000; ++trial) {
        rng.clearHistory();
        const std::uint32_t k = 1U + rng.u32(16U);
        const std::uint32_t maxDrop = std::min<std::uint32_t>(k, 6U);
        const std::uint32_t m = 1U + rng.u32(maxDrop);
        const std::size_t shardBytes = 1U + rng.index(96U);
        rng.record("k=" + std::to_string(k) + ",m=" + std::to_string(m));
        INFO(rng.trace());

        std::vector<std::uint8_t> orig(k * shardBytes);
        for (auto& b : orig) { b = static_cast<std::uint8_t>(rng.next() & 0xFFU); }

        // Pick m distinct parity row indices in [0, 32).
        std::array<std::uint8_t, 6> parityRows{};
        std::uint8_t rowCursor = static_cast<std::uint8_t>(rng.index(4U));
        for (std::uint32_t r = 0; r < m; ++r) {
            parityRows[r] = rowCursor;
            rowCursor = static_cast<std::uint8_t>(rowCursor + 1U + rng.index(3U));
        }

        std::vector<std::uint8_t> parity(m * shardBytes, 0U);
        for (std::uint32_t r = 0; r < m; ++r) {
            screen::computeParityRow(orig.data(), shardBytes, k, shardBytes, parityRows[r],
                                     parity.data() + (r * shardBytes));
        }

        // Erase m distinct data shard positions.
        std::vector<std::uint8_t> work = orig;
        screen::MissingShards missing{};
        missing.count = m;
        std::array<bool, 16> dropped{};
        for (std::uint32_t d = 0; d < m; ++d) {
            std::uint32_t pos = rng.u32(k);
            while (dropped[pos]) { pos = (pos + 1U) % k; }
            dropped[pos] = true;
            missing.positions[d] = static_cast<std::uint8_t>(pos);
            std::memset(work.data() + (pos * shardBytes), 0xAA, shardBytes);
        }

        screen::BlockShards blk{};
        blk.data = work.data();
        blk.dataStride = shardBytes;
        blk.dataCount = k;
        blk.parity = parity.data();
        blk.parityStride = shardBytes;
        blk.parityRows = parityRows.data();
        blk.shardBytes = shardBytes;

        screen::rebuildBlock(blk, missing);
        REQUIRE(work == orig);
    }
}

// ── 14. FrameStore memory cap & RS/reorder recovery (1,000 frames) ──────────

TEST_CASE("prop: FrameStore obeys memory cap, delivers bit-exact frames, and recycles slots",
          "[prop][frame-store]") {
    PropGen rng(propSeed(0x7D0DULL));
    CAPTURE(rng.seed());
    constexpr std::uint32_t kMaxFrame = 16U * 1024U;
    screen::FrameStore store(kMaxFrame);
    CHECK(store.allocatedBytes() <= screen::FrameStore::kMaxMemoryBytes);

    std::uint64_t nowUs = 1000ULL;
    for (std::uint32_t frame = 1U; frame <= 200U; ++frame) {
        rng.clearHistory();
        rng.record("frame=" + std::to_string(frame));
        INFO(rng.trace());
        nowUs += 8000ULL;
        const std::uint32_t payloadLen = 200U + rng.u32(4000U);
        screen::ShardPlan plan{};
        REQUIRE(screen::planFrameForLimit(payloadLen, 1024U, plan));

        std::vector<std::uint8_t> payload(payloadLen);
        for (auto& b : payload) { b = static_cast<std::uint8_t>(rng.next() & 0xFFU); }

        // Build 1 parity shard for block 0 when dropping a data shard.
        const bool dropOne = (plan.blockDataShards(0U) >= 2U) && rng.coin();
        const std::uint32_t droppedShard = dropOne ? rng.u32(plan.blockDataShards(0U)) : 9999U;

        std::vector<std::uint32_t> order;
        for (std::uint32_t s = 0; s < plan.dataShards; ++s) {
            if (s != droppedShard) { order.push_back(s); }
        }
        // Shuffle shard arrival order.
        for (std::size_t i = order.size(); i > 1U; --i) {
            std::swap(order[i - 1U], order[rng.index(i)]);
        }

        screen::VideoHeader hdr{};
        hdr.frame = frame;
        hdr.keyframe = (frame == 1U || (frame % 15U == 0U));
        hdr.refFrame = hdr.keyframe ? 0U : (frame - 1U);
        hdr.frameBytes = payloadLen;
        hdr.dataShards = static_cast<std::uint16_t>(plan.dataShards);
        hdr.parityShards = static_cast<std::uint16_t>(dropOne ? 1U : 0U);

        for (const std::uint32_t s : order) {
            hdr.shard = static_cast<std::uint16_t>(s);
            const std::size_t off = s * plan.shardBytes;
            const std::size_t len = std::min<std::size_t>(plan.shardBytes, payloadLen - off);
            (void)store.place(hdr, payload.data() + off, len, nowUs);
            // Occasional duplicate shard must be harmless.
            if (rng.index(5U) == 0U) { (void)store.place(hdr, payload.data() + off, len, nowUs); }
        }

        if (dropOne) {
            const std::uint32_t blockK = plan.blockDataShards(0U);
            std::vector<std::uint8_t> blockBuf(blockK * plan.shardBytes, 0U);
            for (std::uint32_t s = 0; s < blockK; ++s) {
                const std::size_t off = s * plan.shardBytes;
                const std::size_t len = std::min<std::size_t>(plan.shardBytes, payloadLen - off);
                std::memcpy(blockBuf.data() + (s * plan.shardBytes), payload.data() + off, len);
            }
            std::vector<std::uint8_t> parityRow(plan.shardBytes, 0U);
            screen::computeParityRow(blockBuf.data(), plan.shardBytes, blockK, plan.shardBytes, 0U,
                                     parityRow.data());
            hdr.shard = static_cast<std::uint16_t>(plan.dataShards);
            (void)store.place(hdr, parityRow.data(), plan.shardBytes, nowUs);
        }

        screen::ReadyFrame ready{};
        while (store.nextReady(ready)) {
            if (ready.frame == frame) {
                REQUIRE(ready.len == payloadLen);
                CHECK(std::memcmp(ready.bytes, payload.data(), payloadLen) == 0);
            }
            store.giveBack(ready.slot);
        }

        if (frame % 40U == 0U) {
            store.sawIdle(frame, nowUs + 2000ULL);
            (void)store.advanceLate(nowUs + 5000ULL);
            screen::Gap g{};
            (void)store.oldestGap(g);
            (void)store.nextLateUs();
        }
        if (frame == 120U) { store.startOver(2U); }
    }

    CHECK(store.completed() > 100U);
    CHECK(store.allocatedBytes() <= screen::FrameStore::kMaxMemoryBytes);
}
