// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Zero-allocation multi-channel (2.0 / 5.1 / 7.1) converter and adaptive PI
// clock-drift fractional cubic Hermite resampler from 48 kHz int16 PCM in
// PlaybackBuffer into a WASAPI render buffer (float32 or int16, any channel
// count / sample rate). Pulls each block in a single PlaybackBuffer::take call
// so mostAskedFrames() tracks the true render quantum and underruns count once.

#pragma once

#include "core/screen/PlaybackBuffer.h"
#include "core/screen/ScreenWire.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace dish::screen {

enum class MixSampleFormat : std::uint8_t {
    Float32,
    Int16,
    Int24,
    Int32,
    Unsupported,
};

struct MixFormatInfo {
    MixSampleFormat sampleFormat = MixSampleFormat::Unsupported;
    std::uint32_t sampleRate = 0U;
    std::uint32_t channels = 0U;
};

class AudioRenderFeeder {
  public:
    static constexpr std::uint32_t kScratchFrames = 2048U;
    static constexpr double kMinDriftRatio = 0.995;
    static constexpr double kMaxDriftRatio = 1.005;

    void configure(const MixFormatInfo& info) noexcept {
        info_ = info;
        reset();
    }

    void setDriftControlEnabled(bool enabled) noexcept {
        driftControlEnabled_ = enabled;
        if (!enabled) {
            driftIntegral_ = 0.0;
            driftRatio_ = 1.0;
        }
    }

    double driftRatio() const noexcept { return driftRatio_; }

    void reset() noexcept {
        phase_ = 0.0;
        for (auto& tap : history_) { tap.fill(0.0F); }
        haveHistory_ = false;
        lastInChannels_ = kSoundChannels;
        driftIntegral_ = 0.0;
        driftRatio_ = 1.0;
    }

    void fill(PlaybackBuffer& buffer, std::uint8_t* dst, std::uint32_t outFrames) noexcept {
        if (dst == nullptr || outFrames == 0U || info_.channels == 0U || info_.sampleRate == 0U ||
            info_.sampleFormat == MixSampleFormat::Unsupported) {
            return;
        }

        // Apply any pending flush/channel change before simulating resampler
        // demand so `haveHistory_` is accurate ahead of `buffer.take()`.
        buffer.applyPendingFlush();
        const std::uint32_t latchedCh = buffer.consumerChannels();
        if (latchedCh != lastInChannels_) { resetHistory(latchedCh); }

        updateDriftController(buffer, outFrames);

        const bool unityRate =
            (info_.sampleRate == kSoundRateHz) && (std::fabs(driftRatio_ - 1.0) < 1e-6);
        if (unityRate && !haveHistory_) {
            fillDirect(buffer, dst, outFrames);
            return;
        }
        fillResampled(buffer, dst, outFrames);
    }

  private:
    using Frame = std::array<float, kSoundMaxChannels>;

    static constexpr float kInt16Scale = 1.0F / 32768.0F;
    static constexpr float kCenterMix = 0.70710678F;   // -3 dB (ITU-R BS.775)
    static constexpr float kSurroundMix = 0.70710678F; // -3 dB
    static constexpr float kLfeMix = 0.5F;             // -6 dB
    // PI clock-drift gains tuned for smooth inaudible convergence (<= +/-0.5%).
    static constexpr double kDriftKp = 1.2e-6;
    static constexpr double kDriftKi = 4.0e-7;
    static constexpr double kIntegralLimit = 5000.0;
    static constexpr double kDeadbandFrames = 64.0;

    void updateDriftController(const PlaybackBuffer& buffer, std::uint32_t outFrames) noexcept {
        if (!driftControlEnabled_) {
            driftRatio_ = 1.0;
            return;
        }
        if (buffer.isPriming()) {
            // Freeze integrator during priming or after underrun so startup
            // latency does not wind up the controller.
            driftRatio_ = 1.0;
            return;
        }
        const auto waiting = static_cast<double>(buffer.waitingFrames());
        const auto target = static_cast<double>(buffer.wantedFrames());
        const double err = waiting - target;
        if (std::fabs(err) <= kDeadbandFrames && std::fabs(driftIntegral_) < 1.0) {
            driftRatio_ = 1.0;
            return;
        }
        const double dtSec =
            static_cast<double>(outFrames) / static_cast<double>(std::max(info_.sampleRate, 1U));
        driftIntegral_ =
            std::clamp(driftIntegral_ + (err * dtSec), -kIntegralLimit, kIntegralLimit);
        driftRatio_ = std::clamp(1.0 + (kDriftKp * err) + (kDriftKi * driftIntegral_),
                                 kMinDriftRatio, kMaxDriftRatio);
    }

