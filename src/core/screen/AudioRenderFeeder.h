// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Zero-allocation converter and linear resampler from 48 kHz stereo int16 PCM
// in PlaybackBuffer into an output render buffer (float32 or int16, any channel
// count / sample rate). Pulls each resampled block in a single PlaybackBuffer::take
// call so mostAskedFrames() tracks the true render quantum and underruns count once.

#pragma once

#include "core/screen/PlaybackBuffer.h"
#include "core/screen/ScreenWire.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace dish::screen {

enum class MixSampleFormat : std::uint8_t {
    Float32,
    Int16,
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

    void configure(const MixFormatInfo& info) noexcept {
        info_ = info;
        reset();
    }

    void reset() noexcept {
        phase_ = 0.0;
        prevL_ = 0.0F;
        prevR_ = 0.0F;
        currL_ = 0.0F;
        currR_ = 0.0F;
        havePrev_ = false;
    }

    void fill(PlaybackBuffer& buffer, std::uint8_t* dst, std::uint32_t outFrames) noexcept {
        if (dst == nullptr || outFrames == 0U || info_.channels == 0U || info_.sampleRate == 0U ||
            info_.sampleFormat == MixSampleFormat::Unsupported) {
            return;
        }

        if (info_.sampleRate == kSoundRateHz) {
            fillDirect(buffer, dst, outFrames);
            return;
        }
        fillResampled(buffer, dst, outFrames);
    }

  private:
    static constexpr float kInt16Scale = 1.0F / 32768.0F;

    void writeSample(std::uint8_t* dst, std::uint32_t frameIdx, float left,
                     float right) const noexcept {
        const std::uint32_t ch = info_.channels;
        if (info_.sampleFormat == MixSampleFormat::Float32) {
            std::uint8_t* out = dst + (static_cast<std::size_t>(frameIdx) * ch * sizeof(float));
            if (ch == 1U) {
                const float mono = 0.5F * (left + right);
                std::memcpy(out, &mono, sizeof(mono));
            } else {
                std::memcpy(out, &left, sizeof(left));
                std::memcpy(out + sizeof(float), &right, sizeof(right));
                constexpr float kZero = 0.0F;
                for (std::uint32_t c = 2U; c < ch; ++c) {
                    std::memcpy(out + (static_cast<std::size_t>(c) * sizeof(float)), &kZero,
                                sizeof(kZero));
                }
            }
            return;
        }
        if (info_.sampleFormat == MixSampleFormat::Int16) {
            std::uint8_t* out =
                dst + (static_cast<std::size_t>(frameIdx) * ch * sizeof(std::int16_t));
            const auto toI16 = [](float v) noexcept -> std::int16_t {
                const float clamped = std::clamp(v * 32767.0F, -32768.0F, 32767.0F);
                return static_cast<std::int16_t>(clamped);
            };
            if (ch == 1U) {
                const std::int16_t mono = toI16(0.5F * (left + right));
                std::memcpy(out, &mono, sizeof(mono));
            } else {
                const std::int16_t l16 = toI16(left);
                const std::int16_t r16 = toI16(right);
                std::memcpy(out, &l16, sizeof(l16));
                std::memcpy(out + sizeof(std::int16_t), &r16, sizeof(r16));
                constexpr std::int16_t kZero = 0;
                for (std::uint32_t c = 2U; c < ch; ++c) {
                    std::memcpy(out + (static_cast<std::size_t>(c) * sizeof(std::int16_t)), &kZero,
                                sizeof(kZero));
                }
            }
        }
    }

