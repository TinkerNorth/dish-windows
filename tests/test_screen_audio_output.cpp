// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Regression tests for D-91 WASAPI headphone-unplug race, 3.55 s HDMI backoff
// schedule, friendlyName headphone heuristic, and 16/24/32-bit PCM + float
// WASAPI mix format classification and rendering.

#include "core/screen/AudioRenderFeeder.h"
#include "source/screen/ScreenAudioOutput.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <numeric>

using dish::screen::AudioRenderFeeder;
using dish::screen::MixFormatInfo;
using dish::screen::MixSampleFormat;
using dish::source::screen::ScreenAudioOutput;

TEST_CASE("D-91 headphone unplug race is detected before reopening render stream",
          "[screen][audio][d91]") {
    // Removable headphones deactivated or default switched -> MUST stop, never reopen speakers.
    CHECK(ScreenAudioOutput::isHeadphoneUnplugRace(true, false, false));
    CHECK(ScreenAudioOutput::isHeadphoneUnplugRace(true, true, true));
    CHECK(ScreenAudioOutput::isHeadphoneUnplugRace(true, false, true));
    // Transient format invalidation on the SAME still-active headphones -> safe to reopen.
    CHECK_FALSE(ScreenAudioOutput::isHeadphoneUnplugRace(true, true, false));
    // Non-headphone HDMI/speaker endpoint -> safe to reopen.
    CHECK_FALSE(ScreenAudioOutput::isHeadphoneUnplugRace(false, false, true));

    CHECK(ScreenAudioOutput::shouldStopOnEndpointLoss(
        ScreenAudioOutput::EndpointLossPolicy::StopOnRemovableLoss, true, true));
    CHECK_FALSE(ScreenAudioOutput::shouldStopOnEndpointLoss(
        ScreenAudioOutput::EndpointLossPolicy::StopOnRemovableLoss, true, false));
    CHECK_FALSE(ScreenAudioOutput::shouldStopOnEndpointLoss(
        ScreenAudioOutput::EndpointLossPolicy::AlwaysRecover, true, true));
}

TEST_CASE("HDMI/DP transient reopen backoff spans 3,550 ms across 7 steps",
          "[screen][audio][backoff]") {
    const std::uint32_t totalMs = std::accumulate(ScreenAudioOutput::kReopenBackoffMs.begin(),
                                                  ScreenAudioOutput::kReopenBackoffMs.end(), 0U);
    CHECK(ScreenAudioOutput::kReopenBackoffMs.size() == 7U);
    CHECK(totalMs == 3550U);
}

TEST_CASE("Headphone friendlyName fallback identifies wireless/USB headsets cleanly",
          "[screen][audio][d91]") {
    CHECK(ScreenAudioOutput::friendlyNameIndicatesHeadphone(L"Headphones (Sony WH-1000XM5)"));
    CHECK(ScreenAudioOutput::friendlyNameIndicatesHeadphone(L"AirPods Pro Stereo"));
    CHECK(ScreenAudioOutput::friendlyNameIndicatesHeadphone(L"SteelSeries Arctis Headset"));
    CHECK(ScreenAudioOutput::friendlyNameIndicatesHeadphone(L"Galaxy Buds2 Pro"));
    CHECK_FALSE(ScreenAudioOutput::friendlyNameIndicatesHeadphone(L"LG ULTRAGEAR (NVIDIA HDMI)"));
    CHECK_FALSE(ScreenAudioOutput::friendlyNameIndicatesHeadphone(L"Speakers (Realtek Audio)"));
}

