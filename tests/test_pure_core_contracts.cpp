// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt-free contract tests closing branch & MC/DC coverage gaps across
// Tier 0 pure-core modules (SessionInputMode, HostVendor, HandheldMode,
// HostProtocolAdapter, StreamDiagnostics, HostDeduplication,
// StreamQuickSettings, GameLibraryFilter, ScreenTelemetry).

#include "core/input/CaptureMode.h"
#include "core/library/GameLibraryFilter.h"
#include "core/moonlight/HostVendor.h"
#include "core/moonlight/MoonlightAudioStream.h"
#include "core/moonlight/MoonlightControl.h"
#include "core/net/HostProtocolAdapter.h"
#include "core/reducer/HandheldMode.h"
#include "core/reducer/HostDeduplication.h"
#include "core/reducer/SlotIdentity.h"
#include "core/reducer/UpdateMachine.h"
#include "core/reducer/UsbPathMachine.h"
#include "core/screen/AudioRenderFeeder.h"
#include "core/screen/FrameStore.h"
#include "core/screen/ScreenDecisions.h"
#include "core/screen/ScreenTelemetry.h"
#include "core/screen/SessionInputMode.h"
#include "core/screen/StreamDiagnostics.h"
#include "core/screen/StreamQuickSettings.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace scr = dish::screen;
namespace ml = dish::moonlight;
namespace red = dish::reducer;
namespace lib = dish::library;
namespace net = dish::net;

// ── SessionInputMode & ControllerVirtualMouse ───────────────────────────────

TEST_CASE("SessionInputMode: app-kind sync, host epochs, user overrides, and pointer lock",
          "[core][session-input-mode]") {
    CHECK(scr::sessionInputModeName(scr::SessionInputMode::Game) == "game");
    CHECK(scr::sessionInputModeName(scr::SessionInputMode::Desktop) == "desktop");
    CHECK(scr::parseSessionInputMode("desktop") == scr::SessionInputMode::Desktop);
    CHECK(scr::parseSessionInputMode("game") == scr::SessionInputMode::Game);
    CHECK(scr::parseSessionInputMode("other") == scr::SessionInputMode::Game);

    CHECK(scr::clipboardSyncModeName(scr::ClipboardSyncMode::Off) == "off");
    CHECK(scr::clipboardSyncModeName(scr::ClipboardSyncMode::Manual) == "manual");
    CHECK(scr::clipboardSyncModeName(scr::ClipboardSyncMode::Auto) == "auto");

    scr::SessionModeState st;
    st.pointerLocked = true;
    st.syncForAppKind("desktop");
    CHECK(st.mode == scr::SessionInputMode::Desktop);
    CHECK_FALSE(st.pointerLocked);
    CHECK_FALSE(st.setPointerLocked(true)); // Pointer lock refused in Desktop mode.

    st.clipboardMode = scr::ClipboardSyncMode::Auto;
    CHECK(st.shouldSendClipboardAuto());
    st.clipboardMode = scr::ClipboardSyncMode::Manual;
    CHECK_FALSE(st.shouldSendClipboardAuto());

    st.virtualKeyboardOpen = true;
    st.syncForAppKind("game", "game");
    CHECK(st.mode == scr::SessionInputMode::Game);
    CHECK_FALSE(st.virtualKeyboardOpen);
    CHECK(st.setPointerLocked(true));
    CHECK_FALSE(st.setPointerLocked(true)); // Unchanged returns false.

    // User override toggles Game -> Desktop and blocks AutoApp host changes,
    // but GameLaunched/GameExited clears the override.
    const auto wire = st.toggleUserMode();
    CHECK(wire.mode == dish::proto7::SessionModeWire::Desktop);
    CHECK(wire.reason == dish::proto7::SessionModeReason::UserOverride);
    CHECK(st.userOverridden);
    CHECK_FALSE(st.pointerLocked);

    dish::proto7::SessionModeMessage autoMsg{};
    autoMsg.mode = dish::proto7::SessionModeWire::Game;
    autoMsg.reason = dish::proto7::SessionModeReason::AutoApp;
    autoMsg.flags = dish::proto7::kSessionModeFlagCursorSeparate;
    autoMsg.screenEpoch = 5U;
    CHECK_FALSE(st.applyHostMode(autoMsg));
    CHECK(st.cursorSeparate);
    CHECK(st.lastHostEpoch == 5U);

    // Stale epoch is ignored even for GameLaunched.
    dish::proto7::SessionModeMessage staleMsg = autoMsg;
    staleMsg.reason = dish::proto7::SessionModeReason::GameLaunched;
    staleMsg.screenEpoch = 4U;
    CHECK_FALSE(st.applyHostMode(staleMsg));

    // Newer epoch GameLaunched clears override and switches to Game.
    dish::proto7::SessionModeMessage launchedMsg = autoMsg;
    launchedMsg.reason = dish::proto7::SessionModeReason::GameLaunched;
    launchedMsg.screenEpoch = 6U;
    CHECK(st.applyHostMode(launchedMsg));
    CHECK(st.mode == scr::SessionInputMode::Game);
    CHECK_FALSE(st.userOverridden);

    // GameExited switches to Desktop.
    dish::proto7::SessionModeMessage exitedMsg{};
    exitedMsg.mode = dish::proto7::SessionModeWire::Desktop;
    exitedMsg.reason = dish::proto7::SessionModeReason::GameExited;
    exitedMsg.screenEpoch = 0U;
    CHECK(st.applyHostMode(exitedMsg));
    CHECK(st.mode == scr::SessionInputMode::Desktop);

    const auto backToGame = st.toggleUserMode();
    CHECK(backToGame.mode == dish::proto7::SessionModeWire::Game);
}

