// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/screen/SoundDecoder.h"

#include <opus.h>
#include <opus_multistream.h>

#include <algorithm>
#include <cstring>

namespace dish::screen {

namespace {

constexpr std::size_t kJoinFrames = 48U; // 1 ms linear crossfade at 48 kHz

// RFC 7845 Channel Mapping Family 1 streams decoded directly into Windows
// WASAPI channel order with zero post-decode shuffle pass:
//   5.1: streams 0..1 = [FL, FR], 2..3 = [RL, RR], 4 = FC, 5 = LFE
//        WASAPI order [FL, FR, FC, LFE, RL, RR] -> {0, 1, 4, 5, 2, 3}
//   7.1: streams 0..1 = [FL, FR], 2..3 = [SL, SR], 4..5 = [RL, RR], 6 = FC, 7 = LFE
//        WASAPI order [FL, FR, FC, LFE, RL, RR, SL, SR] -> {0, 1, 6, 7, 4, 5, 2, 3}
constexpr int kStreams51 = 4;
constexpr int kCoupled51 = 2;
constexpr std::array<unsigned char, 6> kWasapiMapping51 = {0U, 1U, 4U, 5U, 2U, 3U};

constexpr int kStreams71 = 5;
constexpr int kCoupled71 = 3;
constexpr std::array<unsigned char, 8> kWasapiMapping71 = {0U, 1U, 6U, 7U, 4U, 5U, 2U, 3U};

::OpusDecoder* makeOpusDecoder() noexcept {
    int error = OPUS_OK;
    return opus_decoder_create(static_cast<opus_int32>(kSoundRateHz),
                               static_cast<int>(kSoundChannels), &error);
}

::OpusMSDecoder* makeOpusMsDecoder51() noexcept {
    int error = OPUS_OK;
    return opus_multistream_decoder_create(static_cast<opus_int32>(kSoundRateHz), 6, kStreams51,
                                           kCoupled51, kWasapiMapping51.data(), &error);
}

::OpusMSDecoder* makeOpusMsDecoder71() noexcept {
    int error = OPUS_OK;
    return opus_multistream_decoder_create(static_cast<opus_int32>(kSoundRateHz), 8, kStreams71,
                                           kCoupled71, kWasapiMapping71.data(), &error);
}

// ERR-WIRE-02 / DESK-EDGE-12: AUDIO_FLAG_PCM16 wire order is unconditionally
// RFC 7845 Vorbis. Remap in-place to Windows WAVEFORMATEXTENSIBLE order:
//   5.1 Vorbis [FL, FC, FR, RL, RR, LFE]       -> WASAPI [FL, FR, FC, LFE, RL, RR]
//   7.1 Vorbis [FL, FC, FR, SL, SR, RL, RR, LFE] -> WASAPI [FL, FR, FC, LFE, RL, RR, SL, SR]
void remapVorbisSurroundToWasapi(std::int16_t* interleaved, std::uint32_t frames,
                                 std::uint8_t channels) noexcept {
    if (channels == 6U) {
        for (std::uint32_t f = 0U; f < frames; ++f) {
            std::int16_t* const s = interleaved + (static_cast<std::size_t>(f) * 6U);
            const std::int16_t fl = s[0];
            const std::int16_t fc = s[1];
            const std::int16_t fr = s[2];
            const std::int16_t rl = s[3];
            const std::int16_t rr = s[4];
            const std::int16_t lfe = s[5];
            s[0] = fl;
            s[1] = fr;
            s[2] = fc;
            s[3] = lfe;
            s[4] = rl;
            s[5] = rr;
        }
    } else if (channels == 8U) {
        for (std::uint32_t f = 0U; f < frames; ++f) {
            std::int16_t* const s = interleaved + (static_cast<std::size_t>(f) * 8U);
            const std::int16_t fl = s[0];
            const std::int16_t fc = s[1];
            const std::int16_t fr = s[2];
            const std::int16_t sl = s[3];
            const std::int16_t sr = s[4];
            const std::int16_t rl = s[5];
            const std::int16_t rr = s[6];
            const std::int16_t lfe = s[7];
            s[0] = fl;
            s[1] = fr;
            s[2] = fc;
            s[3] = lfe;
            s[4] = rl;
            s[5] = rr;
            s[6] = sl;
            s[7] = sr;
        }
    }
}

} // namespace

void OpusDecoderDeleter::operator()(::OpusDecoder* decoder) const noexcept {
    if (decoder != nullptr) { opus_decoder_destroy(decoder); }
}

void OpusMSDecoderDeleter::operator()(::OpusMSDecoder* decoder) const noexcept {
    if (decoder != nullptr) { opus_multistream_decoder_destroy(decoder); }
}

SoundDecoder::SoundDecoder(PlaybackBuffer& buffer) noexcept
    : buffer_(buffer), decoder_(makeOpusDecoder()), msDecoder51_(makeOpusMsDecoder51()),
      msDecoder71_(makeOpusMsDecoder71()) {
    buffer_.setChannels(channels_);
    buffer_.want(depth_);
}

SoundDecoder::~SoundDecoder() = default;

void SoundDecoder::setChannels(std::uint8_t channels) noexcept {
    const auto normalized = static_cast<std::uint8_t>(PlaybackBuffer::normalizeChannels(channels));
    if (normalized == channels_) { return; }
    channels_ = normalized;
    buffer_.setChannels(channels_);
    forget();
}

void SoundDecoder::take(const SoundPacket& packet) noexcept {
    if (!isReady() || packet.seq == 0U || packet.primaryBytes == 0U) { return; }
    bool layoutChanged = false;
    if (packet.channels != 0U && packet.channels != channels_) {
        setChannels(packet.channels);
        layoutChanged = true;
    }
    if (next_ != 0U && packet.seq != next_ && !isNewer32(packet.seq, next_)) { return; }

    const std::uint32_t asked = buffer_.mostAskedFrames() + kSoundPacketFrames;
    if (asked > leastDepth_) { setLeastDepth(asked); }
    adapt(packet);

    const std::uint32_t missing = (next_ == 0U || layoutChanged) ? 0U : (packet.seq - next_);
    const std::uint8_t* const primary = packet.bytes.data();
    if (missing > kMostConcealed) {
        startOver();
    } else if (missing != 0U) {
        const std::uint32_t copied = (!layoutChanged && packet.previousBytes != 0U) ? 1U : 0U;
        for (std::uint32_t i = copied; i < missing; ++i) {
            decode(nullptr, 0U, packet.pcm16);
            ++concealed_;
        }
        if (copied != 0U) {
            decode(primary + packet.primaryBytes, packet.previousBytes, packet.pcm16);
            ++recovered_;
        }
    }
    decode(primary, packet.primaryBytes, packet.pcm16);
    next_ = packet.seq + 1U;
}

void SoundDecoder::forget() noexcept {
    next_ = 0U;
    hasSkipped_ = false;
    dryBefore_ = buffer_.timesDry();
    if (isReady()) { startOver(); }
}

void SoundDecoder::startOver() noexcept {
    if (channels_ == 6U && msDecoder51_ != nullptr) {
        static_cast<void>(opus_multistream_decoder_ctl(msDecoder51_.get(), OPUS_RESET_STATE));
        return;
    }
    if (channels_ == 8U && msDecoder71_ != nullptr) {
        static_cast<void>(opus_multistream_decoder_ctl(msDecoder71_.get(), OPUS_RESET_STATE));
        return;
    }
    if (decoder_ != nullptr) {
        static_cast<void>(opus_decoder_ctl(decoder_.get(), OPUS_RESET_STATE));
    }
}

void SoundDecoder::decode(const std::uint8_t* packet, std::size_t len, bool pcm16) noexcept {
    if (pcm16) {
        const auto frameBytes = static_cast<std::size_t>(channels_) * sizeof(std::int16_t);
        const auto expectedBytes = static_cast<std::size_t>(kSoundPacketFrames) * frameBytes;
        if (packet == nullptr || len < frameBytes) {
            std::memset(samples_.data(), 0, expectedBytes);
            add(samples_, kSoundPacketFrames);
            return;
        }
        const auto frames = static_cast<std::uint32_t>(
            std::min<std::size_t>(len / frameBytes, kMaxOpusDecodeFrames));
        std::memcpy(samples_.data(), packet, static_cast<std::size_t>(frames) * frameBytes);
        if (channels_ == 6U || channels_ == 8U) {
            remapVorbisSurroundToWasapi(samples_.data(), frames, channels_);
        }
        add(samples_, frames);
        return;
    }

    // For PLC (packet == nullptr), decode one nominal 5 ms frame; for real Opus
    // packets, accept any valid Opus frame duration up to 20 ms (960 frames).
    const int maxFrames = packet == nullptr ? static_cast<int>(kSoundPacketFrames)
                                            : static_cast<int>(kMaxOpusDecodeFrames);
    int frames = 0;
    if (channels_ == 6U && msDecoder51_ != nullptr) {
        frames = opus_multistream_decode(msDecoder51_.get(), packet, static_cast<opus_int32>(len),
                                         samples_.data(), maxFrames, 0);
    } else if (channels_ == 8U && msDecoder71_ != nullptr) {
        frames = opus_multistream_decode(msDecoder71_.get(), packet, static_cast<opus_int32>(len),
                                         samples_.data(), maxFrames, 0);
    } else {
        frames = opus_decode(decoder_.get(), packet, static_cast<opus_int32>(len), samples_.data(),
                             maxFrames, 0);
    }
    if (frames > 0 && frames <= static_cast<int>(kMaxOpusDecodeFrames)) {
        add(samples_, static_cast<std::uint32_t>(frames));
    }
}

void SoundDecoder::add(Samples& samples, std::uint32_t frameCount) noexcept {
    if (frameCount == 0U) { return; }
    if (buffer_.waitingFrames() >= depth_ + kSpareFrames) {
        if (!hasSkipped_) { skippedSamples_ = samples; }
        hasSkipped_ = true;
        ++skipped_;
        return;
    }
    if (hasSkipped_) {
        hasSkipped_ = false;
        const std::size_t ch = channels_;
        const std::size_t blendFrames = std::min<std::size_t>(kJoinFrames, frameCount);
        for (std::size_t i = 0; i < blendFrames * ch; ++i) {
            const auto in = static_cast<std::int32_t>(i / ch);
            const auto whole = static_cast<std::int32_t>(blendFrames);
            const std::int32_t mixed = (samples[i] * in) + (skippedSamples_[i] * (whole - in));
            samples[i] = static_cast<std::int16_t>(mixed / whole);
        }
    }
    buffer_.add(samples.data(), frameCount);
}

void SoundDecoder::adapt(const SoundPacket& packet) noexcept {
    const std::uint32_t dry = buffer_.timesDry();
    const bool ranDry = dry != dryBefore_;
    const bool paused = next_ == 0U || (packet.sendTimeUs - lastSendUs_) >= kPauseUs;
    dryBefore_ = dry;
    lastSendUs_ = packet.sendTimeUs;
    if (ranDry && !paused) {
        steady_ = 0U;
        setDepth(depth_ + kSoundPacketFrames);
        return;
    }
    if (++steady_ < kSteadyPackets) { return; }
    steady_ = 0U;
    setDepth(depth_ - kSoundPacketFrames);
}

void SoundDecoder::setDepth(std::uint32_t frames) noexcept {
    depth_ =
        std::clamp(frames, leastDepth_, std::max(leastDepth_, PlaybackBuffer::kMaxDepthFrames));
    buffer_.want(depth_);
}

void SoundDecoder::setLeastDepth(std::uint32_t frames) noexcept {
    leastDepth_ = std::max(frames, PlaybackBuffer::kMinDepthFrames);
    setDepth(std::max(depth_, leastDepth_));
}

} // namespace dish::screen