TEST_CASE("WASAPI mix format classifier and AudioRenderFeeder support 16/24/32-bit PCM & float",
          "[screen][audio][format]") {
    // IEEE float32 (WAVE_FORMAT_IEEE_FLOAT = 3)
    const MixFormatInfo f32 =
        ScreenAudioOutput::classifyMixFormat(3U, 32U, 48000U, 2U, false, false);
    CHECK(f32.sampleFormat == MixSampleFormat::Float32);

    // 16-bit PCM (WAVE_FORMAT_PCM = 1)
    const MixFormatInfo i16 =
        ScreenAudioOutput::classifyMixFormat(1U, 16U, 48000U, 2U, false, false);
    CHECK(i16.sampleFormat == MixSampleFormat::Int16);

    // 24-bit packed PCM extensible (WAVE_FORMAT_EXTENSIBLE = 0xFFFE)
    const MixFormatInfo i24 =
        ScreenAudioOutput::classifyMixFormat(0xFFFEU, 24U, 48000U, 2U, false, true);
    CHECK(i24.sampleFormat == MixSampleFormat::Int24);

    // 32-bit integer PCM extensible
    const MixFormatInfo i32 =
        ScreenAudioOutput::classifyMixFormat(0xFFFEU, 32U, 48000U, 2U, false, true);
    CHECK(i32.sampleFormat == MixSampleFormat::Int32);

    // Verify packed 24-bit and 32-bit rendering through AudioRenderFeeder.
    // Fill >= PlaybackBuffer::kMinDepthFrames (432) so priming completes on the first fill().
    constexpr std::uint32_t kPrimeFrames = dish::screen::PlaybackBuffer::kMinDepthFrames;
    std::array<std::int16_t, kPrimeFrames * 2U> tone{};
    for (std::uint32_t f = 0U; f < kPrimeFrames; ++f) {
        tone[f * 2U + 0U] = 16384;  // +0.5 full-scale
        tone[f * 2U + 1U] = -16384; // -0.5 full-scale
    }

    dish::screen::PlaybackBuffer buf24;
    REQUIRE(buf24.add(tone.data(), kPrimeFrames) == kPrimeFrames);

    AudioRenderFeeder feeder24;
    feeder24.configure(i24);
    feeder24.setDriftControlEnabled(false);
    std::array<std::uint8_t, 4U * 2U * 3U> out24{};
    feeder24.fill(buf24, out24.data(), 4U);
    // +0.5 * 8388607 = 4194303 (0x3FFFFF) -> LE bytes [0xFF, 0xFF, 0x3F]
    CHECK(out24[0] == 0xFFU);
    CHECK(out24[1] == 0xFFU);
    CHECK(out24[2] == 0x3FU);

    dish::screen::PlaybackBuffer buf32;
    REQUIRE(buf32.add(tone.data(), kPrimeFrames) == kPrimeFrames);

    AudioRenderFeeder feeder32;
    feeder32.configure(i32);
    feeder32.setDriftControlEnabled(false);
    std::array<std::int32_t, 8> out32{};
    feeder32.fill(buf32, reinterpret_cast<std::uint8_t*>(out32.data()), 4U);
    // +0.5 * 2147483647 = 1073741823; -0.5 * 2147483647 = -1073741823
    CHECK(out32[0] == 1073741823);
    CHECK(out32[1] == -1073741823);
}

TEST_CASE("DESK-EDGE-10 WASAPI IAudioClient3 shared period floor >= 5 ms and channel masks",
          "[screen][audio][wasapi]") {
    // Sub-2ms drivers (e.g., 48-frame / 1 ms fundamental @ 48 kHz) MUST clamp up to >= 240 frames.
    CHECK(ScreenAudioOutput::clampWasapiSharedPeriod(48U, 48U, 480U, 48000U) == 240U);
    // Non-divisible fundamental aligns upward (e.g., 128-frame fundamental -> 256 frames >= 240).
    CHECK(ScreenAudioOutput::clampWasapiSharedPeriod(128U, 128U, 512U, 48000U) == 256U);
    // Already above floor stays untouched.
    CHECK(ScreenAudioOutput::clampWasapiSharedPeriod(480U, 48U, 960U, 48000U) == 480U);
    // Clamped to maxPeriod aligned down to fundamental if maxPeriod < floor.
    CHECK(ScreenAudioOutput::clampWasapiSharedPeriod(48U, 48U, 192U, 48000U) == 192U);

    // WAVEFORMATEXTENSIBLE dwChannelMask mapping: 5.1 BACK / 5.1 SIDE / 7.1 / Quad / Stereo.
    CHECK(ScreenAudioOutput::effectiveChannelsFromMask(8U, 0x63FU) == 8U); // 7.1 surround
    CHECK(ScreenAudioOutput::effectiveChannelsFromMask(8U, 0xFFU) == 8U);  // 7.1 wide
    CHECK(ScreenAudioOutput::effectiveChannelsFromMask(6U, 0x3FU) == 6U);  // 5.1 back
    CHECK(ScreenAudioOutput::effectiveChannelsFromMask(6U, 0x60FU) == 6U); // 5.1 side
    CHECK(ScreenAudioOutput::effectiveChannelsFromMask(4U, 0x33U) == 4U);  // quad
    CHECK(ScreenAudioOutput::effectiveChannelsFromMask(2U, 0x3U) == 2U);   // stereo
}
