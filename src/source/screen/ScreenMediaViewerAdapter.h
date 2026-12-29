// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Concrete Windows adapters implementing IScreenMediaViewerPort and
// ISystemMediaControlsPort over ScreenViewer, ScreenMediaControls,
// DisplayProbe, ScreenVideoDecoder, and LinkKindProbe.

#pragma once

#include "source/net/LinkKindProbe.h"
#include "source/screen/IScreenMediaViewerPort.h"
#include "source/screen/ScreenMediaControls.h"
#include "source/screen/ScreenViewer.h"

#include <memory>

namespace dish::source::screen {

class ScreenMediaViewerAdapter final : public IScreenMediaViewerPort {
  public:
    explicit ScreenMediaViewerAdapter(
        source::net::LinkKindProbeFn linkProbe = source::net::probeLinkKindForTargetIp);
    ~ScreenMediaViewerAdapter() override;

    bool ensureBound() override;
    bool isBound() const noexcept override { return viewer_ != nullptr; }
    std::uint16_t port() const noexcept override;
    std::string saltHex() const override;
    std::string tagHex() const override;
    ScreenVideoSink* videoSink() const noexcept override;

    bool open(const MediaOpenRequest& req, AudioStoppedCb onAudioStopped) override;
    void stopStream() override;
    void stopVideoPipelineOnly() override;
    void close() override;

    void setSound(bool active) override;
    void setAudioChannels(std::uint8_t channels) override;
    void reconfigureVideoDecoder(const std::string& codec, bool hdr10) override;
    void updateTargetFps(std::uint32_t fps) override;
    void setStreamMetadata(const MediaStreamMetadata& meta) override;

    MediaViewerReading read() const override;
    dish::screen::ScreenTelemetrySnapshot telemetrySnapshot() const override;
    std::string activeAudioEndpointName() const override;
    std::uint32_t activeAudioEndpointChannels() const override;

    std::vector<models::ViewerVideoDto> probeVideoCapabilities() override;
    dish::screen::DisplayProbeInfo probeTargetDisplay(void* hwnd) const override;
    bool supportsYuv444() const override;
    QString probeLinkKind(const QString& targetIp) const override;

  private:
    std::unique_ptr<ScreenViewer> viewer_;
    source::net::LinkKindProbeFn linkProbe_;
};

class WinSystemMediaControlsAdapter final : public ISystemMediaControlsPort {
  public:
    void attachWindow(void* hwnd, std::function<void()> onPlay,
                      std::function<void()> onPause) override;
    void detach() override;
    void setState(bool active, bool playing, const std::wstring& title) override;

  private:
    ScreenMediaControls smtc_;
};

} // namespace dish::source::screen