    static float catmullRom(float y0, float y1, float y2, float y3, float t) noexcept {
        const float t2 = t * t;
        const float t3 = t2 * t;
        const float a0 = (-0.5F * y0) + (1.5F * y1) - (1.5F * y2) + (0.5F * y3);
        const float a1 = y0 - (2.5F * y1) + (2.0F * y2) - (0.5F * y3);
        const float a2 = (-0.5F * y0) + (0.5F * y2);
        const float a3 = y1;
        return (((a0 * t3) + (a1 * t2)) + (a2 * t)) + a3;
    }

    Frame decodeFrame(std::uint32_t frameIdx, std::uint32_t inCh) const noexcept {
        Frame f{};
        const std::size_t base = static_cast<std::size_t>(frameIdx) * inCh;
        for (std::uint32_t c = 0U; c < inCh; ++c) {
            f[c] = static_cast<float>(scratch_[base + c]) * kInt16Scale;
        }
        return f;
    }

    void mapChannels(const Frame& in, std::uint32_t inCh, Frame& out) const noexcept {
        out.fill(0.0F);
        const std::uint32_t outCh = std::min(info_.channels, kSoundMaxChannels);
        if (inCh == outCh) {
            for (std::uint32_t c = 0U; c < outCh; ++c) { out[c] = in[c]; }
            return;
        }
        if (inCh == 2U) {
            if (outCh == 1U) {
                out[0] = 0.5F * (in[0] + in[1]);
            } else {
                out[0] = in[0];
                out[1] = in[1];
            }
            return;
        }

        // Source is 5.1 [FL,FR,FC,LFE,RL,RR] or 7.1 [FL,FR,FC,LFE,RL,RR,SL,SR].
        if (outCh == 8U && inCh == 6U) {
            for (std::uint32_t c = 0U; c < 6U; ++c) { out[c] = in[c]; }
            return;
        }
        if (outCh == 6U && inCh == 8U) {
            out[0] = in[0];
            out[1] = in[1];
            out[2] = in[2];
            out[3] = in[3];
            out[4] = std::clamp(in[4] + (kSurroundMix * in[6]), -1.0F, 1.0F);
            out[5] = std::clamp(in[5] + (kSurroundMix * in[7]), -1.0F, 1.0F);
            return;
        }

        // Downmix surround to stereo (or mono), then place into out[0..1].
        float left = in[0] + (kCenterMix * in[2]) + (kLfeMix * in[3]) + (kSurroundMix * in[4]);
        float right = in[1] + (kCenterMix * in[2]) + (kLfeMix * in[3]) + (kSurroundMix * in[5]);
        if (inCh >= 8U) {
            left += kSurroundMix * in[6];
            right += kSurroundMix * in[7];
        }
        left = std::clamp(left, -1.0F, 1.0F);
        right = std::clamp(right, -1.0F, 1.0F);
        if (outCh == 1U) {
            out[0] = 0.5F * (left + right);
        } else {
            out[0] = left;
            out[1] = right;
        }
    }

