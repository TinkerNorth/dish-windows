// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/reducer/AudioVideoSettingsReducer.h"
#include "core/screen/DxgiPresenterPolicy.h"

#include <catch2/catch_test_macros.hpp>

using namespace dish::reducer;
using namespace dish::screen;

TEST_CASE("AudioVideoSettingsReducer isolates Video and Audio promotion and sparse reset (D-110)",
          "[reducer][settings][d110]") {
    SettingsCascade c{};
    c.gameVideo.resolution = ResolutionPreset::P1440;
    c.gameAudio.audioChannels = 8;

    // Live Video + Live Audio edits on top of Tier-3 Game profile.
    VideoSettingsOverride vp{};
    vp.maxBitrateKbps = 50000;
    c = applyLiveVideoPatch(c, vp);

    AudioSettingsOverride ap{};
    ap.audioChannels = 6;
    c = applyLiveAudioPatch(c, ap);

    DisplayProbeInfo display{};
    display.width = 3840;
    display.height = 2160;
    display.refreshHz = 120;
    display.audioChannels = 2;

    const auto liveResolved = resolveAudioVideoSettings(c, display);
    CHECK(liveResolved.video.resolution == ResolutionPreset::P1440);
    CHECK(liveResolved.video.maxBitrateKbps == 50000);
    CHECK(liveResolved.audio.audioChannels == 6);
    CHECK(liveResolved.hasLiveVideoOverrides);
    CHECK(liveResolved.hasLiveAudioOverrides);

    // Promote ONLY Audio to Game -> 5.1 saved to gameAudio, liveVideo 50 Mbps untouched!
    const auto afterAudioPromote = promoteLiveAudioToGame(c);
    CHECK(afterAudioPromote.gameAudio.audioChannels == 6);
    CHECK(afterAudioPromote.liveAudio.isEmpty());
    CHECK(afterAudioPromote.liveVideo.maxBitrateKbps == 50000);
    CHECK_FALSE(afterAudioPromote.gameVideo.maxBitrateKbps.has_value());

    // Sparse Reset Video clears ONLY liveVideo (inherits 1440p from Tier 3), leaving liveAudio 6!
    const auto afterVideoReset = resetLiveVideo(c);
    const auto resV = resolveAudioVideoSettings(afterVideoReset, display);
    CHECK(resV.video.resolution == ResolutionPreset::P1440);
    CHECK(resV.video.maxBitrateKbps == 0);
    CHECK(resV.audio.audioChannels == 6);
    CHECK_FALSE(resV.hasLiveVideoOverrides);
    CHECK(resV.hasLiveAudioOverrides);

    // Sparse Reset Audio clears ONLY liveAudio (inherits 7.1 from Tier 3, never clobbers with 0!).
    const auto afterAudioReset = resetLiveAudio(c);
    const auto resA = resolveAudioVideoSettings(afterAudioReset, display);
    CHECK(resA.audio.audioChannels == 8);
    CHECK(resA.video.maxBitrateKbps == 50000);
    CHECK_FALSE(resA.hasLiveAudioOverrides);
}

TEST_CASE("AudioVideoSettingsReducer emits canonical HDR wire tokens, 40/45/48 Hz presets, and "
          "honest ViewerAudioOffer (RES-5, AUD-6, ERR-WIRE-01)",
          "[reducer][settings][wire]") {
    CHECK(hdrPreferenceWire(HdrPreference::Auto) == "auto");
    CHECK(hdrPreferenceWire(HdrPreference::Hdr10) == "hdr10");
    CHECK(hdrPreferenceWire(HdrPreference::Sdr) == "sdr");
    CHECK(parseHdrPreference("on") == HdrPreference::Hdr10);
    CHECK(parseHdrPreference("off") == HdrPreference::Sdr);
    CHECK(parseHdrPreference("hdr10") == HdrPreference::Hdr10);
    CHECK(parseHdrPreference("sdr") == HdrPreference::Sdr);

    CHECK(isCanonicalRefreshPresetHz(40));
    CHECK(isCanonicalRefreshPresetHz(45));
    CHECK(isCanonicalRefreshPresetHz(48));

    const auto stereoOffer = buildViewerAudioOffer(2);
    CHECK(stereoOffer.maxChannels == 8);
    CHECK(stereoOffer.preferredChannels == 2);
    CHECK(stereoOffer.liveAudioSwitch);

    const auto surroundOffer = buildViewerAudioOffer(6);
    CHECK(surroundOffer.maxChannels == 8);
    CHECK(surroundOffer.preferredChannels == 6);
    CHECK(surroundOffer.liveAudioSwitch);
}

TEST_CASE("DxgiPresenterPolicy prevents 30..59.94 Hz thrash, gates tearing to LowestLatency+VRR, "
          "preserves HDR10 metadata on SDR tone-map, and bounds fallback recovery",
          "[screen][dxgi][policy]") {
    CHECK(frameWaitTimeoutMs(59.94) >= 34U);
    CHECK(frameWaitTimeoutMs(48.0) >= 42U);
    CHECK(frameWaitTimeoutMs(30.0) >= 67U);
    CHECK(frameWaitTimeoutMs(120.0) >= 34U);

    CHECK_FALSE(allowTearingFor("auto", true));
    CHECK_FALSE(allowTearingFor("balanced", true));
    CHECK_FALSE(allowTearingFor("smooth", true));
    CHECK_FALSE(allowTearingFor("lowest_latency", false));
    CHECK(allowTearingFor("lowest_latency", true));

    CHECK(shouldPreserveHdrStreamMetadata(/*streamIsHdr10=*/true, /*swapchainIsHdr10=*/false));
    CHECK_FALSE(
        shouldPreserveHdrStreamMetadata(/*streamIsHdr10=*/false, /*swapchainIsHdr10=*/false));

    FallbackRecoveryBudget budget;
    budget.recordFailure(1000);
    CHECK(budget.isFallbackActive());
    CHECK_FALSE(budget.canRetry(1200));
    CHECK(budget.canRetry(1500));
    budget.recordFailure(2000);
    budget.recordFailure(3000);
    budget.recordFailure(4000); // 4th failure exhausts 3-retry budget
    CHECK(budget.isExhausted());
    CHECK_FALSE(budget.canRetry(5000));

    // Display event resets budget cleanly.
    budget.resetForDisplayEvent();
    CHECK_FALSE(budget.isFallbackActive());
    CHECK_FALSE(budget.isExhausted());
}
