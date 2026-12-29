// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/screen/LaneReceiver.h"

#include "core/Bits.h"
#include "core/screen/ScreenTelemetry.h"

#include <algorithm>
#include <cstring>
#include <limits>

namespace dish::screen {

namespace {

constexpr auto kRelaxed = std::memory_order_relaxed;
constexpr std::uint64_t kBitsPerByte = 8ULL;
constexpr std::uint32_t kAckMaskBits = 32U;

} // namespace

LaneReceiver::LaneReceiver(const StreamOffer& offer, const StreamKeys& keys, DecoderLink& decoder,
                           SoundLink& sound, ViewerCounters& counters, const LanePort& port)
    : decoder_(decoder), sound_(sound), counters_(counters), port_(port),
      frames_(offer.maxFrameBytes), hasPicture_(offer.maxFrameBytes != 0U),
      audioChannels_((offer.audioChannels == 6U || offer.audioChannels == 8U)
                         ? offer.audioChannels
                         : static_cast<std::uint8_t>(kSoundChannels)),
      lastAudioChannels_(audioChannels_.load(std::memory_order_relaxed)),
      reportEveryFrames_(std::max(offer.reportEveryFrames, 1U)),
      targetFps_(offer.fps > 0U ? offer.fps : 60U), appliedFps_(offer.fps > 0U ? offer.fps : 60U),
      frameIntervalUs_(offer.fps > 0U ? (1'000'000ULL / offer.fps) : 16'667ULL),
      lateThresholdUs_(std::max(frameIntervalUs_, kLateMinUs)) {
    armed_ = up_.arm(offer.cipher, keys.up, offer.streamId) &&
             down_.arm(offer.cipher, keys.down, offer.streamId);
    counters_.hdr10Active.store(offer.hdr10, kRelaxed);
}

void LaneReceiver::onDatagram(std::uint8_t* datagram, std::size_t len,
                              std::uint64_t nowUs) noexcept {
    std::uint64_t number = 0ULL;
    if (ended_ || !armed_ || !down_.readHeader(datagram, len, number) ||
        !window_.mayAccept(number)) {
        return;
    }
    const std::uint8_t* inner = nullptr;
    std::size_t innerLen = 0U;
    if (!down_.open(datagram, len, inner, innerLen)) { return; }
    const bool isFirstPacket = !window_.any();
    window_.accept(number);
    ++received_;
    ++totalReceived_;
    if (isFirstPacket) {
        reportNow_ = true;
        nextPingUs_ = std::max(nextPingUs_, nowUs + kPingUs);
        bucketHighest_.fill(number);
        bucketReceivedSnap_.fill(totalReceived_);
    }
    bucketBytes_[bucket_] += len;
    counters_.heardUs.store(nowUs, kRelaxed);

    switch (inner[0]) {
    case kKindVideo:
        onVideo(inner, innerLen, nowUs);
        break;
    case kKindAudio:
        onAudio(inner, innerLen, nowUs);
        break;
    case kKindProbe:
        onProbe(inner, innerLen, len);
        break;
    case kKindPong:
        onPong(inner, innerLen, nowUs);
        break;
    case kKindIdle:
        onIdle(inner, innerLen, nowUs);
        break;
    case kKindEnd:
        onEnd(inner, innerLen);
        break;
    case kKindCursor:
        onCursor(inner, innerLen);
        break;
    default:
        break;
    }
}

void LaneReceiver::syncTargetFps() noexcept {
    const std::uint32_t fps = targetFps_.load(std::memory_order_acquire);
    if (fps == appliedFps_) { return; }
    appliedFps_ = fps;
    frameIntervalUs_ = fps > 0U ? (1'000'000ULL / fps) : 16'667ULL;
    lateThresholdUs_ = std::max(frameIntervalUs_, kLateMinUs);
}

void LaneReceiver::echo(std::uint32_t sendTimeUs, std::uint64_t nowUs) noexcept {
    syncTargetFps();
    echoSendTimeUs_ = sendTimeUs;
    echoAcceptedUs_ = nowUs;
    hasEcho_ = true;

    // Inter-arrival jitter estimate (RFC 3550 fixed-point Q4, zero floats).
    const std::uint32_t rawDiff = bits::low32(nowUs) - sendTimeUs;
    if (!hasPrevTransit_) {
        hasPrevTransit_ = true;
        prevTransitDiff_ = rawDiff;
    } else {
        const std::int32_t transitDelta = clockDiff32(rawDiff, prevTransitDiff_);
        prevTransitDiff_ = rawDiff;
        const std::uint64_t absDelta =
            transitDelta < 0 ? static_cast<std::uint64_t>(-static_cast<std::int64_t>(transitDelta))
                             : static_cast<std::uint64_t>(transitDelta);
        jitterQ4_ = jitterQ4_ - (jitterQ4_ >> 4U) + absDelta;
        const std::uint64_t jitterUs =
            std::min<std::uint64_t>(jitterQ4_ >> 4U, std::numeric_limits<std::uint32_t>::max());
        counters_.jitterUs.store(static_cast<std::uint32_t>(jitterUs), kRelaxed);
    }

    if (!hasPicture_) { return; }
    // M8: arrival - sendTimeUs relative to the initial offset, tracked against the
    // 10 s sliding minimum so 32-bit stream clocks wrap safely.
    if (!hasDelayOrigin_) {
        hasDelayOrigin_ = true;
        delayOrigin_ = rawDiff;
    }
    const auto delayUs = static_cast<std::int64_t>(clockDiff32(rawDiff, delayOrigin_));
    delayWindow_.add(delayUs, nowUs);
    const auto minDelay = delayWindow_.value(nowUs);
    const std::uint64_t lateUs = (minDelay.has_value() && delayUs > *minDelay)
                                     ? static_cast<std::uint64_t>(delayUs - *minDelay)
                                     : 0ULL;
    const bool isLate = lateUs > lateThresholdUs_;
    if (isLate) {
        if (!pathLate_) {
            pathLate_ = true;
            reportNow_ = true;
        } else if (nowUs >= lastReportUs_ + frameIntervalUs_) {
            reportNow_ = true;
        }
    } else if (pathLate_) {
        pathLate_ = false;
        reportNow_ = true;
    }
    counters_.pathLate.store(pathLate_, kRelaxed);
}

void LaneReceiver::onVideo(const std::uint8_t* inner, std::size_t len,
                           std::uint64_t nowUs) noexcept {
    VideoHeader header{};
    const std::uint8_t* shard = nullptr;
    std::size_t shardLen = 0U;
    if (!decodeVideo(inner, len, header, shard, shardLen)) { return; }
    echo(header.sendTimeUs, nowUs);
    counters_.cannotCapture.store(false, kRelaxed);
    counters_.hdr10Active.store(header.hdr10, kRelaxed);
    counters_.chroma444Active.store(header.chroma444, kRelaxed);
    const std::uint32_t capUs = static_cast<std::uint32_t>(header.capture10us) * 10U;
    const std::uint32_t encUs = static_cast<std::uint32_t>(header.encode10us) * 10U;
    counters_.captureUs.store(capUs, kRelaxed);
    counters_.encodeUs.store(encUs, kRelaxed);
    counters_.hostQueueUs.store(computeHostQueueUs(header.captureAgeUs, capUs, encUs), kRelaxed);
    if (frames_.place(header, shard, shardLen, nowUs) != Placed::Completed) { return; }
    handOverReady();
    if (pathLate_ || (frames_.completed() - completedAtReport_) >= reportEveryFrames_) {
        reportNow_ = true;
    }
}

void LaneReceiver::handOverReady() noexcept {
    ReadyFrame ready{};
    bool any = false;
    while (frames_.nextReady(ready)) {
        if (decoder_.ready.push(ready)) { any = true; }
    }
    if (any && port_.frameReady != nullptr) { port_.frameReady(port_.context); }
}

void LaneReceiver::onAudio(const std::uint8_t* inner, std::size_t len,
                           std::uint64_t nowUs) noexcept {
    AudioHeader audio{};
    if (!decodeAudio(inner, len, audio)) { return; }
    echo(audio.sendTimeUs, nowUs);
    SoundPacket* const slot = sound_.packets.claim();
    if (slot == nullptr) { return; }
    const std::uint8_t fallbackCh = audioChannels_.load(std::memory_order_acquire);
    const std::uint8_t pktCh = audioChannelsFromFlags(audio.flags, fallbackCh);
    const bool layoutChanged = pktCh != lastAudioChannels_;
    lastAudioChannels_ = pktCh;
    // ERR-WIRE-20: never forward cross-channel REDUNDANT payload into the new layout's decoder.
    const std::size_t prevBytes = layoutChanged ? 0U : audio.previousBytes;
    slot->seq = audio.seq;
    slot->sendTimeUs = audio.sendTimeUs;
    slot->primaryBytes = static_cast<std::uint16_t>(audio.primaryBytes);
    slot->previousBytes = static_cast<std::uint16_t>(prevBytes);
    slot->channels = pktCh;
    slot->pcm16 = audio.pcm16;
    std::memcpy(slot->bytes.data(), audio.primary, audio.primaryBytes);
    if (prevBytes > 0U && audio.previous != nullptr) {
        std::memcpy(slot->bytes.data() + audio.primaryBytes, audio.previous, prevBytes);
    }
    sound_.packets.publish();
    if (port_.soundReady != nullptr) { port_.soundReady(port_.context); }
}

void LaneReceiver::onIdle(const std::uint8_t* inner, std::size_t len,
                          std::uint64_t nowUs) noexcept {
    Idle idle{};
    if (!decodeIdle(inner, len, idle)) { return; }
    echo(idle.sendTimeUs, nowUs);
    counters_.cannotCapture.store(idle.cannotCapture, kRelaxed);
    if (hasPicture_) { frames_.sawIdle(idle.newestFrame, nowUs); }
}

void LaneReceiver::onProbe(const std::uint8_t* inner, std::size_t len,
                           std::size_t datagramBytes) noexcept {
    Probe probe{};
    if (!decodeProbe(inner, len, probe)) { return; }
    send(inner_.data(),
         encodeProbeAck(inner_.data(), probe, static_cast<std::uint16_t>(datagramBytes)));
}

void LaneReceiver::onPong(const std::uint8_t* inner, std::size_t len,
                          std::uint64_t nowUs) noexcept {
    Pong pong{};
    if (!decodePong(inner, len, pong)) { return; }
    offset_.take(pong, nowUs);
    if (offset_.isKnown()) { counters_.roundTripUs.store(offset_.latestRoundTripUs(), kRelaxed); }
}

void LaneReceiver::onEnd(const std::uint8_t* inner, std::size_t len) noexcept {
    std::uint8_t reason = 0U;
    if (!decodeEnd(inner, len, reason)) { return; }
    ended_ = true;
    counters_.endReason.store(reason, kRelaxed);
    counters_.ended.store(true, std::memory_order_release);
}

void LaneReceiver::onCursor(const std::uint8_t* inner, std::size_t len) noexcept {
    CursorHeader cursor{};
    if (!decodeCursor(inner, len, cursor)) { return; }
    counters_.cursorVisible.store(cursor.visible, kRelaxed);
    counters_.cursorX.store(cursor.x, kRelaxed);
    counters_.cursorY.store(cursor.y, kRelaxed);
    counters_.cursorShapeGen.store(cursor.shapeGen, kRelaxed);
    counters_.cursorIsStandardShape.store(cursor.hasStandardShape, kRelaxed);
    if (cursor.hasStandardShape) {
        counters_.cursorStandardShape.store(cursor.standardShapeId, kRelaxed);
    }
    counters_.cursorHotspotX.store(
        static_cast<std::uint8_t>(std::min<std::uint16_t>(cursor.hotspotX, 255U)), kRelaxed);
    counters_.cursorHotspotY.store(
        static_cast<std::uint8_t>(std::min<std::uint16_t>(cursor.hotspotY, 255U)), kRelaxed);
}

void LaneReceiver::updateLossCounter() noexcept {
    if (!window_.any()) { return; }
    const std::size_t oldest = (bucket_ + 1U) % kBuckets;
    const std::uint64_t highest = window_.highest();
    const std::uint64_t baseHighest = bucketHighest_[oldest];
    if (highest <= baseHighest) { return; }
    const std::uint64_t expected = highest - baseHighest;
    const std::uint64_t recvd = totalReceived_ > bucketReceivedSnap_[oldest]
                                    ? (totalReceived_ - bucketReceivedSnap_[oldest])
                                    : 0ULL;
    const std::uint64_t lost = expected > recvd ? (expected - recvd) : 0ULL;
    const std::uint64_t ppm =
        std::min<std::uint64_t>(1'000'000ULL, (lost * 1'000'000ULL) / expected);
    counters_.lossPerMillion.store(static_cast<std::int32_t>(ppm), kRelaxed);
}

void LaneReceiver::takeFromDecoder() noexcept {
    std::uint8_t slot = 0U;
    while (decoder_.givenBack.pop(slot)) { frames_.giveBack(slot); }
    DecodedFrame decoded{};
    bool hasLeft = false;
    while (decoder_.decoded.pop(decoded)) {
        noteDecoded(decoded);
        hasLeft = true;
    }
    const bool wasBehind = behind_;
    behind_ = decoder_.behind.load(std::memory_order_acquire);
    decode10us_ = decoder_.decode10us.load(std::memory_order_acquire);
    counters_.behind.store(behind_, kRelaxed);
    counters_.decode10us.store(decode10us_, kRelaxed);
    if (behind_ != wasBehind || (behind_ && hasLeft)) { reportNow_ = true; }
    const std::uint32_t life = decoder_.life.load(std::memory_order_acquire);
    if (life == frames_.life()) { return; }
    const bool wasHolding = !frames_.needsKeyframe();
    frames_.startOver(life);
    if (wasHolding) { reportNow_ = true; }
}

void LaneReceiver::noteTheDecoder() noexcept {
    const bool took = takesKeyframe_;
    takesKeyframe_ = decoder_.takesKeyframe.load(std::memory_order_acquire);
    if (takesKeyframe_ && !took && wantsKeyframe()) { reportNow_ = true; }
}

bool LaneReceiver::wantsKeyframe() const noexcept {
    return hasPicture_ && takesKeyframe_ && frames_.needsKeyframe();
}

bool LaneReceiver::mayReportGaps() const noexcept {
    return takesKeyframe_ || !frames_.needsKeyframe();
}

void LaneReceiver::noteDecoded(const DecodedFrame& decoded) noexcept {
    if (isNewer32(decoded.frame, ackFrame_)) {
        const std::uint32_t step = decoded.frame - ackFrame_;
        ackMask_ = step < kAckMaskBits ? (ackMask_ << step) : 0U;
        if (ackFrame_ != 0U && step <= kAckMaskBits) { ackMask_ |= (1U << (step - 1U)); }
        ackFrame_ = decoded.frame;
    }
    if (!decoded.shown) {
        counters_.framesDropped.fetch_add(1ULL, kRelaxed);
        return;
    }
    counters_.framesShown.fetch_add(1U, kRelaxed);
    ++bucketShown_[bucket_];
    const FrameRecord* const record = frames_.recordOf(decoded.frame);
    if (record == nullptr || decoded.atUs < record->completeUs) { return; }
    pipelineUs_ = saturate16(decoded.atUs - record->completeUs);
    counters_.pipelineUs.store(pipelineUs_, kRelaxed);
    if (!offset_.isKnown()) { return; }
    const std::uint32_t latency = offset_.onHost(decoded.atUs) - record->captureUs;
    const bool isNegative = latency >= 0x80000000U;
    counters_.latencyUs.store(isNegative ? 0U : latency, kRelaxed);
}

void LaneReceiver::settle(std::uint64_t nowUs) noexcept {
    syncTargetFps();
    rollBuckets(nowUs);
    takeFromDecoder();
    noteTheDecoder();
    counters_.framesLost.store(frames_.lost(), kRelaxed);
    counters_.framesRepaired.store(frames_.repaired(), kRelaxed);
    updateLossCounter();
    if (ended_ || !armed_) { return; }
    if (frames_.advanceLate(nowUs) && mayReportGaps()) { reportNow_ = true; }
    if (nowUs >= nextPingUs_) { sendPing(nowUs); }
    if (window_.any() && (reportNow_ || nowUs >= nextReportUs_)) { sendReport(nowUs); }
}

std::uint64_t LaneReceiver::deadlineUs() const noexcept {
    if (ended_) { return UINT64_MAX; }
    std::uint64_t next = std::min(nextPingUs_, frames_.nextLateUs());
    if (window_.any()) { next = std::min({next, nextReportUs_, nextBucketUs_}); }
    return next;
}

void LaneReceiver::rollBuckets(std::uint64_t nowUs) noexcept {
    if (nowUs < nextBucketUs_) { return; }
    std::uint64_t totalBytes = 0ULL;
    for (const std::uint64_t bytes : bucketBytes_) { totalBytes += bytes; }
    counters_.bitsPerSecond.store(totalBytes * kBitsPerByte, kRelaxed);
    std::uint64_t shown = 0ULL;
    for (const std::uint64_t pictures : bucketShown_) { shown += pictures; }
    counters_.shownPerSecond.store(shown, kRelaxed);
    updateLossCounter();
    for (std::size_t rolled = 0; nowUs >= nextBucketUs_; ++rolled) {
        if (rolled == kBuckets) {
            nextBucketUs_ = nowUs + kBucketUs;
            return;
        }
        bucket_ = (bucket_ + 1U) % kBuckets;
        bucketBytes_[bucket_] = 0ULL;
        bucketShown_[bucket_] = 0ULL;
        bucketHighest_[bucket_] = window_.highest();
        bucketReceivedSnap_[bucket_] = totalReceived_;
        nextBucketUs_ += kBucketUs;
    }
}

void LaneReceiver::sendPing(std::uint64_t nowUs) noexcept {
    nextPingUs_ = nowUs + (window_.any() ? kPingUs : kOpeningPingUs);
    send(inner_.data(), encodePing(inner_.data(), nextPing_, nowUs));
    ++nextPing_;
}

void LaneReceiver::fillTimings(Report& report) const noexcept {
    for (std::size_t back = 0; back < kReportMaxTimings; ++back) {
        const FrameRecord* const record = frames_.recent(back);
        if (record == nullptr) { return; }
        report.timings[report.timingCount++] = FrameTiming{
            record->frame,
            bits::low32(record->firstArrivalUs),
            saturate16(record->completeUs - record->firstArrivalUs),
            saturate16(record->packets),
        };
    }
}

void LaneReceiver::sendReport(std::uint64_t nowUs) noexcept {
    Report report{};
    report.needKeyframe = wantsKeyframe();
    report.behind = behind_;
    report.ackFrame = ackFrame_;
    report.ackMask = ackMask_;
    report.highestFrame = frames_.highestFrame();
    report.highestPacket = bits::low32(window_.highest());
    report.receivedPackets = received_;
    if (hasEcho_) {
        report.echoSendTimeUs = echoSendTimeUs_;
        report.echoArrivalUs = bits::low32(echoAcceptedUs_);
        report.holdUs = saturate16(nowUs >= echoAcceptedUs_ ? (nowUs - echoAcceptedUs_) : 0ULL);
    } else {
        report.echoSendTimeUs = 0U;
        report.echoArrivalUs = 0U;
        report.holdUs = kReportFieldSaturated;
    }
    report.maxLossRun =
        saturate16(window_.longestGapSince(bucketHighest_[(bucket_ + 1U) % kBuckets]));
    report.pipelineUs = pipelineUs_;
    report.decode10us = decode10us_;
    fillTimings(report);

    Gap gap{};
    if (mayReportGaps() && frames_.oldestGap(gap)) {
        report.gap = true;
        report.gapFrame = gap.frame;
        report.neededCount = gap.neededCount;
        report.needed = gap.needed;
    }

    reportNow_ = false;
    lastReportUs_ = nowUs;
    nextReportUs_ = nowUs + kReportFloorUs;
    completedAtReport_ = frames_.completed();
    send(inner_.data(), encodeReport(inner_.data(), report));
}

void LaneReceiver::send(const std::uint8_t* inner, std::size_t len) noexcept {
    if (port_.send == nullptr || len == 0U) { return; }
    const std::size_t sealed = up_.seal(nextPacket_, inner, len, outgoing_.data());
    ++nextPacket_;
    if (sealed > 0U) { port_.send(port_.context, outgoing_.data(), sealed); }
}

} // namespace dish::screen