    void writeFrame(std::uint8_t* dst, std::uint32_t frameIdx, const Frame& in,
                    std::uint32_t inCh) const noexcept {
        Frame mapped{};
        mapChannels(in, inCh, mapped);
        const std::uint32_t outCh = info_.channels;
        if (info_.sampleFormat == MixSampleFormat::Float32) {
            std::uint8_t* out = dst + (static_cast<std::size_t>(frameIdx) * outCh * sizeof(float));
            const std::uint32_t direct = std::min(outCh, kSoundMaxChannels);
            for (std::uint32_t c = 0U; c < direct; ++c) {
                std::memcpy(out + (static_cast<std::size_t>(c) * sizeof(float)), &mapped[c],
                            sizeof(float));
            }
            constexpr float kZero = 0.0F;
            for (std::uint32_t c = direct; c < outCh; ++c) {
                std::memcpy(out + (static_cast<std::size_t>(c) * sizeof(float)), &kZero,
                            sizeof(kZero));
            }
            return;
        }
        if (info_.sampleFormat == MixSampleFormat::Int16) {
            std::uint8_t* out =
                dst + (static_cast<std::size_t>(frameIdx) * outCh * sizeof(std::int16_t));
            const std::uint32_t direct = std::min(outCh, kSoundMaxChannels);
            for (std::uint32_t c = 0U; c < direct; ++c) {
                const float clamped = std::clamp(mapped[c] * 32767.0F, -32768.0F, 32767.0F);
                const auto s = static_cast<std::int16_t>(clamped);
                std::memcpy(out + (static_cast<std::size_t>(c) * sizeof(std::int16_t)), &s,
                            sizeof(s));
            }
            constexpr std::int16_t kZero = 0;
            for (std::uint32_t c = direct; c < outCh; ++c) {
                std::memcpy(out + (static_cast<std::size_t>(c) * sizeof(std::int16_t)), &kZero,
                            sizeof(kZero));
            }
            return;
        }
        if (info_.sampleFormat == MixSampleFormat::Int24) {
            std::uint8_t* out = dst + (static_cast<std::size_t>(frameIdx) * outCh * 3U);
            const std::uint32_t direct = std::min(outCh, kSoundMaxChannels);
            for (std::uint32_t c = 0U; c < direct; ++c) {
                const float clamped = std::clamp(mapped[c] * 8388607.0F, -8388608.0F, 8388607.0F);
                const auto s = static_cast<std::int32_t>(clamped);
                const auto u = static_cast<std::uint32_t>(s);
                const auto off = static_cast<std::size_t>(c) * 3U;
                out[off + 0U] = static_cast<std::uint8_t>(u & 0xFFU);
                out[off + 1U] = static_cast<std::uint8_t>((u >> 8U) & 0xFFU);
                out[off + 2U] = static_cast<std::uint8_t>((u >> 16U) & 0xFFU);
            }
            for (std::uint32_t c = direct; c < outCh; ++c) {
                const auto off = static_cast<std::size_t>(c) * 3U;
                out[off + 0U] = 0U;
                out[off + 1U] = 0U;
                out[off + 2U] = 0U;
            }
            return;
        }
        if (info_.sampleFormat == MixSampleFormat::Int32) {
            std::uint8_t* out =
                dst + (static_cast<std::size_t>(frameIdx) * outCh * sizeof(std::int32_t));
            const std::uint32_t direct = std::min(outCh, kSoundMaxChannels);
            for (std::uint32_t c = 0U; c < direct; ++c) {
                const double scaled = std::clamp(static_cast<double>(mapped[c]) * 2147483647.0,
                                                 -2147483648.0, 2147483647.0);
                const auto s = static_cast<std::int32_t>(scaled);
                std::memcpy(out + (static_cast<std::size_t>(c) * sizeof(std::int32_t)), &s,
                            sizeof(s));
            }
            constexpr std::int32_t kZero = 0;
            for (std::uint32_t c = direct; c < outCh; ++c) {
                std::memcpy(out + (static_cast<std::size_t>(c) * sizeof(std::int32_t)), &kZero,
                            sizeof(kZero));
            }
        }
    }

    void resetHistory(std::uint32_t nextChannels) noexcept {
        phase_ = 0.0;
        for (auto& tap : history_) { tap.fill(0.0F); }
        haveHistory_ = false;
        lastInChannels_ = nextChannels;
    }

    void writeSilence(std::uint8_t* dst, std::uint32_t frameIdx) const noexcept {
        constexpr Frame kSilent{};
        writeFrame(dst, frameIdx, kSilent, kSoundChannels);
    }

    void fillDirect(PlaybackBuffer& buffer, std::uint8_t* dst, std::uint32_t outFrames) noexcept {
        std::uint32_t offset = 0U;
        while (offset < outFrames) {
            const std::uint32_t chunk = std::min(outFrames - offset, kScratchFrames);
            std::uint32_t inCh = lastInChannels_;
            const std::uint32_t got = buffer.take(scratch_.data(), chunk, &inCh);
            if (inCh != lastInChannels_) { resetHistory(inCh); }
            for (std::uint32_t i = 0U; i < got; ++i) {
                writeFrame(dst, offset + i, decodeFrame(i, inCh), inCh);
            }
            for (std::uint32_t i = got; i < chunk; ++i) { writeSilence(dst, offset + i); }
            offset += chunk;
        }
    }

