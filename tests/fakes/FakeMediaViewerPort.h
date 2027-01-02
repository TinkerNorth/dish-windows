// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include "source/screen/IScreenMediaViewerPort.h"

#include <QString>

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace dish::test {

class FakeMediaViewerPort final : public dish::source::screen::IScreenMediaViewerPort {
  public:
    bool ensureBound() override {
        if (!canBind) { return false; }
        bound = true;
        return true;
    }
    bool isBound() const noexcept override { return bound; }
    std::uint16_t port() const noexcept override { return boundPort; }
    std::string saltHex() const override { return salt; }
    std::string tagHex() const override { return tag; }
    dish::source::screen::ScreenVideoSink* videoSink() const noexcept override { return nullptr; }

    bool open(const dish::source::screen::MediaOpenRequest& req,
              AudioStoppedCb onAudioStopped) override {
        ++openCalls;
        lastOpenReq = req;
        audioStoppedCb = std::move(onAudioStopped);
        if (!openSucceeds) { return false; }
        reading.soundReady = req.wantSoundLoop;
        reading.soundPlaying = req.wantSoundLoop && req.soundActive;
        return true;
    }
    void stopStream() override {
        ++stopStreamCalls;
        reading.soundReady = false;
        reading.soundPlaying = false;
    }
    void stopVideoPipelineOnly() override { ++stopVideoOnlyCalls; }
    void close() override {
        ++closeCalls;
        bound = false;
        reading.soundReady = false;
        reading.soundPlaying = false;
    }

    void setSound(bool active) override {
        ++setSoundCalls;
        lastSoundActive = active;
        reading.soundPlaying = reading.soundReady && active;
    }
    void setAudioChannels(std::uint8_t channels) override { lastAudioChannels = channels; }
    void reconfigureVideoDecoder(const std::string& codec, bool hdr10) override {
        ++reconfigureCalls;
        lastCodec = codec;
        lastHdr10 = hdr10;
    }
    void updateTargetFps(std::uint32_t fps) override { lastTargetFps = fps; }
    void setStreamMetadata(const dish::source::screen::MediaStreamMetadata& meta) override {
        lastMetadata = meta;
    }

    dish::source::screen::MediaViewerReading read() const override { return reading; }
    dish::screen::ScreenTelemetrySnapshot telemetrySnapshot() const override { return telemetry; }
    std::string activeAudioEndpointName() const override { return audioEndpointName; }
    std::uint32_t activeAudioEndpointChannels() const override { return audioEndpointChannels; }

    std::vector<dish::models::ViewerVideoDto> probeVideoCapabilities() override {
        ++probeCapsCalls;
        return videoCaps;
    }
    dish::screen::DisplayProbeInfo probeTargetDisplay(void*) const override { return displayProbe; }
    bool supportsYuv444() const override { return yuv444; }
    QString probeLinkKind(const QString&) const override { return linkKind; }

    bool canBind = true;
    bool bound = false;
    bool openSucceeds = true;
    std::uint16_t boundPort = 49152U;
    std::string salt = "0102030405060708090a0b0c0d0e0f10";
    std::string tag = "aabbccdd11223344";
    std::vector<dish::models::ViewerVideoDto> videoCaps{
        dish::models::ViewerVideoDto{QStringLiteral("hevc"), 3840, 2160, 120, true, false},
        dish::models::ViewerVideoDto{QStringLiteral("h264"), 1920, 1080, 60, false, false}};
    dish::screen::DisplayProbeInfo displayProbe{2560, 1440, 14400, 144, true, false, 2};
    bool yuv444 = false;
    QString linkKind = QStringLiteral("ethernet");
    std::string audioEndpointName = "Test Speakers";
    std::uint32_t audioEndpointChannels = 2U;

    dish::source::screen::MediaViewerReading reading{};
    dish::screen::ScreenTelemetrySnapshot telemetry{};

    int openCalls = 0;
    int stopStreamCalls = 0;
    int stopVideoOnlyCalls = 0;
    int closeCalls = 0;
    int setSoundCalls = 0;
    int reconfigureCalls = 0;
    int probeCapsCalls = 0;
    bool lastSoundActive = false;
    std::uint8_t lastAudioChannels = 2U;
    std::string lastCodec;
    bool lastHdr10 = false;
    std::uint32_t lastTargetFps = 0U;
    dish::source::screen::MediaOpenRequest lastOpenReq{};
    dish::source::screen::MediaStreamMetadata lastMetadata{};
    AudioStoppedCb audioStoppedCb;
};

class FakeSystemMediaControlsPort final : public dish::source::screen::ISystemMediaControlsPort {
  public:
    void attachWindow(void* hwnd, std::function<void()> onPlay,
                      std::function<void()> onPause) override {
        attachedHwnd = hwnd;
        playCb = std::move(onPlay);
        pauseCb = std::move(onPause);
    }
    void detach() override {
        ++detachCalls;
        attachedHwnd = nullptr;
        active = false;
        playing = false;
    }
    void setState(bool isActive, bool isPlaying, const std::wstring& nextTitle) override {
        ++setStateCalls;
        active = isActive;
        playing = isPlaying;
        title = nextTitle;
    }

    void* attachedHwnd = nullptr;
    std::function<void()> playCb;
    std::function<void()> pauseCb;
    bool active = false;
    bool playing = false;
    std::wstring title;
    int setStateCalls = 0;
    int detachCalls = 0;
};

class FakeDisplayWakePort final : public dish::source::screen::IDisplayWakePort {
  public:
    void setDisplayAwake(bool awake) override {
        ++calls;
        held = awake;
    }

    bool held = false;
    int calls = 0;
};

} // namespace dish::test
