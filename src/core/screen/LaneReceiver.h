// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Protocol 6 media lane receiver state machine: handles PING/PONG, PROBE/PROBE_ACK,
// VIDEO/AUDIO/IDLE/END, M7 decode10us & BEHIND reporting, and M8 echoArrivalUs &
// 10 s WindowedMinimum late-path reporting. Pure Qt-free, zero per-packet heap allocs.

#pragma once

#include "core/screen/FrameStore.h"
#include "core/screen/MediaCrypto.h"
#include "core/screen/ReplayWindow.h"
#include "core/screen/ScreenWire.h"
#include "core/screen/StreamClock.h"
#include "core/screen/ViewerLink.h"
#include "core/screen/WindowedMinimum.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace dish::screen {

struct StreamOffer {
    std::uint32_t streamId = 0;
    MediaCipher cipher = MediaCipher::ChaCha20Poly1305;
    std::uint32_t maxFrameBytes = 0; // 0 for sound-only stream
    std::uint32_t reportEveryFrames = 1;
    std::uint32_t fps = 60; // used to compute M8 late-path threshold (max(1/fps, 10 ms))
    bool hdr10 = false;     // true when negotiated stream is 10-bit PQ BT.2020 HDR10
    std::uint8_t audioChannels = kSoundChannels; // negotiated 2 / 6 / 8 channel layout
};

struct LanePort {
    void* context = nullptr;
    void (*send)(void* context, const std::uint8_t* datagram, std::size_t len) noexcept = nullptr;
    void (*frameReady)(void* context) noexcept = nullptr;
    void (*soundReady)(void* context) noexcept = nullptr;
};

class LaneReceiver {
  public:
    static constexpr std::uint64_t kOpeningPingUs = 50'000ULL;
    static constexpr std::uint64_t kPingUs = 1'000'000ULL;
    static constexpr std::uint64_t kReportFloorUs = 100'000ULL;
    static constexpr std::uint64_t kLateMinUs = 10'000ULL;

    LaneReceiver(const StreamOffer& offer, const StreamKeys& keys, DecoderLink& decoder,
                 SoundLink& sound, ViewerCounters& counters, const LanePort& port);

    LaneReceiver(const LaneReceiver&) = delete;
    LaneReceiver& operator=(const LaneReceiver&) = delete;

    bool isArmed() const noexcept { return armed_; }
    bool isEnded() const noexcept { return ended_; }
    bool isPathLate() const noexcept { return pathLate_; }

    // Lock-free live FPS update when Fast Path 2 changes refresh rate on the
    // active stream without resetting stream.id. Updates frameIntervalUs_ and
    // lateThresholdUs_ on the MediaReceive thread.
    void setTargetFps(std::uint32_t fps) noexcept {
        targetFps_.store(fps, std::memory_order_release);
    }
    // Lock-free live audio channel update when control plane confirms a
    // 2.0 <-> 5.1 <-> 7.1 switch (fallback when AudioHeader bits 2..3 are 0).
    void setAudioChannels(std::uint8_t channels) noexcept {
        const std::uint8_t norm = (channels == 6U || channels == 8U)
                                      ? channels
                                      : static_cast<std::uint8_t>(kSoundChannels);
        audioChannels_.store(norm, std::memory_order_release);
    }
    std::uint8_t audioChannels() const noexcept {
        return audioChannels_.load(std::memory_order_acquire);
    }
    std::uint64_t frameIntervalUs() const noexcept { return frameIntervalUs_; }
    std::uint64_t lateThresholdUs() const noexcept { return lateThresholdUs_; }

    // Processes one sealed datagram in place on the MediaReceive thread.
    void onDatagram(std::uint8_t* datagram, std::size_t len, std::uint64_t nowUs) noexcept;

    // Advances timers, drains decoder feedback, and sends due PING / REPORT datagrams.
    void settle(std::uint64_t nowUs) noexcept;

    // Next monotonic deadline in stream microseconds (UINT64_MAX when ended).
    std::uint64_t deadlineUs() const noexcept;

  private:
    static constexpr std::size_t kBuckets = 10;
    static constexpr std::uint64_t kBucketUs = 100'000ULL;