    void fillResampled(PlaybackBuffer& buffer, std::uint8_t* dst,
                       std::uint32_t outFrames) noexcept {
        const double step =
            (static_cast<double>(kSoundRateHz) / static_cast<double>(info_.sampleRate)) *
            driftRatio_;
        std::uint32_t outOffset = 0U;
        while (outOffset < outFrames) {
            // DESK-EDGE-08: Apply any pending producer flush and check channel
            // transitions BEFORE computing neededIn so Catmull-Rom history
            // receives its +3 seed frames without starving the block tail.
            buffer.applyPendingFlush();
            const std::uint32_t expectedCh = buffer.consumerChannels();
            if (expectedCh != lastInChannels_) { resetHistory(expectedCh); }

            // Simulate exact phase recurrence so a single PlaybackBuffer::take()
            // supplies the whole output block (preserving mostAskedFrames and
            // counting underruns once per callback).
            std::uint32_t blockOut = 0U;
            std::uint32_t neededIn = 0U;
            double simPhase = phase_;
            bool simHaveHistory = haveHistory_;
            while (outOffset + blockOut < outFrames) {
                std::uint32_t frameNeeds = 0U;
                double nextPhase = simPhase;
                bool nextHaveHistory = simHaveHistory;
                if (!nextHaveHistory) {
                    // Seed Catmull-Rom 4-tap window as {s0, s0, s1, s2} (3 frames).
                    frameNeeds += 3U;
                    nextHaveHistory = true;
                }
                while (nextPhase >= 1.0) {
                    ++frameNeeds;
                    nextPhase -= 1.0;
                }
                if (neededIn + frameNeeds > kScratchFrames) { break; }
                neededIn += frameNeeds;
                simPhase = nextPhase + step;
                simHaveHistory = nextHaveHistory;
                ++blockOut;
            }
            if (blockOut == 0U) {
                for (std::uint32_t i = outOffset; i < outFrames; ++i) { writeSilence(dst, i); }
                break;
            }

            std::uint32_t inCh = lastInChannels_;
            std::uint32_t got = 0U;
            if (neededIn > 0U) { got = buffer.take(scratch_.data(), neededIn, &inCh); }
            if (inCh != lastInChannels_) { resetHistory(inCh); }
            if (neededIn > 0U && got == 0U) {
                resetHistory(inCh);
                for (std::uint32_t i = 0U; i < blockOut; ++i) { writeSilence(dst, outOffset + i); }
                outOffset += blockOut;
                continue;
            }

            const auto safeDecode = [&](std::uint32_t idx) noexcept -> Frame {
                if (neededIn == 0U) { return Frame{}; }
                return decodeFrame(std::min(idx, neededIn - 1U), inCh);
            };

            std::uint32_t srcIdx = 0U;
            for (std::uint32_t i = 0U; i < blockOut; ++i) {
                if (!haveHistory_) {
                    const Frame s0 = safeDecode(srcIdx++);
                    const Frame s1 = safeDecode(srcIdx++);
                    const Frame s2 = safeDecode(srcIdx++);
                    history_[0] = s0;
                    history_[1] = s0;
                    history_[2] = s1;
                    history_[3] = s2;
                    haveHistory_ = true;
                }
                while (phase_ >= 1.0) {
                    const Frame next = safeDecode(srcIdx++);
                    history_[0] = history_[1];
                    history_[1] = history_[2];
                    history_[2] = history_[3];
                    history_[3] = next;
                    phase_ -= 1.0;
                }
                const auto frac = static_cast<float>(phase_);
                Frame interp{};
                for (std::uint32_t c = 0U; c < inCh; ++c) {
                    interp[c] = catmullRom(history_[0][c], history_[1][c], history_[2][c],
                                           history_[3][c], frac);
                }
                writeFrame(dst, outOffset + i, interp, inCh);
                phase_ += step;
            }
            outOffset += blockOut;
        }
    }

    MixFormatInfo info_{};
    std::array<std::int16_t, static_cast<std::size_t>(kScratchFrames) * kSoundMaxChannels>
        scratch_{};
    std::array<Frame, 4> history_{};
    double phase_ = 0.0;
    double driftIntegral_ = 0.0;
    double driftRatio_ = 1.0;
    std::uint32_t lastInChannels_ = kSoundChannels;
    bool haveHistory_ = false;
    bool driftControlEnabled_ = true;
};

} // namespace dish::screen