TEST_CASE("SessionInputMode: ModeChordDetector & ControllerVirtualMouse drive cursor, drag, OSK, "
          "and scroll",
          "[core][session-input-mode]") {
    scr::ModeChordDetector chord;
    CHECK_FALSE(chord.update(false, false, 0ULL));
    CHECK_FALSE(chord.update(true, true, 100'000ULL)); // Suppressed by other chord button.
    CHECK_FALSE(chord.update(true, false, 200'000ULL));
    CHECK_FALSE(chord.update(true, false, 999'999ULL));
    CHECK(chord.update(true, false, 1'000'000ULL)); // Fires once at 800 ms.
    CHECK_FALSE(chord.update(true, false, 2'000'000ULL));
    chord.reset();
    CHECK_FALSE(chord.update(true, false, 3'000'000ULL));

    scr::ControllerVirtualMouse vm;
    vm.reset(32768U, 32768U);
    CHECK(vm.cursorX() == 32768U);
    CHECK(vm.cursorY() == 32768U);
    CHECK_FALSE(vm.dragLocked());

    // Deadzone input emits nothing.
    scr::VirtualMouseInput in{};
    in.rsX = 1000;
    in.rsY = -1000;
    auto out = vm.step(in, 0.016, 100U);
    CHECK_FALSE(out.emitPointerAbs);
    CHECK_FALSE(out.toggleOsk);

    // Full right-stick movement + left-stick scroll + X drag lock + Y OSK toggle + right click.
    in.rsX = 32767;
    in.rsY = 32767;
    in.lsX = 32767;
    in.lsY = -32767;
    in.btnX = true;
    in.btnY = true;
    in.lt = 200U;
    out = vm.step(in, 0.050, 200U);
    CHECK(out.emitPointerAbs);
    CHECK(out.toggleOsk);
    CHECK(vm.dragLocked());
    CHECK(vm.cursorX() > 32768U);
    CHECK(vm.cursorY() < 32768U);
    CHECK((out.pointerAbs.buttons & dish::proto7::kPtrBtnLeft) != 0U);
    CHECK((out.pointerAbs.buttons & dish::proto7::kPtrBtnRight) != 0U);
    CHECK((out.pointerAbs.flags & dish::proto7::kPtrAbsFlagHasMove) != 0U);
    CHECK((out.pointerAbs.flags & dish::proto7::kPtrAbsFlagHasButtons) != 0U);
    CHECK((out.pointerAbs.flags & dish::proto7::kPtrAbsFlagHasScroll) != 0U);

    // Swapped sticks mode drives cursor from left stick and scroll from right stick.
    in.swapSticks = true;
    in.btnX = false;
    in.btnY = false;
    in.lt = 0U;
    in.rt = 200U;
    out = vm.step(in, 0.016, 300U);
    CHECK(out.emitPointerAbs);
    CHECK_FALSE(out.toggleOsk);
}

// ── HostVendor & HostProtocolAdapter ────────────────────────────────────────

TEST_CASE("HostVendor: detects every host family, view-only permission, and wire round-trip",
          "[core][host-vendor]") {
    ml::ServerInfoMetadata info{};
    info.maxControllers = 20;
    info.hasPermissionTag = true;
    info.permissionMask = 0x03U; // view/list only

    CHECK(ml::detectHostVendor(info, false, true).vendor == ml::HostVendor::Satellite);
    CHECK(ml::detectHostVendor(info, true, false).vendor == ml::HostVendor::Punktfunk);

    info.isPunktfunkGameStream = true;
    CHECK(ml::detectHostVendor(info).vendor == ml::HostVendor::Punktfunk);
    info.isPunktfunkGameStream = false;

    info.isVibepolloMarker = true;
    const auto vibe = ml::detectHostVendor(info);
    CHECK(vibe.vendor == ml::HostVendor::Vibepollo);
    CHECK(vibe.hasWebUi);
    CHECK(vibe.viewOnlyPermission);
    CHECK(vibe.maxControllers == 16);
    info.isVibepolloMarker = false;

    info.isApolloMarker = true;
    info.permissionMask = 0x0013U; // controller bit set -> not view-only
    const auto apollo = ml::detectHostVendor(info);
    CHECK(apollo.vendor == ml::HostVendor::Apollo);
    CHECK_FALSE(apollo.viewOnlyPermission);
    info.isApolloMarker = false;

    info.isWolfMarker = true;
    CHECK(ml::detectHostVendor(info).vendor == ml::HostVendor::Wolf);
    info.isWolfMarker = false;

    info.appVersion = "7.1.431.-1";
    CHECK(ml::detectHostVendor(info).vendor == ml::HostVendor::Sunshine);
    info.appVersion.clear();
    info.serverSoftware = "LizardByte SUNSHINE v0.23";
    CHECK(ml::detectHostVendor(info).vendor == ml::HostVendor::Sunshine);

    info.serverSoftware.clear();
    CHECK(ml::detectHostVendor(info).vendor == ml::HostVendor::Unknown);

    // detail helpers & wire tokens.
    CHECK(ml::detail::containsAsciiIcase("abc", ""));
    CHECK_FALSE(ml::detail::containsAsciiIcase("ab", "abc"));
    CHECK(ml::detail::parseU32("1234", 0U) == 1234U);
    CHECK(ml::detail::parseU32("", 9U) == 9U);
    CHECK(ml::detail::parseU32("12x", 7U) == 7U);

    for (int i = 0; i <= 6; ++i) {
        const auto v = static_cast<ml::HostVendor>(i);
        CHECK_FALSE(ml::vendorDisplayName(v).empty());
        CHECK(ml::parseVendorWireToken(ml::vendorWireToken(v)) == v);
    }
    CHECK(ml::parseVendorWireToken("nonsense") == ml::HostVendor::Unknown);

    // HostProtocolAdapter helpers.
    CHECK(net::hostProtocolName(net::HostProtocolKind::Satellite) == "satellite");
    CHECK(net::hostProtocolName(net::HostProtocolKind::GameStream) == "gamestream");
    CHECK(net::hostProtocolName(net::HostProtocolKind::Punktfunk) == "punktfunk");

    const auto satCaps = net::capabilitiesForVendor(net::HostProtocolKind::Satellite,
                                                    ml::HostVendor::Satellite, 8, true, false);
    CHECK(satCaps.supportsCast);
    CHECK(satCaps.supportsStandaloneSound);
    CHECK(satCaps.supportsRemoteSleep);
    CHECK(satCaps.supportsChroma444);

    const auto wolfCaps = net::capabilitiesForVendor(net::HostProtocolKind::GameStream,
                                                     ml::HostVendor::Wolf, 4, false, true);
    CHECK_FALSE(wolfCaps.supportsCast);
    CHECK_FALSE(wolfCaps.supportsChroma444);
    CHECK(wolfCaps.supportsOtpPairing);

    const auto apolloCaps = net::capabilitiesForVendor(net::HostProtocolKind::GameStream,
                                                       ml::HostVendor::Apollo, 4, true, true);
    CHECK(apolloCaps.supportsChroma444);
}

// ── HandheldMode ────────────────────────────────────────────────────────────

TEST_CASE("HandheldMode: layout prefs, docked guardrail, glyphs, and chords",
          "[core][handheld-mode]") {
    for (int i = 0; i < 3; ++i) {
        const auto p = static_cast<red::LayoutPreference>(i);
        CHECK(red::parseLayoutPreference(red::layoutPreferenceName(p)) == p);
    }
    CHECK(red::parseLayoutPreference("bogus") == red::LayoutPreference::Auto);

    red::HandheldDetectionInputs in{};
    in.dmiProductName = "ROG Ally RC71L";
    in.primaryScreenDiagonalInches = 7.0;
    in.primaryIsInternalPanel = true;
    CHECK(red::resolveHandheldMode(in));

    // Docked external monitor guardrail forces desktop layout.
    in.primaryIsInternalPanel = false;
    CHECK_FALSE(red::resolveHandheldMode(in));
    in.primaryIsInternalPanel = true;
    in.primaryScreenDiagonalInches = 27.0;
    CHECK_FALSE(red::resolveHandheldMode(in));

    // Explicit overrides win over docked monitor.
    in.userPreference = red::LayoutPreference::Handheld;
    CHECK(red::resolveHandheldMode(in));
    in.userPreference = red::LayoutPreference::Desktop;
    CHECK_FALSE(red::resolveHandheldMode(in));
    in.cliForceHandheld = true;
    CHECK(red::resolveHandheldMode(in));

    // Built-in pad fallback on compact / unknown-diagonal small resolution.
    red::HandheldDetectionInputs compact{};
    compact.hasBuiltInPad = true;
    compact.primaryScreenDiagonalInches = 8.0;
    CHECK(red::resolveHandheldMode(compact));
    compact.primaryScreenDiagonalInches = 0.0;
    compact.primaryScreenWidthPx = 1280;
    compact.primaryScreenHeightPx = 800;
    CHECK(red::resolveHandheldMode(compact));
    compact.primaryScreenWidthPx = 2560;
    compact.primaryScreenHeightPx = 1440;
    CHECK_FALSE(red::resolveHandheldMode(compact));

    // Glyph families & USB identity mapping.
    CHECK(red::promptFamilyForUsbIdentity(0x054C, 0x0CE6) == red::PromptGlyphFamily::PlayStation);
    CHECK(red::promptFamilyForUsbIdentity(0x057E, 0x2009) == red::PromptGlyphFamily::Nintendo);
    CHECK(red::promptFamilyForUsbIdentity(0x28DE, 0x1205) == red::PromptGlyphFamily::SteamDeck);
    CHECK(red::promptFamilyForUsbIdentity(0x045E, 0x02EA) == red::PromptGlyphFamily::Xbox);
    CHECK(red::promptGlyphLabelsFor(red::PromptGlyphFamily::PlayStation).prevTab == "L1");
    CHECK(red::promptGlyphLabelsFor(red::PromptGlyphFamily::Nintendo).confirm == "B");
    CHECK(red::promptGlyphLabelsFor(red::PromptGlyphFamily::SteamDeck).prevTab == "L1");
    CHECK(red::promptGlyphLabelsFor(red::PromptGlyphFamily::Xbox).confirm == "A");

    // Chord detector: 4-button instant, L5 instant, Select+Start 600 ms hold, Select+Y Guide.
    red::HandheldChordDetector det;
    CHECK(det.update({true, true, true, true, false, false}, 0ULL) ==
          red::HandheldChordAction::ToggleOverlay);
    CHECK(det.update({true, true, true, true, false, false}, 100ULL) ==
          red::HandheldChordAction::None);
    CHECK(det.update({}, 200ULL) == red::HandheldChordAction::None);

    CHECK(det.update({false, false, false, false, false, true}, 300ULL) ==
          red::HandheldChordAction::ToggleOverlay);
    CHECK(det.update({}, 400ULL) == red::HandheldChordAction::None);

    CHECK(det.update({false, false, true, true, false, false}, 1000ULL) ==
          red::HandheldChordAction::None);
    CHECK(det.update({false, false, true, true, false, false}, 1000ULL + 600'000ULL) ==
          red::HandheldChordAction::ToggleOverlay);
    CHECK(det.update({false, false, true, true, false, false}, 1000ULL + 900'000ULL) ==
          red::HandheldChordAction::None);
    CHECK(det.update({}, 2'000'000ULL) == red::HandheldChordAction::None);

    CHECK(det.update({false, false, true, false, true, false}, 2'100'000ULL) ==
          red::HandheldChordAction::SendGuide);
    det.reset();
    CHECK(det.update({false, false, true, false, true, false}, 2'200'000ULL) ==
          red::HandheldChordAction::SendGuide);
}

// ── StreamDiagnostics & HostDeduplication ───────────────────────────────────

TEST_CASE("StreamDiagnostics: classifies every actionable cause with single primary fix",
          "[core][stream-diagnostics]") {
    scr::StreamDiagnosticInput in{};
    CHECK(scr::classifyStreamDiagnostic(in).kind == scr::StreamDiagnosticKind::None);

    in.paired = false;
    CHECK(scr::classifyStreamDiagnostic(in).primaryAction == scr::StreamFixAction::PairAgain);
    in.paired = true;
    in.certMismatch = true;
    CHECK(scr::classifyStreamDiagnostic(in).code == "needs_pairing");

    in.certMismatch = false;
    in.reachable = false;
    in.hasWolMac = true;
    CHECK(scr::classifyStreamDiagnostic(in).primaryAction == scr::StreamFixAction::WakePc);
    CHECK(scr::classifyStreamDiagnostic(in).code == "pc_sleeping");
    in.hasWolMac = false;
    CHECK(scr::classifyStreamDiagnostic(in).primaryAction == scr::StreamFixAction::Reconnect);
    CHECK(scr::classifyStreamDiagnostic(in).code == "pc_offline");

    in.reachable = true;
    in.cannotCapture = true;
    CHECK(scr::classifyStreamDiagnostic(in).kind == scr::StreamDiagnosticKind::CaptureBlocked);

    in.cannotCapture = false;
    in.viewerStalled = true;
    CHECK(scr::classifyStreamDiagnostic(in).kind == scr::StreamDiagnosticKind::NetworkStalled);
    in.viewerStalled = false;
    in.lossPercent = 5.5;
    CHECK(scr::classifyStreamDiagnostic(in).kind == scr::StreamDiagnosticKind::NetworkStalled);
    in.lossPercent = 0.0;
    in.pathLate = true;
    CHECK(scr::classifyStreamDiagnostic(in).primaryAction ==
          scr::StreamFixAction::OpenQuickSettings);
}

TEST_CASE(
    "HostDeduplication: normalizes MACs, merges protocols, ranks priority, and obeys override",
    "[core][host-dedup]") {
    CHECK(red::normalizeMacAddress("AA:BB:CC:DD:EE:FF") == "aabbccddeeff");
    CHECK(red::normalizeMacAddress("aa-bb-cc-dd-ee-ff") == "aabbccddeeff");
    CHECK(red::normalizeMacAddress("00:00:00:00:00:00").empty());
    CHECK(red::normalizeMacAddress("FF:FF:FF:FF:FF:FF").empty());
    CHECK(red::normalizeMacAddress("ZZ:BB:CC:DD:EE:FF").empty());
    CHECK(red::normalizeMacAddress("aabbcc").empty());
    CHECK(red::formatMacColonUpper("aa-bb-cc-dd-ee-ff") == "AA:BB:CC:DD:EE:FF");
    CHECK(red::formatMacColonUpper("invalid").empty());

    const std::vector<red::DiscoveredEndpoint> eps{
        {"ml:1", "", "10.0.0.5", "AA:BB:CC:DD:EE:01", net::HostProtocolKind::GameStream,
         ml::HostVendor::Apollo, false, true, 47989},
        {"sat:1", "Desk PC", "10.0.0.5", "", net::HostProtocolKind::Satellite,
         ml::HostVendor::Satellite, false, true, 9877},
        {"sat:1", "Desk PC", "10.0.0.5", "", net::HostProtocolKind::Satellite,
         ml::HostVendor::Satellite, false, true, 9877}, // duplicate skipped
        {"pf:1", "Desk PC", "", "AA:BB:CC:DD:EE:01", net::HostProtocolKind::Punktfunk,
         ml::HostVendor::Punktfunk, false, true, 9888},
        {"ml:2", "Living Room", "10.0.0.9", "AA:BB:CC:DD:EE:02", net::HostProtocolKind::GameStream,
         ml::HostVendor::Sunshine, true, false, 47989},
    };
    const auto cards = red::deduplicateHosts(eps);
    REQUIRE(cards.size() == 2U);
    CHECK(cards[0].hasMultipleProtocols());
    CHECK(cards[0].endpoints.size() == 3U);
    CHECK(cards[0].active.protocol == net::HostProtocolKind::Satellite);

    // Explicit user override pins Punktfunk by MAC.
    const auto overridden =
        red::deduplicateHosts(eps, {{"aabbccddee01", net::HostProtocolKind::Punktfunk}});
    CHECK(overridden[0].active.protocol == net::HostProtocolKind::Punktfunk);
}

// ── StreamQuickSettings, GameLibraryFilter, ScreenTelemetry ─────────────────

TEST_CASE("StreamQuickSettings: tokens, clamping, display summary, cascade, and Fast Path 1/2/3",
          "[core][stream-settings]") {
    CHECK(scr::parseTelemetryHudMode(scr::telemetryHudModeName(scr::TelemetryHudMode::Off)) ==
          scr::TelemetryHudMode::Off);
    CHECK(scr::parseTelemetryHudMode(scr::telemetryHudModeName(scr::TelemetryHudMode::Compact)) ==
          scr::TelemetryHudMode::Compact);
    CHECK(scr::parseTelemetryHudMode(scr::telemetryHudModeName(scr::TelemetryHudMode::Full)) ==
          scr::TelemetryHudMode::Full);
    CHECK(scr::streamSettingSourceName(scr::StreamSettingSource::Auto) == "auto");
    CHECK(scr::streamSettingSourceName(scr::StreamSettingSource::Global) == "global");
    CHECK(scr::streamSettingSourceName(scr::StreamSettingSource::PerPc) == "pc");
    CHECK(scr::streamSettingSourceName(scr::StreamSettingSource::PerGame) == "game");
    CHECK(scr::streamSettingSourceName(scr::StreamSettingSource::Live) == "live");
    CHECK(scr::liveApplyPathName(scr::LiveApplyPath::None) == "none");
    CHECK(scr::liveApplyPathName(scr::LiveApplyPath::ClientOnly) == "client_only");
    CHECK(scr::liveApplyPathName(scr::LiveApplyPath::FastPath1) == "fast_path_1");
    CHECK(scr::liveApplyPathName(scr::LiveApplyPath::FastPath2) == "fast_path_2");
    CHECK(scr::liveApplyPathName(scr::LiveApplyPath::FastPath3) == "fast_path_3");

    for (const int b : scr::kCanonicalBitrateLadderKbps) { CHECK(scr::isCanonicalBitrateKbps(b)); }
    CHECK_FALSE(scr::isCanonicalBitrateKbps(12345));
    CHECK(scr::isValidRefreshPreset(48));
    CHECK_FALSE(scr::isValidRefreshPreset(75));
    CHECK(scr::canonicalHdrWireToken("on") == "hdr10");
    CHECK(scr::canonicalHdrWireToken("off") == "sdr");
    CHECK(scr::canonicalHdrWireToken("auto") == "auto");

    CHECK(scr::resolutionTokenFromDimensions(0, 0) == "auto");
    CHECK(scr::resolutionTokenFromDimensions(1280, 720) == "720p");
    CHECK(scr::resolutionTokenFromDimensions(1920, 1080) == "1080p");
    CHECK(scr::resolutionTokenFromDimensions(2560, 1440) == "1440p");
    CHECK(scr::resolutionTokenFromDimensions(3840, 2160) == "4k");
    CHECK(scr::resolutionTokenFromDimensions(5120, 2880) == "native");

    scr::DisplayProbeInfo d{3840, 2160, 14386, 0, true, false, 0, 8};
    CHECK(scr::formatAutoDisplaySummary(d).find("HDR ready") != std::string::npos);
    d.hdrActive = true;
    d.refreshHz = 144;
    CHECK(scr::formatAutoDisplaySummary(d).find("HDR10") != std::string::npos);
    d.hdrActive = false;
    d.hdrCapable = false;
    CHECK(scr::formatAutoDisplaySummary(d).find("SDR") != std::string::npos);

    // Clamp & flat StreamQuickSettings helpers.
    scr::StreamQuickSettings qs{};
    CHECK(qs.isAllAuto());
    qs.resolution = "invalid";
    qs.maxWidth = 1920;
    qs.maxHeight = 1080;
    qs.maxFps = 999;
    qs.maxBitrateKbps = 999999;
    qs.hdr = "bad";
    qs.pacingMode = "bad";
    qs.codec = "bad";
    qs.chroma = "bad";
    qs.audioChannels = 5;
    qs.soundStrategy = "bad";
    qs.displayStrategy = "bad";
    qs.sessionMode = "bad";
    qs.clampInPlace();
    CHECK(qs.resolution == "1080p");
    CHECK(qs.maxFps == 240);
    CHECK(qs.maxBitrateKbps == 250000);
    CHECK(qs.effectiveWidth(2560) == 1920);
    CHECK(qs.effectiveHeight(1440) == 1080);
    CHECK(qs.effectiveFps(60) == 240);
    CHECK(qs.effectiveHdr(true, true));
    CHECK(qs.effectiveAudioChannels(6, 8) == 6);

    // Sparse overrides sanitize, strip redundant auto, merge, and cascade.
    scr::StreamSettingsOverrides g{};
    g.resolution = "auto";
    g.refreshRateHz = 0;
    g.hdr = "auto";
    g.maxBitrateKbps = 0;
    g.pacingMode = "auto";
    g.codec = "auto";
    g.chroma = "auto";
    g.audioChannels = 0;
    g.soundStrategy = "auto";
    g.displayStrategy = "auto";
    g.sessionMode = "auto";
    CHECK(g.overrideCount() == 11);
    g.stripRedundantAutoInPlace();
    CHECK(g.isEmpty());

    scr::StreamSettingsOverrides pc{};
    pc.resolution = "1440p";
    pc.codec = "pyrowave";
    pc.chroma = "444";
    pc.hdr = "hdr10";
    pc.audioChannels = 8;
    pc.displayStrategy = "virtual";
    scr::StreamSettingsOverrides game{};
    game.refreshRateHz = 120;
    game.pacingMode = "smooth";
    scr::StreamSettingsOverrides live{};
    live.maxBitrateKbps = 80000;

    scr::HostStreamCapabilities caps{};
    caps.supportsChroma444 = true;
    caps.virtualDisplayMaxWidth = 2560;
    caps.virtualDisplayMaxHeight = 1440;
    caps.virtualDisplayMaxRefreshHz = 90;
    const auto r1 = scr::resolveStreamSettings(g, pc, game, live, d, caps);
    CHECK(r1.effectiveFps == 90);
    CHECK(r1.effectiveChroma == "444");
    CHECK(r1.effectiveAudioChannels == 8);
    CHECK(r1.toQuickSettings().maxWidth == 2560);

    // Live apply path classification: None, FastPath1, FastPath2, FastPath3.
    CHECK(scr::classifyLiveSettingsChange(r1, r1) == scr::LiveApplyPath::None);
    auto rFp1 = r1;
    rFp1.maxBitrateKbps = 50000;
    CHECK(scr::classifyLiveSettingsChange(r1, rFp1) == scr::LiveApplyPath::FastPath1);
    auto rFp2 = r1;
    rFp2.effectiveFps = 60;
    CHECK(scr::classifyLiveSettingsChange(r1, rFp2) == scr::LiveApplyPath::FastPath2);
    auto rFp3 = r1;
    rFp3.codec = "av1";
    CHECK(scr::classifyLiveSettingsChange(r1, rFp3) == scr::LiveApplyPath::FastPath3);
}

TEST_CASE("GameLibraryFilter & ScreenTelemetry: cover sorting, chips, and telemetry mailbox",
          "[core][library][telemetry]") {
    for (int i = 0; i < 4; ++i) {
        const auto m = static_cast<lib::LibrarySortMode>(i);
        CHECK(lib::parseLibrarySortMode(lib::librarySortModeName(m)) == m);
    }

    lib::LibraryAppEntry desk{};
    desk.id = "desktop";
    desk.name = "Desktop";
    desk.kind = "desktop";
    desk.source = "system";

    lib::LibraryAppEntry bp{};
    bp.id = "steamBigPicture";
    bp.name = "Big Picture";
    bp.kind = "steamBigPicture";
    bp.category = "launcher";
    bp.source = "steam";
    bp.running = true;

    lib::LibraryAppEntry g1{};
    g1.id = "steam:1";
    g1.name = "Alpha";
    g1.sortTitle = "Alpha";
    g1.source = "steam";
    g1.favorite = true;
    g1.hasCustomSettings = true;
    g1.lastPlayedEpochSec = 200;
    g1.playtimeMinutes = 10;
    g1.genres = {"RPG"};

    lib::LibraryAppEntry g2{};
    g2.id = "gog:2";
    g2.name = "Beta";
    g2.source = "gog";
    g2.lastPlayedEpochSec = 100;
    g2.playtimeMinutes = 500;

    lib::LibraryAppEntry hidden{};
    hidden.id = "steam:3";
    hidden.name = "Secret";
    hidden.source = "steam";
    hidden.hidden = true;

    const std::vector<lib::LibraryAppEntry> all{bp, desk, g2, g1, hidden};
    const auto viewDef = lib::filterAndSortLibrary(all, "", "all", lib::LibrarySortMode::Default);
    REQUIRE(viewDef.pinnedTop.size() == 2U);
    CHECK(viewDef.pinnedTop[0].id == "desktop");
    REQUIRE(viewDef.posters.size() == 2U);
    CHECK(viewDef.posters[0].id == "steam:1");

    const auto viewMost =
        lib::filterAndSortLibrary(all, "", "installed", lib::LibrarySortMode::MostPlayed);
    REQUIRE(viewMost.posters.size() == 2U);
    CHECK(viewMost.posters[0].id == "gog:2");

    const auto viewRecent =
        lib::filterAndSortLibrary(all, "rpg", "favorites", lib::LibrarySortMode::RecentlyPlayed);
    REQUIRE(viewRecent.posters.size() == 1U);
    CHECK(viewRecent.posters[0].id == "steam:1");

    const auto viewCustom =
        lib::filterAndSortLibrary(all, "steam", "custom_settings", lib::LibrarySortMode::Name);
    CHECK(viewCustom.posters.size() == 1U);

    const auto chips = lib::collectAvailableSourceChips(all);
    CHECK(chips == std::vector<std::string>{"gog", "steam"});
    CHECK(lib::deterministicFallbackAccentIndex("steam:1") >= 0);

    // ScreenTelemetry enum names/parses + hostQueueUs + mailbox round-trip.
    for (int i = 0; i <= 4; ++i) {
        const auto c = static_cast<scr::ScreenCodec>(i);
        CHECK(scr::parseScreenCodec(scr::screenCodecName(c)) == c);
        const auto d = static_cast<scr::HostDisplayStrategy>(i);
        CHECK(scr::parseHostDisplayStrategy(scr::hostDisplayStrategyName(d)) == d);
    }
    for (int i = 0; i <= 2; ++i) {
        const auto h = static_cast<scr::ScreenHdrProfile>(i);
        CHECK(scr::parseScreenHdrProfile(scr::screenHdrProfileName(h)) == h);
    }
    for (int i = 0; i <= 3; ++i) {
        const auto s = static_cast<scr::HostSoundStrategy>(i);
        CHECK(scr::parseHostSoundStrategy(scr::hostSoundStrategyName(s)) == s);
    }
    CHECK(scr::computeHostQueueUs(5000U, 0U, 0U) == 0U);
    CHECK(scr::computeHostQueueUs(5000U, 3000U, 3000U) == 0U);
    CHECK(scr::computeHostQueueUs(5000U, 1000U, 1500U) == 2500U);

    scr::ScreenTelemetryMailbox box;
    scr::ScreenTelemetryPod pod{};
    pod.networkRttUs = 4500U;
    pod.jitterUs = 1200U;
    pod.bitrateBps = 25'000'000ULL;
    pod.lossPerMillionRaw = 5000;
    pod.codec = scr::ScreenCodec::Av1;
    pod.hdr = scr::ScreenHdrProfile::Hdr10;
    pod.displayMode = scr::HostDisplayStrategy::VirtualCapture;
    pod.strategyActive = scr::HostDisplayStrategy::VirtualDriverEncode;
    pod.soundStrategyActive = scr::HostSoundStrategy::VirtualSink;
    pod.setEncoderName("nvenc_av1");
    box.publish(pod);

    const auto snap = box.read();
    CHECK(snap.rttMs() == 4.5);
    CHECK(snap.jitterMs() == 1.2);
    CHECK(snap.lossPct() == 0.5);
    CHECK(snap.bitrateKbps() == 25000.0);
    CHECK(snap.codecName() == "av1");
    CHECK(snap.hdrName() == "hdr10");
    CHECK(snap.displayModeName() == "virtual_capture");
    CHECK(snap.strategyActiveName() == "virtual_driver_encode");
    CHECK(snap.soundStrategyActiveName() == "virtual_sink");
    CHECK(snap.encoderBackend == "nvenc_av1");
    box.reset();
    CHECK(box.read().codec == scr::ScreenCodec::Unknown);
}

// ── MoonlightControl: HID VK table, input encoders, and host event decoders ──

TEST_CASE("MoonlightControl: HID keyboard table, pointer/touch/pen/recovery encoders, and "
          "server event decoder",
          "[core][moonlight][control]") {
    // Letters A..Z, digits 1..9 & 0, F1..F12.
    CHECK(ml::usbHidToWin32Vk(0x04U) == 0x8041U);
    CHECK(ml::usbHidToWin32Vk(0x1DU) == 0x805AU);
    CHECK(ml::usbHidToWin32Vk(0x1EU) == 0x8031U);
    CHECK(ml::usbHidToWin32Vk(0x26U) == 0x8039U);
    CHECK(ml::usbHidToWin32Vk(0x27U) == 0x8030U);
    CHECK(ml::usbHidToWin32Vk(0x3AU) == 0x8070U);
    CHECK(ml::usbHidToWin32Vk(0x45U) == 0x807BU);

    // Every mapped special/punctuation/navigation/modifier HID usage resolves non-zero.
    constexpr std::uint16_t kSpecials[] = {
        0x28U, 0x29U, 0x2AU, 0x2BU, 0x2CU, 0x2DU, 0x2EU, 0x2FU, 0x30U, 0x31U, 0x33U, 0x34U, 0x35U,
        0x36U, 0x37U, 0x38U, 0x39U, 0x46U, 0x47U, 0x48U, 0x49U, 0x4AU, 0x4BU, 0x4CU, 0x4DU, 0x4EU,
        0x4FU, 0x50U, 0x51U, 0x52U, 0x53U, 0xE0U, 0xE1U, 0xE2U, 0xE3U, 0xE4U, 0xE5U, 0xE6U, 0xE7U};
    for (const std::uint16_t hid : kSpecials) { CHECK(ml::usbHidToWin32Vk(hid) != 0U); }
    CHECK(ml::usbHidToWin32Vk(0x00U) == 0U);
    CHECK(ml::usbHidToWin32Vk(0x99U) == 0U);

    // Convenience vector & buffer encoders.
    CHECK(ml::encodeControllerMotion(0U, ml::kMotionGyro, 1.0F, -2.0F, 3.0F).size() ==
          ml::kControllerMotionBytes);
    CHECK(ml::encodeControllerBattery(1U, ml::kBatteryStateCharging, 85U).size() ==
          ml::kControllerBatteryBytes);
    CHECK(ml::encodeMouseMoveRel(12, -8).size() == ml::kMouseMoveRelBytes);

    std::array<std::uint8_t, ml::kMaxControlPlaintextBytes> buf{};
    CHECK(ml::encodeMouseMoveAbs(500, 300, 1920, 1080, buf.data()) == ml::kMouseMoveAbsBytes);
    CHECK(ml::encodeMouseButton(true, ml::kMouseBtnLeft, buf.data()) == ml::kMouseButtonBytes);
    CHECK(ml::encodeMouseButton(false, ml::kMouseBtnRight, buf.data()) == ml::kMouseButtonBytes);
    CHECK(ml::encodeMouseScrollV(120, buf.data()) == ml::kMouseScrollVBytes);
    CHECK(ml::encodeMouseScrollH(-120, buf.data()) == ml::kMouseScrollHBytes);
    CHECK(ml::encodeKeyboardEvent(true, 0x8041U, ml::kModShift, 0U, buf.data()) ==
          ml::kKeyboardEventBytes);
    CHECK(ml::encodeKeyboardEvent(false, 0x8041U, 0U, 0U, buf.data()) == ml::kKeyboardEventBytes);

    const std::string hi = "Hi";
    CHECK(ml::encodeUtf8Text(reinterpret_cast<const std::uint8_t*>(hi.data()), hi.size(),
                             buf.data()) == 12U + hi.size());
    CHECK(ml::encodeUtf8Text(nullptr, 2U, buf.data()) == 0U);
    CHECK(ml::encodeUtf8Text(reinterpret_cast<const std::uint8_t*>(hi.data()), 0U, buf.data()) ==
          0U);
    CHECK(ml::encodeUtf8Text(reinterpret_cast<const std::uint8_t*>(hi.data()),
                             ml::kUtf8TextMaxBytes + 1U, buf.data()) == 0U);

    ml::TouchInputEvent tev{};
    tev.eventType = ml::kTouchEventDown;
    tev.pointerId = 7U;
    tev.x = 0.5F;
    tev.y = 0.25F;
    CHECK(ml::encodeTouchInput(tev, buf.data()) == ml::kTouchEventBytes);

    ml::PenInputEvent pev{};
    pev.eventType = ml::kTouchEventMove;
    pev.pressureOrDistance = 0.8F;
    pev.tilt = 30U;
    CHECK(ml::encodePenInput(pev, buf.data()) == ml::kPenEventBytes);

    CHECK(ml::encodeInvalidateRefFrames(10ULL, 20ULL, buf.data()) == ml::kInvalidateRefFramesBytes);
    CHECK(ml::encodeRequestIdrFrame(buf.data()) == ml::kRequestIdrFrameBytes);
    ml::FrameFecStatus fec{};
    fec.frameIndex = 42U;
    CHECK(ml::encodeFrameFecStatus(fec, buf.data()) == ml::kFrameFecStatusBytes);

    // Server events: AdaptiveTriggers (25B, 23B, short), PlayerLeds, HdrMode (+ metadata).
    auto makeCtrl = [](std::uint16_t type, std::vector<std::uint8_t> body) {
        std::vector<std::uint8_t> pkt(4U + body.size(), 0U);
        dish::bits::storeLe16(pkt.data(), type);
        dish::bits::storeLe16(pkt.data() + 2U, static_cast<std::uint16_t>(body.size()));
        if (!body.empty()) { std::memcpy(pkt.data() + 4U, body.data(), body.size()); }
        return pkt;
    };

    std::vector<std::uint8_t> at25(25U, 0x33U);
    dish::bits::storeLe16(at25.data(), 2U);
    at25[2U] = 0x03U;
    const auto evAt25 =
        ml::decodeServerEvent(makeCtrl(ml::kCtrlAdaptiveTriggers, at25).data(), 4U + at25.size());
    REQUIRE(evAt25.has_value());
    CHECK(evAt25->type == ml::ServerEventType::AdaptiveTriggers);
    CHECK(evAt25->adaptiveTriggers.controllerNumber == 2U);
    CHECK(evAt25->adaptiveTriggers.left[10U] == 0x33U);

    std::vector<std::uint8_t> at23(23U, 0x44U);
    dish::bits::storeLe16(at23.data(), 1U);
    at23[2U] = 0x01U;
    const auto evAt23 =
        ml::decodeServerEvent(makeCtrl(ml::kCtrlAdaptiveTriggers, at23).data(), 4U + at23.size());
    REQUIRE(evAt23.has_value());
    CHECK(evAt23->type == ml::ServerEventType::AdaptiveTriggers);
    CHECK(evAt23->adaptiveTriggers.left[10U] == 0U);

    const auto evAtShort =
        ml::decodeServerEvent(makeCtrl(ml::kCtrlAdaptiveTriggers, {0, 0}).data(), 6U);
    REQUIRE(evAtShort.has_value());
    CHECK(evAtShort->type == ml::ServerEventType::Unknown);

    const auto ledsPkt = makeCtrl(ml::kCtrlPlayerLeds, {0x01U, 0x00U, 0x0FU});
    const auto evLeds = ml::decodeServerEvent(ledsPkt.data(), ledsPkt.size());
    REQUIRE(evLeds.has_value());
    CHECK(evLeds->type == ml::ServerEventType::PlayerLeds);
    CHECK(evLeds->playerLeds.ledMask == 0x0FU);

    std::vector<std::uint8_t> hdr25(25U, 0U);
    hdr25[0U] = 1U;
    dish::bits::storeLe16(hdr25.data() + 17U, 1000U); // maxDisplayLuminance
    const auto hdrPkt = makeCtrl(ml::kCtrlHdrMode, hdr25);
    const auto evHdr = ml::decodeServerEvent(hdrPkt.data(), hdrPkt.size());
    REQUIRE(evHdr.has_value());
    CHECK(evHdr->type == ml::ServerEventType::HdrMode);
    CHECK(evHdr->hdrMode.enabled);
    CHECK(evHdr->hdrMode.hasMetadata);
    CHECK(evHdr->hdrMode.metadata.maxDisplayLuminance == 1000U);

    const auto hdrOffPkt = makeCtrl(ml::kCtrlHdrMode, {0U});
    const auto evHdrOff = ml::decodeServerEvent(hdrOffPkt.data(), hdrOffPkt.size());
    REQUIRE(evHdrOff.has_value());
    CHECK(evHdrOff->type == ml::ServerEventType::HdrMode);
    CHECK_FALSE(evHdrOff->hdrMode.enabled);
    CHECK_FALSE(evHdrOff->hdrMode.hasMetadata);
}

// ── ScreenDecisions: full state/action/pill/HUD/pipeline coverage ───────────

TEST_CASE("ScreenDecisions: covers all card link/ending/grant states, user acts, pill, HUD, "
          "and host pipeline branches",
          "[core][screen-decisions]") {
    CHECK(scr::parsePlaceKind("self") == scr::PlaceKind::Self);
    CHECK(scr::parsePlaceKind("other") == scr::PlaceKind::Other);
    CHECK(scr::parsePlaceKind("cast") == scr::PlaceKind::Cast);
    CHECK(scr::parsePlaceKind("unknown") == scr::PlaceKind::None);
    CHECK(scr::parseAudioRoute("picture") == scr::AudioRoute::Picture);
    CHECK(scr::parseAudioRoute("device") == scr::AudioRoute::Device);
    CHECK(scr::parseAudioRoute("none") == scr::AudioRoute::None);
    CHECK(scr::parseAudioRoute("?") == scr::AudioRoute::Unknown);
    CHECK(scr::parseEndedWhat("picture") == scr::EndedWhat::Picture);
    CHECK(scr::parseEndedWhat("sound") == scr::EndedWhat::Sound);
    CHECK(scr::parseEndedWhat("?") == scr::EndedWhat::Unknown);
    CHECK(scr::parseSentBy("self") == scr::SentBy::Self);
    CHECK(scr::parseSentBy("other") == scr::SentBy::Other);
    CHECK(scr::parseAppRunState("starting") == scr::AppRunState::Starting);
    CHECK(scr::parseAppRunState("running") == scr::AppRunState::Running);
    CHECK(scr::parseAppRunState("?") == scr::AppRunState::None);

    scr::ScreenGrantInput grant{};
    grant.granted = true;
    scr::ScreenStateInput st{};

    // Unreachable PcLinkStatus variants + Faltering + Connecting/NotConnected.
    for (const auto link : {scr::PcLinkStatus::Faltering, scr::PcLinkStatus::NotConnected,
                            scr::PcLinkStatus::Connecting, scr::PcLinkStatus::PcBusy,
                            scr::PcLinkStatus::ConnectionLost, scr::PcLinkStatus::Offline,
                            scr::PcLinkStatus::NotPaired, scr::PcLinkStatus::NeedsPairing,
                            scr::PcLinkStatus::IdentityChanged, scr::PcLinkStatus::UpdateSatellite,
                            scr::PcLinkStatus::UpdateDish}) {
        const auto d0 = scr::derivePlayCard(link, grant, st, /*pendingTilePress=*/false);
        const auto d1 = scr::derivePlayCard(link, grant, st, /*pendingTilePress=*/true);
        CHECK(d0.status != scr::CardStatus::ShowingHere);
        CHECK(d1.status != scr::CardStatus::ShowingHere);
    }

    // Grant denials (pre-v6 desktop & TV, unsupported, disabledByHost, generic deny).
    scr::ScreenGrantInput noProto{};
    noProto.protocolSpeaksScreen = false;
    CHECK(scr::derivePlayCard(scr::PcLinkStatus::Connected, noProto, st, false, true).fix ==
          scr::CardFix::HowToUpdate);
    scr::ScreenGrantInput noSup{};
    noSup.hostScreenSupported = false;
    CHECK(scr::derivePlayCard(scr::PcLinkStatus::Connected, noSup, st, false).status ==
          scr::CardStatus::ScreenNotSupported);
    scr::ScreenGrantInput offPc{};
    offPc.grantAsked = true;
    offPc.denyReason = "disabledByHost";
    CHECK(scr::derivePlayCard(scr::PcLinkStatus::Connected, offPc, st, false).status ==
          scr::CardStatus::ScreenOffOnPc);
    scr::ScreenGrantInput denied{};
    denied.grantAsked = true;
    denied.denyReason = "backendUnavailable";
    CHECK(scr::derivePlayCard(scr::PcLinkStatus::Connected, denied, st, false).status ==
          scr::CardStatus::ScreenNotAvailable);

    // Picture here with sound off / other device, picture on Cast/Other, sound-only here.
    st.holdsViewer = true;
    st.videoOn = scr::PlaceKind::Self;
    st.audioRoute = scr::AudioRoute::None;
    CHECK(scr::derivePlayCard(scr::PcLinkStatus::Connected, grant, st, false).soundOff);
    st.audioRoute = scr::AudioRoute::Device;
    st.audioOn = scr::PlaceKind::Other;
    CHECK(scr::derivePlayCard(scr::PcLinkStatus::Connected, grant, st, false).showSoundHere);

    st.videoOn = scr::PlaceKind::Cast;
    st.castTargetName = "Living Room TV";
    CHECK(scr::derivePlayCard(scr::PcLinkStatus::Connected, grant, st, false).status ==
          scr::CardStatus::OnCastTarget);
    st.videoOn = scr::PlaceKind::Other;
    CHECK(scr::derivePlayCard(scr::PcLinkStatus::Connected, grant, st, false).status ==
          scr::CardStatus::OnAnotherDevice);
    st.videoOn = scr::PlaceKind::None;
    st.audioOn = scr::PlaceKind::Self;
    st.audioRoute = scr::AudioRoute::Device;
    CHECK(scr::derivePlayCard(scr::PcLinkStatus::Connected, grant, st, false).soundHereOn);

    // All picture EndReason mappings + soundEndingNoticeFor.
    for (const auto r :
         {scr::EndReason::LaunchFailed, scr::EndReason::CaptureFailed,
          scr::EndReason::EncoderFailed, scr::EndReason::ViewerFailed,
          scr::EndReason::CastTargetGone, scr::EndReason::ViewerLost, scr::EndReason::SessionClosed,
          scr::EndReason::AppExited, scr::EndReason::Closed, scr::EndReason::AdminStopped,
          scr::EndReason::Stopped, scr::EndReason::DisabledByHost, scr::EndReason::TakenOver,
          scr::EndReason::Shutdown, scr::EndReason::Restarted, scr::EndReason::None}) {
        scr::ScreenStateInput ended{};
        ended.hasEnded = true;
        ended.endedWhat = scr::EndedWhat::Picture;
        ended.endedReason = r;
        (void)scr::derivePlayCard(scr::PcLinkStatus::Connected, grant, ended, false);
        ended.localPictureEnding = r;
        (void)scr::derivePlayCard(scr::PcLinkStatus::Connected, grant, ended, false);
        (void)scr::soundEndingNoticeFor(scr::EndedWhat::Sound, r, false);
    }
    CHECK(scr::soundEndingNoticeFor(scr::EndedWhat::Sound, scr::EndReason::TakenOver, true) ==
          scr::SoundEndingNotice::None);
    CHECK(scr::soundEndingNoticeFor(scr::EndedWhat::Picture, scr::EndReason::TakenOver, false) ==
          scr::SoundEndingNotice::None);

    // All UserAct sparse writes.
    scr::ScreenWriteContext ctx{};
    ctx.activeStreamId = 77U;
    ctx.videoOn = scr::PlaceKind::Self;
    ctx.audioOn = scr::PlaceKind::Self;
    ctx.audioRoute = scr::AudioRoute::Device;
    for (const auto act :
         {scr::UserAct::PlayAppTile, scr::UserAct::ShowHere, scr::UserAct::ShowOnCast,
          scr::UserAct::StopPicture, scr::UserAct::LeavePlaySurface, scr::UserAct::SoundHereOn,
          scr::UserAct::SoundHereOff, scr::UserAct::SoundWithScreen, scr::UserAct::SoundOff,
          scr::UserAct::SystemStoppedSound, scr::UserAct::AnotherPcTookMedia,
          scr::UserAct::ReconcileOrphanedSelf}) {
        (void)scr::writeForUserAct(act, ctx, "cast:1");
    }
    scr::ScreenWriteContext idleCtx{};
    idleCtx.audioRoute = scr::AudioRoute::None;
    CHECK(scr::writeForUserAct(scr::UserAct::PlayAppTile, idleCtx, "steam:1").audio == "picture");
    CHECK(scr::writeForUserAct(scr::UserAct::ShowHere, idleCtx).app == "desktop");

    // PlayPill priority cascade & idle overlay/cursor rules.
    scr::PlayPillInput pill{};
    pill.hasFirstFrame = false;
    CHECK(scr::derivePlayPill(pill).status == scr::PlayPillStatus::Starting);
    pill.hasFirstFrame = true;
    pill.viewerStalled = true;
    CHECK(scr::derivePlayPill(pill).status == scr::PlayPillStatus::StoppedResponding);
    pill.viewerStalled = false;
    pill.cannotCapture = true;
    CHECK(scr::derivePlayPill(pill).status == scr::PlayPillStatus::ScreenNotAvailable);
    pill.cannotCapture = false;
    pill.closingApp = true;
    CHECK(scr::derivePlayPill(pill).status == scr::PlayPillStatus::Closing);
    pill.closingApp = false;
    pill.stillRunningTransient = true;
    CHECK(scr::derivePlayPill(pill).status == scr::PlayPillStatus::StillRunning);
    pill.stillRunningTransient = false;
    pill.soundFailedTransient = true;
    CHECK(scr::derivePlayPill(pill).status == scr::PlayPillStatus::CouldNotPlaySound);
    pill.soundFailedTransient = false;
    pill.soundOffTransient = true;
    CHECK(scr::derivePlayPill(pill).status == scr::PlayPillStatus::SoundOff);
    pill.soundOffTransient = false;
    pill.lastActivityMs = 1000;
    pill.nowMs = 10000;
    CHECK(scr::derivePlayPill(pill).hideCursorInFullscreen);
    pill.overlayOpen = true;
    pill.hovered = true;
    CHECK(scr::derivePlayPill(pill).visible);

    // PlayPillMenu, PlayEscape, TelemetryHud, ScreenSection, AutoBind, PictureFigures,
    // HostPipeline.
    CHECK(scr::derivePlayPillMenu(scr::AudioRoute::None, scr::PlaceKind::None, false, true, "g1",
                                  "game")
              .soundAction == scr::PillSoundAction::SoundNotSupported);
    CHECK(scr::derivePlayPillMenu(scr::AudioRoute::Picture, scr::PlaceKind::Self, true, false,
                                  "desktop", "desktop")
              .soundAction == scr::PillSoundAction::Mute);
    CHECK(scr::derivePlayPillMenu(scr::AudioRoute::None, scr::PlaceKind::None, true, false, "g1",
                                  "game", true)
              .soundAction == scr::PillSoundAction::Unmute);
    CHECK(scr::derivePlayPillMenu(scr::AudioRoute::None, scr::PlaceKind::None, true, false, "g1",
                                  "game", false)
              .soundAction == scr::PillSoundAction::SoundWithScreen);
    CHECK(scr::derivePlayPillMenu(scr::AudioRoute::Device, scr::PlaceKind::Other, true, false, "g1",
                                  "game")
              .soundAction == scr::PillSoundAction::SoundHere);

    CHECK(scr::resolvePlayEscape(true, true, true) == scr::PlayEscapeAction::CloseDialog);
    CHECK(scr::resolvePlayEscape(false, true, true) == scr::PlayEscapeAction::DismissOverlay);
    CHECK(scr::resolvePlayEscape(false, false, true) == scr::PlayEscapeAction::ExitFullScreen);
    CHECK(scr::resolvePlayEscape(false, false, false) == scr::PlayEscapeAction::SummonOverlay);

    scr::TelemetryHudInput hud{};
    hud.width = 1920;
    hud.height = 1080;
    hud.fps = 120;
    hud.codec = "hevc";
    hud.captureStrategy = "virtual_driver_encode";
    hud.latencyUs = 14000U;
    hud.roundTripUs = 3000U;
    hud.decodeUs = 2000U;
    hud.bitsPerSecond = 25'000'000U;
    hud.hasLossSample = true;
    hud.lossPercent = 0.5;
    hud.audio = scr::TelemetryAudioState::On;
    CHECK(scr::formatTelemetryHud(hud).codecStrategy == "HEVC \xC2\xB7 Virtual");
    hud.width = 0;
    hud.codec = "av1";
    hud.captureStrategy = "physical_mirror";
    hud.audio = scr::TelemetryAudioState::Off;
    CHECK(scr::formatTelemetryHud(hud).codecStrategy == "AV1 \xC2\xB7 Mirror");
    hud.codec = "h264";
    hud.captureStrategy = "custom";
    hud.audio = scr::TelemetryAudioState::Elsewhere;
    CHECK(scr::formatTelemetryHud(hud).codecStrategy == "H.264 \xC2\xB7 custom");
    hud.codec = "pyrowave";
    hud.audio = scr::TelemetryAudioState::NoSound;
    CHECK_FALSE(scr::formatTelemetryHud(hud).bitrateLossAudio.empty());

    CHECK(scr::deriveScreenSection(scr::PcLinkStatus::NotConnected, grant, true, true,
                                   scr::CardStatus::Ready)
              .showPendingStart);
    CHECK(scr::deriveScreenSection(scr::PcLinkStatus::Connected, noProto, false, false,
                                   scr::CardStatus::Ready)
              .state == scr::ScreenSectionState::NeedsSatelliteForScreen);
    CHECK(scr::deriveScreenSection(scr::PcLinkStatus::Connected, noSup, false, false,
                                   scr::CardStatus::Ready)
              .state == scr::ScreenSectionState::ScreenNotSupported);
    CHECK(scr::deriveScreenSection(scr::PcLinkStatus::Connected, offPc, false, false,
                                   scr::CardStatus::Ready)
              .state == scr::ScreenSectionState::ScreenOffOnPc);
    CHECK(scr::deriveScreenSection(scr::PcLinkStatus::Connected, denied, false, false,
                                   scr::CardStatus::Ready)
              .state == scr::ScreenSectionState::ScreenNotAvailable);
    scr::ScreenGrantInput unasked{};
    CHECK(scr::deriveScreenSection(scr::PcLinkStatus::Connected, unasked, false, false,
                                   scr::CardStatus::Ready)
              .state == scr::ScreenSectionState::NotAvailable);
    CHECK(scr::deriveScreenSection(scr::PcLinkStatus::Connected, grant, false, false,
                                   scr::CardStatus::ShowingHere)
              .showStatusUnderAllowed);

    CHECK(scr::selectAutoBindSlots({{"pad:1", true, true, false, false},
                                    {"pad:2", true, true, true, false},
                                    {"", true, true, false, false}}) ==
          std::vector<std::string>{"pad:1"});
    CHECK(scr::formatPictureFigures(0, 0, 60, 10000U).empty());
    CHECK_FALSE(scr::formatPictureFigures(1920, 1080, 60, 14000U).empty());

    scr::HostPipelineInput hp{};
    hp.hasHostMetadata = true;
    hp.capsDisplayStrategyConfigured = "physical_mirror";
    hp.capsHdrMode = "auto";
    hp.capsHdr10Supported = true;
    hp.capsSoundStrategyConfigured = "loopback_shared";
    const auto hpd = scr::deriveHostPipeline(hp);
    CHECK(hpd.visible);
    CHECK(scr::formatHostPipelineSummary(hpd).find("Physical monitor") != std::string::npos);
    hp.streamDisplayMode = "virtual_driver_encode";
    hp.streamHdr = "sdr";
    hp.streamSoundStrategy = "virtual_sink";
    CHECK(scr::formatHostPipelineSummary(scr::deriveHostPipeline(hp)).find("Virtual sound") !=
          std::string::npos);
    CHECK(scr::formatHostPipelineSummary(scr::HostPipelineDecision{}).empty());
}

// ── StreamQuickSettings MC/DC & Sparse Override Hygiene ─────────────────────

TEST_CASE("StreamQuickSettings: MC/DC on isAllAuto/isEmpty, resolution helpers, and merge/sanitize",
          "[core][stream-settings][mcdc]") {
    // Flip every field of StreamQuickSettings individually to satisfy MC/DC on isAllAuto().
    scr::StreamQuickSettings base{};
    REQUIRE(base.isAllAuto());
    auto flip = [&](auto mutator) {
        auto s = base;
        mutator(s);
        CHECK_FALSE(s.isAllAuto());
    };
    flip([](auto& s) { s.resolution = "1080p"; });
    flip([](auto& s) { s.maxWidth = 1920; });
    flip([](auto& s) { s.maxHeight = 1080; });
    flip([](auto& s) { s.maxFps = 60; });
    flip([](auto& s) { s.maxBitrateKbps = 20000; });
    flip([](auto& s) { s.hdr = "on"; });
    flip([](auto& s) { s.pacingMode = "smooth"; });
    flip([](auto& s) { s.codec = "hevc"; });
    flip([](auto& s) { s.chroma = "444"; });
    flip([](auto& s) { s.audioChannels = 6; });
    flip([](auto& s) { s.soundStrategy = "virtual_sink"; });
    flip([](auto& s) { s.displayStrategy = "virtual"; });
    flip([](auto& s) { s.sessionMode = "desktop"; });

    for (const char* res : {"720p", "1080p", "1440p", "4k", "auto"}) {
        scr::StreamQuickSettings q{};
        q.resolution = res;
        CHECK(q.effectiveWidth(1600) >= 640);
        CHECK(q.effectiveHeight(900) >= 360);
    }
    scr::StreamQuickSettings hdrQ{};
    hdrQ.hdr = "off";
    CHECK_FALSE(hdrQ.effectiveHdr(true, true));
    hdrQ.hdr = "on";
    CHECK(hdrQ.effectiveHdr(false, true));
    CHECK_FALSE(hdrQ.effectiveHdr(true, false));

    // Flip every field of StreamSettingsOverrides individually (isEmpty, overrideCount, sanitize,
    // mergeFrom, fromQuickSettings).
    scr::StreamSettingsOverrides bad{};
    bad.resolution = "bogus";
    bad.refreshRateHz = -5;
    bad.hdr = "bogus";
    bad.maxBitrateKbps = -1;
    bad.pacingMode = "bogus";
    bad.codec = "bogus";
    bad.chroma = "bogus";
    bad.audioChannels = 3;
    bad.soundStrategy = "bogus";
    bad.displayStrategy = "bogus";
    bad.sessionMode = "bogus";
    bad.sanitizeInPlace();
    CHECK(bad.isEmpty());

    scr::StreamSettingsOverrides delta{};
    delta.resolution = "4k";
    delta.refreshRateHz = 120;
    delta.hdr = "hdr10";
    delta.maxBitrateKbps = 100000;
    delta.pacingMode = "balanced";
    delta.codec = "av1";
    delta.chroma = "444";
    delta.audioChannels = 8;
    delta.soundStrategy = "virtual_sink";
    delta.displayStrategy = "virtual";
    delta.sessionMode = "game";
    bad.mergeFrom(delta);
    CHECK(bad.overrideCount() == 11);
    CHECK_FALSE(bad.isEmpty());

    scr::StreamQuickSettings nonAuto{};
    nonAuto.resolution = "4k";
    nonAuto.maxFps = 120;
    nonAuto.hdr = "hdr10";
    nonAuto.maxBitrateKbps = 50000;
    nonAuto.pacingMode = "smooth";
    nonAuto.codec = "hevc";
    nonAuto.chroma = "444";
    nonAuto.audioChannels = 6;
    nonAuto.soundStrategy = "virtual_sink";
    nonAuto.displayStrategy = "virtual";
    nonAuto.sessionMode = "desktop";
    CHECK(scr::StreamSettingsOverrides::fromQuickSettings(nonAuto).overrideCount() == 11);
}

// ── SlotIdentity, CaptureMode, UpdateMachine, UsbPathMachine helpers ────────

TEST_CASE("SlotIdentity, CaptureMode, UpdateMachine, and UsbPathMachine: pure helper contracts",
          "[core][reducer][helpers]") {
    using red::SlotIdentityEntry;
    CHECK(red::resolveLiveSlotId("", {}).empty());

    const std::string dir1Id = red::directSlotId({0x054C, 0x0CE6, red::kNoReceiverSlot, 1});
    const std::string dir2Id = red::directSlotId({0x054C, 0x0CE6, red::kNoReceiverSlot, 2});
    const std::string rxId = red::directSlotId({0x054C, 0x0CE6, 0, 1});
    SlotIdentityEntry stdPad{"sdl:1", 0x054C, 0x0CE6, false, false, true, 1, "pc1", false};
    SlotIdentityEntry dirPad{dir1Id, 0x054C, 0x0CE6, true, false, true, 1, "pc1", false};
    SlotIdentityEntry dirOther{dir2Id, 0x054C, 0x0CE6, true, false, true, 2, "pc2", false};
    SlotIdentityEntry unbindable{"sdl:9", 0x054C, 0x0CE6, false, false, false, 9, "", false};

    CHECK(red::resolveLiveSlotId("sdl:9", {unbindable}, std::nullopt, true, false).empty());
    CHECK(red::resolveLiveSlotId("sdl:1", {stdPad, dirOther, dirPad}, std::nullopt, true, true) ==
          dir1Id);
    CHECK(red::resolveLiveSlotId("sdl:1", {stdPad}, std::nullopt, true, true) == "sdl:1");
    CHECK(red::resolveLiveSlotId(rxId, {stdPad}).empty()); // receiver slot never migrates
    CHECK(red::resolveLiveSlotId(dir1Id, {stdPad}, stdPad) == "sdl:1");
    CHECK(red::resolveLiveSlotId(dir1Id, {stdPad}) == "sdl:1");
    // Prior-tick slots are never hijacked.
    SlotIdentityEntry priorStd = stdPad;
    priorStd.existedPriorTick = true;
    CHECK(red::resolveLiveSlotId(dir1Id, {priorStd}).empty());

    CHECK_FALSE(red::preselectUnboundDestination(
                    true, {{"pc1", red::DestinationKind::Satellite, true, true}})
                    .autoSelected);
    CHECK(red::preselectUnboundDestination(false,
                                           {{"pc1", red::DestinationKind::Moonlight, true, true},
                                            {"pc2", red::DestinationKind::Satellite, false, true}})
              .hostId == "pc1");
    CHECK_FALSE(red::preselectUnboundDestination(
                    false, {{"pc1", red::DestinationKind::Satellite, true, true},
                            {"pc2", red::DestinationKind::Moonlight, true, true}})
                    .autoSelected);

    // CaptureMode reducer & equality operators.
    using namespace dish::input;
    CHECK(capturePasses(static_cast<int>(CaptureKind::Axis), 20000));
    CHECK_FALSE(capturePasses(static_cast<int>(CaptureKind::Axis), 100));
    CHECK(capturePasses(static_cast<int>(CaptureKind::Button), 1));
    CHECK(capturePasses(static_cast<int>(CaptureKind::Hat), 1));
    CHECK_FALSE(capturePasses(99, 1));

    CaptureState idle{};
    const auto s1 = reduceCapture(idle, capture_event::Start{"sdl:1", "A"});
    CHECK(s1.next.phase == CapturePhase::Capturing);
    CHECK(s1.next != idle);
    CHECK(capture_event::Start{"sdl:1", "A"} != capture_event::Start{"sdl:2", "A"});
    CHECK(capture_event::RawInput{"sdl:1", 0, 0, 1} != capture_event::RawInput{"sdl:2", 0, 0, 1});
    CHECK(capture_event::Stop{} == capture_event::Stop{});
    CHECK_FALSE(capture_event::Stop{} != capture_event::Stop{});

    // Wrong device ignored, right device accepted, Stop idempotent.
    const auto wrong = reduceCapture(
        s1.next, capture_event::RawInput{"sdl:2", static_cast<int>(CaptureKind::Button), 0, 1});
    CHECK_FALSE(wrong.accepted);
    const auto ok = reduceCapture(
        s1.next, capture_event::RawInput{"sdl:1", static_cast<int>(CaptureKind::Button), 0, 1});
    CHECK(ok.accepted);
    CHECK(ok != wrong);
    CHECK(reduceCapture(s1.next, capture_event::Stop{}).next == idle);

    // UpdateMachine & UsbPathMachine schedule/value helpers.
    CHECK(red::update_schedule::backoffDelayMs(0) == red::update_schedule::kBackoffBaseMs);
    CHECK(red::update_schedule::backoffDelayMs(20) == red::update_schedule::kBackoffCapMs);
    CHECK(red::update_schedule::jitteredDelayMs(1000, -1.0) == 800);
    CHECK(red::update_schedule::jitteredDelayMs(1000, 2.0) == 1200);
    red::UpdateStatus u1{};
    red::UpdateStatus u2{};
    u2.metered = true;
    CHECK(u1 != u2);
    CHECK(red::shouldSettleAwaitingFramework(red::UsbPhase::AwaitingFramework, true));
    CHECK_FALSE(red::shouldSettleAwaitingFramework(red::UsbPhase::Routed, true));
    CHECK(red::resolvePathChoice(red::PathChoice::Standard, true, std::nullopt) ==
          red::PathChoice::Standard);
    CHECK(red::resolvePathChoice(std::nullopt, true, std::nullopt) == red::PathChoice::Direct);
    CHECK(red::resolvePathChoice(std::nullopt, true, red::DirectClaimFailure::Busy) ==
          red::PathChoice::Standard);
    red::UsbController uc1{};
    red::UsbController uc2{};
    uc2.usbPresent = false;
    CHECK(uc1 != uc2);
}

// ── AudioRenderFeeder, FrameStore & MoonlightAudioStream contracts ──────────

TEST_CASE("AudioRenderFeeder: channel mappings (mono/stereo/5.1/7.1) and all 4 WASAPI sample "
          "formats",
          "[core][audio-feeder]") {
    scr::PlaybackBuffer pb;
    scr::AudioRenderFeeder feeder;

    // Exercise Float32, Int16, Int24, Int32 and channel topologies (2->1, 6->8, 8->6, 8->2, 8->1)
    // plus unsupported format guard and extra channels (> 8) zero padding.
    const std::array<scr::MixSampleFormat, 4> fmts{
        scr::MixSampleFormat::Float32, scr::MixSampleFormat::Int16, scr::MixSampleFormat::Int24,
        scr::MixSampleFormat::Int32};
    const std::array<std::pair<std::uint32_t, std::uint32_t>, 6> topologies{
        {{2U, 1U}, {2U, 2U}, {6U, 8U}, {8U, 6U}, {8U, 2U}, {8U, 1U}}};

    std::vector<std::int16_t> pcm(480U * 8U, 4000);
    std::vector<std::uint8_t> out(256U * 10U * 4U, 0xAAU);

    // Unsupported format early-return leaves buffer untouched.
    feeder.configure({scr::MixSampleFormat::Unsupported, 48000U, 2U});
    feeder.fill(pb, out.data(), 16U);
    CHECK(out[0U] == 0xAAU);

    for (const auto fmt : fmts) {
        for (const auto [inCh, outCh] : topologies) {
            pb.setChannels(inCh);
            pb.requestFlush();
            pb.add(pcm.data(), 480U);
            pb.add(pcm.data(), 480U);
            feeder.configure({fmt, 48000U, outCh});
            feeder.setDriftControlEnabled(false);
            feeder.fill(pb, out.data(), 64U);
        }
        // >8 output channels pads extra channels with zero, and 44.1 kHz exercises resampler.
        pb.setChannels(2U);
        pb.requestFlush();
        pb.add(pcm.data(), 480U);
        pb.add(pcm.data(), 480U);
        feeder.configure({fmt, 44100U, 10U});
        feeder.setDriftControlEnabled(true);
        feeder.fill(pb, out.data(), 64U);
    }

    // Empty resampler path outputs silence cleanly without crashing.
    pb.setChannels(2U);
    pb.requestFlush();
    feeder.configure({scr::MixSampleFormat::Float32, 44100U, 2U});
    feeder.fill(pb, out.data(), 32U);
    float firstSample = 1.0F;
    std::memcpy(&firstSample, out.data(), sizeof(float));
    CHECK(firstSample == 0.0F);
}

TEST_CASE("FrameStore & MoonlightAudioStream: FEC recovery, late gaps, eviction, and RS(6,4)",
          "[core][framestore][moonlight-audio]") {
    scr::FrameStore store(64U * 1024U);
    scr::VideoHeader kf{};
    kf.frame = 1U;
    kf.keyframe = true;
    kf.frameBytes = 128U;
    kf.dataShards = 2U;
    kf.shard = 0U;
    kf.capture10us = 0U;
    std::array<std::uint8_t, 64U> shardA{};
    shardA.fill(0x5AU);
    CHECK(store.place(kf, shardA.data(), 64U, 1000ULL) == scr::Placed::Kept);

    // Mismatched refFrame/keyframe on same frame is ignored.
    scr::VideoHeader badKf = kf;
    badKf.keyframe = false;
    badKf.shard = 1U;
    CHECK(store.place(badKf, shardA.data(), 64U, 1100ULL) == scr::Placed::Ignored);

    // Matching second shard populates capture10us/encode10us and completes keyframe.
    kf.shard = 1U;
    kf.capture10us = 12U;
    kf.encode10us = 34U;
    CHECK(store.place(kf, shardA.data(), 64U, 1200ULL) == scr::Placed::Completed);
    REQUIRE(store.recordOf(1U) != nullptr);
    CHECK(store.recordOf(1U)->capture10us == 12U);
    CHECK(store.recent(0U) != nullptr);
    CHECK(store.recent(64U) == nullptr);

    scr::ReadyFrame ready{};
    REQUIRE(store.nextReady(ready));
    CHECK(ready.frame == 1U);
    store.giveBack(ready.slot);

    // Missing frame 2, idle notice + advanceLate surfaces oldestGap(2).
    store.sawIdle(3U, 5000ULL);
    CHECK(store.nextLateUs() == 5000ULL + scr::FrameStore::kLateAfterUs);
    CHECK(store.advanceLate(5000ULL + scr::FrameStore::kLateAfterUs));
    scr::Gap gap{};
    REQUIRE(store.oldestGap(gap));
    CHECK(gap.frame == 2U);

    store.startOver(2U);
    CHECK(store.needsKeyframe());
    CHECK(store.life() == 2U);

    // MoonlightAudioStream RS(6,4) recovery for 1-missing and 2-missing shards + guards.
    scr::SoundLink link;
    ml::MoonlightAudioStream audio(link, 2U);
    int readyCount = 0;
    audio.setSoundReadyCallback(&readyCount, [](void* p) noexcept { ++(*static_cast<int*>(p)); });

    std::array<std::array<std::uint8_t, 16U>, 4U> d{};
    for (std::size_t i = 0; i < 4U; ++i) {
        for (std::size_t b = 0; b < 16U; ++b) {
            d[i][b] = static_cast<std::uint8_t>((i + 1U) * 17U + b);
        }
    }
    std::array<std::uint8_t, 16U> p0{};
    std::array<std::uint8_t, 16U> p1{};
    const std::array<const std::uint8_t*, 4U> ptrs{d[0].data(), d[1].data(), d[2].data(),
                                                   d[3].data()};
    const std::array<std::size_t, 4U> lens{16U, 12U, 16U, 16U}; // short shard 1 tests lazy zero-pad
    ml::encodeAudioRsParity(ptrs, lens, 0U, p0.data(), p1.data()); // zero-len guard no-op
    ml::encodeAudioRsParity(ptrs, lens, 16U, p0.data(), p1.data());

    auto makeDataRtp = [](std::uint16_t seq, const std::uint8_t* payload, std::size_t len) {
        std::vector<std::uint8_t> pkt(ml::kAudioRtpHeaderBytes + len, 0U);
        pkt[0U] = 0x80U;
        pkt[1U] = ml::kAudioRtpPtOpus;
        dish::bits::storeBe16(pkt.data() + 2U, seq);
        std::memcpy(pkt.data() + ml::kAudioRtpHeaderBytes, payload, len);
        return pkt;
    };
    auto makeFecRtp = [](std::uint16_t baseSeq, std::uint8_t shardIdx, const std::uint8_t* parity,
                         std::size_t len) {
        std::vector<std::uint8_t> pkt(ml::kAudioRtpHeaderBytes + ml::kAudioFecHeaderBytes + len,
                                      0U);
        pkt[0U] = 0x80U;
        pkt[1U] = ml::kAudioRtpPtFec;
        dish::bits::storeBe16(pkt.data() + 2U, static_cast<std::uint16_t>(baseSeq + 4U + shardIdx));
        pkt[ml::kAudioRtpHeaderBytes + 0U] = shardIdx;
        dish::bits::storeBe16(pkt.data() + ml::kAudioRtpHeaderBytes + 2U, baseSeq);
        std::memcpy(pkt.data() + ml::kAudioRtpHeaderBytes + ml::kAudioFecHeaderBytes, parity, len);
        return pkt;
    };

    // Block 0 (seq 0..3): drop shard 1 & 2, supply both parity shards -> 2-shard RS(6,4) recovery!
    const auto r0 = makeDataRtp(0U, d[0].data(), 16U);
    const auto r3 = makeDataRtp(3U, d[3].data(), 16U);
    const auto f0 = makeFecRtp(0U, 0U, p0.data(), 16U);
    const auto f1 = makeFecRtp(0U, 1U, p1.data(), 16U);
    audio.onDatagram(r0.data(), r0.size(), 100ULL);
    audio.onDatagram(r3.data(), r3.size(), 200ULL);
    audio.onDatagram(f0.data(), f0.size(), 300ULL);
    audio.onDatagram(f1.data(), f1.size(), 400ULL);
    CHECK(audio.packetsEmitted() == 4ULL);
    CHECK(audio.packetsRecoveredFec() == 2ULL);
    CHECK(readyCount == 4);

    // Block 1 (seq 4..7): drop shard 0 only, recover via parity 1 (non-unity inv).
    const auto r5 = makeDataRtp(5U, d[1].data(), 12U);
    const auto r6 = makeDataRtp(6U, d[2].data(), 16U);
    const auto r7 = makeDataRtp(7U, d[3].data(), 16U);
    const auto f1b = makeFecRtp(4U, 1U, p1.data(), 16U);
    audio.onDatagram(r5.data(), r5.size(), 500ULL);
    audio.onDatagram(r6.data(), r6.size(), 600ULL);
    audio.onDatagram(r7.data(), r7.size(), 700ULL);
    audio.onDatagram(f1b.data(), f1b.size(), 800ULL);
    CHECK(audio.packetsRecoveredFec() == 3ULL);

    // Encrypted audio path + reset.
    std::array<std::uint8_t, ml::crypto::kAesKey128> key{};
    key.fill(0x2BU);
    CHECK(audio.armEncryption(key, 12345U));
    audio.reset();
}