    void echo(std::uint32_t sendTimeUs, std::uint64_t nowUs) noexcept;
    void syncTargetFps() noexcept;
    void onVideo(const std::uint8_t* inner, std::size_t len, std::uint64_t nowUs) noexcept;
    void onAudio(const std::uint8_t* inner, std::size_t len, std::uint64_t nowUs) noexcept;
    void onIdle(const std::uint8_t* inner, std::size_t len, std::uint64_t nowUs) noexcept;
    void onProbe(const std::uint8_t* inner, std::size_t len, std::size_t datagramBytes) noexcept;
    void onPong(const std::uint8_t* inner, std::size_t len, std::uint64_t nowUs) noexcept;
    void onEnd(const std::uint8_t* inner, std::size_t len) noexcept;
    void onCursor(const std::uint8_t* inner, std::size_t len) noexcept;
    void updateLossCounter() noexcept;

    void handOverReady() noexcept;
    void takeFromDecoder() noexcept;
    void noteTheDecoder() noexcept;
    bool wantsKeyframe() const noexcept;
    bool mayReportGaps() const noexcept;
    void noteDecoded(const DecodedFrame& decoded) noexcept;
    void rollBuckets(std::uint64_t nowUs) noexcept;
    void sendPing(std::uint64_t nowUs) noexcept;
    void fillTimings(Report& report) const noexcept;
    void sendReport(std::uint64_t nowUs) noexcept;
    void send(const std::uint8_t* inner, std::size_t len) noexcept;

    DecoderLink& decoder_;
    SoundLink& sound_;
    ViewerCounters& counters_;
    LanePort port_;
    FrameStore frames_;
    bool hasPicture_ = false;
    std::atomic<std::uint8_t> audioChannels_{static_cast<std::uint8_t>(kSoundChannels)};
    std::uint8_t lastAudioChannels_ = static_cast<std::uint8_t>(kSoundChannels);
    std::uint32_t reportEveryFrames_ = 1U;
    std::atomic<std::uint32_t> targetFps_{60U};
    std::uint32_t appliedFps_ = 60U;
    std::uint64_t frameIntervalUs_ = 16'667ULL;
    std::uint64_t lateThresholdUs_ = 16'667ULL;

    MediaSeal up_;
    MediaSeal down_;
    bool armed_ = false;
    bool ended_ = false;

    ReplayWindow window_;
    ClockOffset offset_;
    WindowedMinimum delayWindow_;
    bool hasDelayOrigin_ = false;
    std::uint32_t delayOrigin_ = 0U;
    bool hasPrevTransit_ = false;
    std::uint32_t prevTransitDiff_ = 0U;
    std::uint64_t jitterQ4_ = 0ULL;
    bool pathLate_ = false;

    std::uint64_t nextPacket_ = 0ULL;
    std::uint32_t nextPing_ = 1U;
    std::uint32_t received_ = 0U;
    std::uint64_t totalReceived_ = 0ULL;

    bool hasEcho_ = false;
    std::uint32_t echoSendTimeUs_ = 0U;
    std::uint64_t echoAcceptedUs_ = 0ULL;

    std::uint32_t ackFrame_ = 0U;
    std::uint32_t ackMask_ = 0U;
    std::uint16_t pipelineUs_ = 0U;
    std::uint16_t decode10us_ = 0U;
    bool behind_ = false;
    bool takesKeyframe_ = true;

    bool reportNow_ = false;
    std::uint64_t completedAtReport_ = 0ULL;
    std::uint64_t lastReportUs_ = 0ULL;
    std::uint64_t nextPingUs_ = 0ULL;
    std::uint64_t nextReportUs_ = kReportFloorUs;
    std::uint64_t nextBucketUs_ = kBucketUs;

    std::size_t bucket_ = 0U;
    std::array<std::uint64_t, kBuckets> bucketBytes_{};
    std::array<std::uint64_t, kBuckets> bucketShown_{};
    std::array<std::uint64_t, kBuckets> bucketHighest_{};
    std::array<std::uint64_t, kBuckets> bucketReceivedSnap_{};

    std::array<std::uint8_t, kMediaInnerMaxBytes> inner_{};
    std::array<std::uint8_t, kMediaDatagramMaxBytes> outgoing_{};
};

} // namespace dish::screen
