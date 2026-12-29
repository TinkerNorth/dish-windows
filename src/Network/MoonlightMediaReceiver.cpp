// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Network/MoonlightMediaReceiver.h"

#include "core/moonlight/MoonlightControl.h"
#include "source/system/ThreadPriority.h"

#include <algorithm>
#include <cstring>

namespace dish::net {

namespace {

constexpr std::uint64_t kPingIntervalUs = 500'000ULL;
constexpr std::uint32_t kSoundIdleSleepMs = 50U;

} // namespace

MoonlightMediaReceiver::MoonlightMediaReceiver() = default;

MoonlightMediaReceiver::~MoonlightMediaReceiver() { stop(); }

bool MoonlightMediaReceiver::start(const MoonlightMediaConfig& config,
                                   std::shared_ptr<MoonlightControlChannel> control,
                                   source::screen::ScreenVideoSink* externalVideoSink) {
    stop();
    config_ = config;
    control_ = std::move(control);
    activeVideoSink_ = externalVideoSink != nullptr ? externalVideoSink : &ownedVideoSink_;
    counters_.reset();

    videoHost_ =
        source::screen::ScreenMediaSocket::parseIpv4(config_.hostIp.c_str(), config_.videoPort);
    audioHost_ =
        source::screen::ScreenMediaSocket::parseIpv4(config_.hostIp.c_str(), config_.audioPort);

    if (videoHost_.valid() && !videoSock_.open()) { return false; }
    if (audioHost_.valid() && !audioSock_.open()) {
        videoSock_.close();
        return false;
    }

    if (config_.decodeMedia && videoHost_.valid()) {
        counters_.hdr10Active.store(config_.hdr10, std::memory_order_release);
        videoStream_ = std::make_unique<moonlight::MoonlightVideoStream>(decoderLink_, counters_);
        if (config_.encryptVideo) {
            static_cast<void>(videoStream_->armEncryption(config_.rikey, config_.rikeyId));
        }
        videoDecoder_ = std::make_unique<source::screen::ScreenVideoDecoder>(
            config_.videoCodec, decoderLink_, counters_, clock_, *activeVideoSink_, decoderLadder_,
            config_.hdr10);
        videoStream_->setFrameReadyCallback(videoDecoder_.get(), [](void* ctx) noexcept {
            static_cast<source::screen::ScreenVideoDecoder*>(ctx)->wake();
        });
        videoDecoder_->start(
            this, [](void* ctx) { static_cast<MoonlightMediaReceiver*>(ctx)->videoSock_.wake(); });
    }

    if (config_.decodeMedia && audioHost_.valid()) {
        audioStream_ =
            std::make_unique<moonlight::MoonlightAudioStream>(soundLink_, config_.audioChannels);
        if (config_.encryptAudio) {
            static_cast<void>(audioStream_->armEncryption(config_.rikey, config_.rikeyId));
        }
        audioStream_->setSoundReadyCallback(this, [](void* ctx) noexcept {
            static_cast<MoonlightMediaReceiver*>(ctx)->soundWake_.notify();
        });
        playbackBuffer_.setChannels(config_.audioChannels);
        soundDecoder_ = std::make_unique<screen::SoundDecoder>(playbackBuffer_);
        soundDecoder_->setChannels(config_.audioChannels);
        audioOutput_ = std::make_unique<source::screen::ScreenAudioOutput>(
            playbackBuffer_,
            [this](source::screen::ScreenAudioOutput::StopCause) {
                soundOn_.store(false, std::memory_order_release);
            },
            source::screen::ScreenAudioOutput::EndpointLossPolicy::AlwaysRecover);
        if (audioOutput_->start()) { audioOutput_->setPlaying(soundOn_.load()); }
    }

    stopping_.store(false, std::memory_order_release);
    running_.store(true, std::memory_order_release);

    if (videoHost_.valid()) {
        videoSock_.attachHostQos(videoHost_);
        videoThread_ = std::thread([this] { videoRxLoop(); });
    }
    if (audioHost_.valid()) {
        audioSock_.attachHostQos(audioHost_);
        audioThread_ = std::thread([this] { audioRxLoop(); });
    }
    if (soundDecoder_ != nullptr) {
        soundThread_ = std::thread([this] { soundDecodeLoop(); });
    }
    return true;
}

void MoonlightMediaReceiver::stop() noexcept {
    stopping_.store(true, std::memory_order_seq_cst);
    running_.store(false, std::memory_order_release);
    videoSock_.wake();
    audioSock_.wake();
    soundWake_.notify();

    if (videoThread_.joinable()) { videoThread_.join(); }
    if (audioThread_.joinable()) { audioThread_.join(); }
    if (soundThread_.joinable()) { soundThread_.join(); }

    if (videoDecoder_ != nullptr) {
        videoDecoder_->stop();
        videoDecoder_.reset();
    }
    if (audioOutput_ != nullptr) {
        audioOutput_->stop();
        audioOutput_.reset();
    }
    soundDecoder_.reset();
    videoStream_.reset();
    audioStream_.reset();

    videoSock_.detachHostQos();
    audioSock_.detachHostQos();
    videoSock_.close();
    audioSock_.close();
    if (activeVideoSink_ != nullptr) { activeVideoSink_->clear(); }
    control_.reset();
}

void MoonlightMediaReceiver::setSoundEnabled(bool on) noexcept {
    soundOn_.store(on, std::memory_order_release);
    if (audioOutput_ != nullptr) { audioOutput_->setPlaying(on); }
    soundWake_.notify();
}

void MoonlightMediaReceiver::setHdr10Active(bool hdr10) noexcept {
    setHdrMode(hdr10, screen::Hdr10MasteringMetadata{});
}

void MoonlightMediaReceiver::setHdrMode(bool hdr10,
                                        const screen::Hdr10MasteringMetadata& metadata) noexcept {
    counters_.hdr10Active.store(hdr10, std::memory_order_release);
    if (videoDecoder_ != nullptr) { videoDecoder_->setHostHdr10(hdr10); }
    if (activeVideoSink_ != nullptr) {
        activeVideoSink_->setHdrMetadata(hdr10 ? metadata : screen::Hdr10MasteringMetadata{});
    }
}

void MoonlightMediaReceiver::videoRxLoop() {
    const thread::ScopedThreadRole role(thread::ThreadRole::MediaReceive);
    const source::ScopedThreadPriority priority(thread::ThreadRole::MediaReceive);

    source::screen::DatagramBatch batch;
    std::array<std::uint8_t, moonlight::kRtpPingMaxBytes> pingBuf{};
    std::uint64_t nextPingUs = 0ULL;
    std::uint32_t pingSeq = 0U;

    // DESK-EDGE-20: 1-second rolling 10 x 100 ms atomic accumulator for Moonlight
    // Telemetry HUD bitrate and rendered FPS (0 locks, 0 heap allocations).
    constexpr std::size_t kTelemetryBuckets = 10U;
    constexpr std::uint64_t kTelemetryBucketUs = 100'000ULL;
    std::array<std::uint64_t, kTelemetryBuckets> bucketBytes{};
    std::array<std::uint64_t, kTelemetryBuckets> bucketShown{};
    std::size_t bucketIdx = 0U;
    std::uint64_t nextBucketUs = clock_.nowUs() + kTelemetryBucketUs;

    while (!stopping_.load(std::memory_order_seq_cst)) {
        const std::uint64_t nowUs = clock_.nowUs();
        if (nowUs >= nextPingUs) {
            const std::size_t pingLen = moonlight::encodeRtpPingInto(
                config_.videoPingPayload, ++pingSeq, pingBuf.data(), pingBuf.size());
            if (pingLen > 0U) { videoSock_.sendTo(videoHost_, pingBuf.data(), pingLen); }
            nextPingUs = nowUs + kPingIntervalUs;
        }

        const std::size_t count = videoSock_.receiveBatch(batch);
        for (std::size_t i = 0U; i < count; ++i) {
            if (!(batch.sender(i) == videoHost_)) { continue; }
            if (videoStream_ == nullptr) { continue; }
            const std::size_t pktLen = batch.length(i);
            bucketBytes[bucketIdx] += pktLen;
            moonlight::VideoFeedbackAction fb{};
            videoStream_->onDatagram(batch.bytes(i), pktLen, clock_.nowUs(), fb);
            if (control_ != nullptr && control_->isConnected()) {
                if (fb.sendFecStatus) { control_->sendFrameFecStatus(fb.fecStatus); }
                if (fb.invalidateRefFrames) {
                    control_->sendInvalidateRefFrames(fb.rfiFirstFrame, fb.rfiLastFrame);
                } else if (fb.requestIdr) {
                    control_->sendRequestIdrFrame();
                }
            }
        }

        // Drain decoder telemetry feedback so decoderLink_.decoded never stalls.
        screen::DecodedFrame decoded{};
        while (decoderLink_.decoded.tryPop(decoded)) {
            if (decoded.shown) {
                counters_.framesShown.fetch_add(1ULL, std::memory_order_relaxed);
                ++bucketShown[bucketIdx];
            } else {
                counters_.framesDropped.fetch_add(1ULL, std::memory_order_relaxed);
            }
        }

        const std::uint64_t bucketNowUs = clock_.nowUs();
        if (bucketNowUs >= nextBucketUs) {
            std::uint64_t totalBytes = 0ULL;
            std::uint64_t totalShown = 0ULL;
            for (std::size_t b = 0U; b < kTelemetryBuckets; ++b) {
                totalBytes += bucketBytes[b];
                totalShown += bucketShown[b];
            }
            counters_.bitsPerSecond.store(totalBytes * 8ULL, std::memory_order_relaxed);
            counters_.shownPerSecond.store(totalShown, std::memory_order_relaxed);
            for (std::size_t rolled = 0U; bucketNowUs >= nextBucketUs; ++rolled) {
                if (rolled == kTelemetryBuckets) {
                    bucketBytes.fill(0ULL);
                    bucketShown.fill(0ULL);
                    nextBucketUs = bucketNowUs + kTelemetryBucketUs;
                    break;
                }
                bucketIdx = (bucketIdx + 1U) % kTelemetryBuckets;
                bucketBytes[bucketIdx] = 0ULL;
                bucketShown[bucketIdx] = 0ULL;
                nextBucketUs += kTelemetryBucketUs;
            }
        }
        counters_.decode10us.store(decoderLink_.decode10us.load(std::memory_order_relaxed),
                                   std::memory_order_relaxed);
        counters_.behind.store(decoderLink_.behind.load(std::memory_order_relaxed),
                               std::memory_order_relaxed);
        if (videoStream_ != nullptr) { videoStream_->reclaimDecoderSlots(); }
        if (stopping_.load(std::memory_order_seq_cst)) { break; }
        const std::uint64_t afterUs = clock_.nowUs();
        const std::uint64_t waitUs = nextPingUs > afterUs ? (nextPingUs - afterUs) : 0ULL;
        videoSock_.wait(std::min<std::uint64_t>(waitUs, 10'000ULL));
    }
}

void MoonlightMediaReceiver::audioRxLoop() {
    const thread::ScopedThreadRole role(thread::ThreadRole::MediaReceive);
    const source::ScopedThreadPriority priority(thread::ThreadRole::MediaReceive);

    source::screen::DatagramBatch batch;
    std::array<std::uint8_t, moonlight::kRtpPingMaxBytes> pingBuf{};
    std::uint64_t nextPingUs = 0ULL;
    std::uint32_t pingSeq = 0U;

    while (!stopping_.load(std::memory_order_seq_cst)) {
        const std::uint64_t nowUs = clock_.nowUs();
        if (nowUs >= nextPingUs) {
            const std::size_t pingLen = moonlight::encodeRtpPingInto(
                config_.audioPingPayload, ++pingSeq, pingBuf.data(), pingBuf.size());
            if (pingLen > 0U) { audioSock_.sendTo(audioHost_, pingBuf.data(), pingLen); }
            nextPingUs = nowUs + kPingIntervalUs;
        }

        const std::size_t count = audioSock_.receiveBatch(batch);
        for (std::size_t i = 0U; i < count; ++i) {
            if (!(batch.sender(i) == audioHost_)) { continue; }
            if (audioStream_ != nullptr) {
                audioStream_->onDatagram(batch.bytes(i), batch.length(i), clock_.nowUs());
            }
        }
        if (stopping_.load(std::memory_order_seq_cst)) { break; }
        const std::uint64_t afterUs = clock_.nowUs();
        const std::uint64_t waitUs = nextPingUs > afterUs ? (nextPingUs - afterUs) : 0ULL;
        audioSock_.wait(std::min<std::uint64_t>(waitUs, 10'000ULL));
    }
}

void MoonlightMediaReceiver::soundDecodeLoop() {
    const thread::ScopedThreadRole role(thread::ThreadRole::MediaAudio);
    const source::ScopedThreadPriority priority(thread::ThreadRole::MediaAudio);

    while (!stopping_.load(std::memory_order_seq_cst)) {
        const bool isOn = soundOn_.load(std::memory_order_acquire);
        screen::SoundPacket pkt{};
        while (soundLink_.packets.tryPop(pkt)) {
            if (isOn && soundDecoder_ != nullptr) { soundDecoder_->take(pkt); }
        }
        soundWake_.sleepUnlessFor(
            [this] {
                return stopping_.load(std::memory_order_seq_cst) || !soundLink_.packets.empty();
            },
            kSoundIdleSleepMs);
    }
}

} // namespace dish::net