    void fillDirect(PlaybackBuffer& buffer, std::uint8_t* dst, std::uint32_t outFrames) noexcept {
        std::uint32_t offset = 0U;
        while (offset < outFrames) {
            const std::uint32_t chunk = std::min(outFrames - offset, kScratchFrames);
            const std::uint32_t got = buffer.take(scratch_.data(), chunk);
            for (std::uint32_t i = 0U; i < got; ++i) {
                const float l =
                    static_cast<float>(scratch_[static_cast<std::size_t>(i) * 2U]) * kInt16Scale;
                const float r =
                    static_cast<float>(scratch_[(static_cast<std::size_t>(i) * 2U) + 1U]) *
                    kInt16Scale;
                writeSample(dst, offset + i, l, r);
            }
            for (std::uint32_t i = got; i < chunk; ++i) {
                writeSample(dst, offset + i, 0.0F, 0.0F);
            }
            offset += chunk;
        }
    }

    void fillResampled(PlaybackBuffer& buffer, std::uint8_t* dst,
                       std::uint32_t outFrames) noexcept {
        const double step =
            static_cast<double>(kSoundRateHz) / static_cast<double>(info_.sampleRate);
        std::uint32_t outOffset = 0U;
        while (outOffset < outFrames) {
            // Simulate the exact phase recurrence to determine how many 48 kHz
            // input frames fit in scratch_ for this output block.
            std::uint32_t blockOut = 0U;
            std::uint32_t neededIn = 0U;
            double simPhase = phase_;
            bool simHavePrev = havePrev_;
            while (outOffset + blockOut < outFrames) {
                std::uint32_t frameNeeds = 0U;
                double nextPhase = simPhase;
                bool nextHavePrev = simHavePrev;
                if (!nextHavePrev) {
                    ++frameNeeds;
                    nextHavePrev = true;
                }
                while (nextPhase >= 1.0) {
                    ++frameNeeds;
                    nextPhase -= 1.0;
                }
                if (neededIn + frameNeeds > kScratchFrames) { break; }
                neededIn += frameNeeds;
                simPhase = nextPhase + step;
                simHavePrev = nextHavePrev;
                ++blockOut;
            }
            if (blockOut == 0U) {
                for (std::uint32_t i = outOffset; i < outFrames; ++i) {
                    writeSample(dst, i, 0.0F, 0.0F);
                }
                break;
            }

            if (neededIn > 0U) { static_cast<void>(buffer.take(scratch_.data(), neededIn)); }

            std::uint32_t srcIdx = 0U;
            for (std::uint32_t i = 0U; i < blockOut; ++i) {
                if (!havePrev_) {
                    const float l =
                        static_cast<float>(scratch_[static_cast<std::size_t>(srcIdx) * 2U]) *
                        kInt16Scale;
                    const float r =
                        static_cast<float>(scratch_[(static_cast<std::size_t>(srcIdx) * 2U) + 1U]) *
                        kInt16Scale;
                    ++srcIdx;
                    prevL_ = l;
                    prevR_ = r;
                    currL_ = l;
                    currR_ = r;
                    havePrev_ = true;
                }
                while (phase_ >= 1.0) {
                    const float l =
                        static_cast<float>(scratch_[static_cast<std::size_t>(srcIdx) * 2U]) *
                        kInt16Scale;
                    const float r =
                        static_cast<float>(scratch_[(static_cast<std::size_t>(srcIdx) * 2U) + 1U]) *
                        kInt16Scale;
                    ++srcIdx;
                    prevL_ = currL_;
                    prevR_ = currR_;
                    currL_ = l;
                    currR_ = r;
                    phase_ -= 1.0;
                }
                const auto frac = static_cast<float>(phase_);
                const float l = prevL_ + ((currL_ - prevL_) * frac);
                const float r = prevR_ + ((currR_ - prevR_) * frac);
                writeSample(dst, outOffset + i, l, r);
                phase_ += step;
            }
            outOffset += blockOut;
        }
    }

    MixFormatInfo info_{};
    std::array<std::int16_t, static_cast<std::size_t>(kScratchFrames) * kSoundChannels> scratch_{};
    double phase_ = 0.0;
    float prevL_ = 0.0F;
    float prevR_ = 0.0F;
    float currL_ = 0.0F;
    float currR_ = 0.0F;
    bool havePrev_ = false;
};

} // namespace dish::screen
