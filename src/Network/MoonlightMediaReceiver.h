// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Zero-lock native Winsock2 UDP receiver for Moonlight/Sunshine/Apollo/Vibepollo
// RTP video (47998) and audio (48000) streams. Replaces the old GUI-thread
// QUdpSocket discard stub: sends 500 ms X-SS-Ping-Payload NAT hole-punch pings,
// runs MoonlightVideoStream -> ScreenVideoDecoder -> ScreenVideoSink and
// MoonlightAudioStream -> SoundDecoder -> ScreenAudioOutput (with adaptive PI
// drift resampling & 5.1/7.1 surround), and reports 0x5502 FEC/LTR + 0x0302 IDR
// + 0x0301 RFI feedback over MoonlightControlChannel.

#pragma once

#include "Network/MoonlightControlChannel.h"
#include "core/moonlight/MoonlightAudioStream.h"
#include "core/moonlight/MoonlightVideoStream.h"
#include "core/screen/PlaybackBuffer.h"
#include "core/screen/SoundDecoder.h"
#include "core/screen/StreamClock.h"
#include "core/screen/ViewerLink.h"
#include "core/thread/WorkerWake.h"
#include "source/screen/ScreenAudioOutput.h"
#include "source/screen/ScreenMediaSocket.h"
#include "source/screen/ScreenVideoDecoder.h"
#include "source/screen/ScreenVideoFrame.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>

namespace dish::net {

struct MoonlightMediaConfig {
    std::string hostIp;
    std::uint16_t videoPort = 0U;
    std::uint16_t audioPort = 0U;
    std::string videoPingPayload;
    std::string audioPingPayload;
    std::string videoCodec = "h264";
    bool hdr10 = false;
    std::uint8_t audioChannels = 2U;
    bool encryptVideo = false;
    bool encryptAudio = false;
    std::array<std::uint8_t, 16> rikey{};
    std::uint32_t rikeyId = 0U;
    bool decodeMedia = true;
};

class MoonlightMediaReceiver {
  public:
    MoonlightMediaReceiver();
    ~MoonlightMediaReceiver();

    MoonlightMediaReceiver(const MoonlightMediaReceiver&) = delete;
    MoonlightMediaReceiver& operator=(const MoonlightMediaReceiver&) = delete;

    bool start(const MoonlightMediaConfig& config, std::shared_ptr<MoonlightControlChannel> control,
               source::screen::ScreenVideoSink* externalVideoSink = nullptr);
    void stop() noexcept;

    bool isRunning() const noexcept { return running_.load(std::memory_order_acquire); }
    void setSoundEnabled(bool on) noexcept;
    void setHdr10Active(bool hdr10) noexcept;
    void setHdrMode(bool hdr10, const screen::Hdr10MasteringMetadata& metadata) noexcept;

    source::screen::ScreenVideoSink* videoSink() noexcept { return activeVideoSink_; }
    const screen::ViewerCounters& counters() const noexcept { return counters_; }

  private:
    void videoRxLoop();
    void audioRxLoop();
    void soundDecodeLoop();

    MoonlightMediaConfig config_{};
    std::shared_ptr<MoonlightControlChannel> control_;

    source::screen::ScreenMediaSocket videoSock_;
    source::screen::ScreenMediaSocket audioSock_;
    source::screen::MediaEndpoint videoHost_{};
    source::screen::MediaEndpoint audioHost_{};

    screen::StreamClock clock_;
    screen::DecoderLink decoderLink_;
    screen::SoundLink soundLink_;
    screen::ViewerCounters counters_;
    screen::PlaybackBuffer playbackBuffer_;
    std::unique_ptr<screen::SoundDecoder> soundDecoder_;
    std::unique_ptr<source::screen::ScreenAudioOutput> audioOutput_;
    source::screen::ScreenVideoSink ownedVideoSink_;
    source::screen::ScreenVideoSink* activeVideoSink_ = &ownedVideoSink_;
    source::screen::VideoDecoderLadder decoderLadder_;
    std::unique_ptr<source::screen::ScreenVideoDecoder> videoDecoder_;

    std::unique_ptr<moonlight::MoonlightVideoStream> videoStream_;
    std::unique_ptr<moonlight::MoonlightAudioStream> audioStream_;

    thread::WorkerWake soundWake_;
    std::atomic<bool> soundOn_{true};
    std::atomic<bool> running_{false};
    std::atomic<bool> stopping_{false};
    std::thread videoThread_;
    std::thread audioThread_;
    std::thread soundThread_;
};

} // namespace dish::net
