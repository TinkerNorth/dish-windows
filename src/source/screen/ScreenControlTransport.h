// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Production IScreenControlTransport adapter backed by WifiConnectionManager
// and ConnectionStore, with QPointer lifetime-scoped async callback cancellation.

#pragma once

#include "source/screen/IScreenControlTransport.h"

namespace dish::net {
class ConnectionStore;
class WifiConnectionManager;
} // namespace dish::net

namespace dish::source::screen {

class ScreenControlTransport final : public IScreenControlTransport {
    Q_OBJECT

  public:
    ScreenControlTransport(net::WifiConnectionManager* wifi, net::ConnectionStore* store,
                           QObject* parent = nullptr);

    QString deviceId() const override;
    QString pcLabelFor(const QString& pcId) const override;
    bool pcIsLiveAndGranted(const QString& pcId) const override;
    bool speaksProtocolV8(const QString& pcId) const override;
    QString serverIpFor(const QString& pcId) const override;
    std::optional<QString> sharedKeyHexFor(const QString& pcId) const override;

    bool hostSoundSupported(const QString& pcId) const override;
    models::HostSoundCapabilitiesDto hostSoundCapabilities(const QString& pcId) const override;
    models::HostScreenCapabilitiesDto hostScreenCapabilities(const QString& pcId) const override;

    QList<models::RememberedScreenGrant> rememberedScreenGrants() const override;
    QSet<QString> knownPcIds() const override;
    std::vector<PcTransportSnapshot> connectedPcs() const override;

    void reconnectRemembered(const QString& pcId) override;

    bool fetchScreenState(const QString& pcId, const QString& acceptLanguage, QObject* receiver,
                          std::function<void(const models::ScreenStateDto&)> cb) override;

    bool postScreenAction(const QString& pcId, const QString& acceptLanguage,
                          const models::ScreenPostDto& write, QObject* receiver,
                          std::function<void(const models::ScreenStateDto&)> cb) override;

    bool closeScreenApp(const QString& pcId, const QString& appId, const QString& acceptLanguage,
                        bool force, QObject* receiver,
                        std::function<void(const models::ScreenStateDto&)> cb) override;

    bool fetchScreenTargets(const QString& pcId, QObject* receiver,
                            std::function<void(const models::CastTargetsDto&)> cb) override;

    bool fetchScreenDisplays(const QString& pcId, QObject* receiver,
                             std::function<void(const models::ScreenDisplaysDto&)> cb) override;

    bool fetchScreenStreams(const QString& pcId, QObject* receiver,
                            std::function<void(const models::ScreenStreamsListDto&)> cb) override;

    bool
    createScreenStream(const QString& pcId, const QString& acceptLanguage,
                       const models::ScreenStreamCreateDto& create, QObject* receiver,
                       std::function<void(const models::ScreenStreamResponseDto&)> cb) override;

    bool patchScreenStream(const QString& pcId, const QString& streamId,
                           const QString& acceptLanguage, const models::ScreenStreamPatchDto& patch,
                           QObject* receiver,
                           std::function<void(const models::ScreenStreamResponseDto&)> cb) override;

    bool deleteScreenStream(const QString& pcId, const QString& streamId,
                            const QString& acceptLanguage, bool stopApp, QObject* receiver,
                            std::function<void(const models::ScreenStateDto&)> cb) override;

    bool setScreenStreamInputPolicy(const QString& pcId, const QString& streamId,
                                    const QString& inputPolicy, const QString& acceptLanguage,
                                    QObject* receiver,
                                    std::function<void(const models::ScreenStateDto&)> cb) override;

    bool setScreenRosterPanicMute(const QString& pcId, bool paused, const QString& acceptLanguage,
                                  QObject* receiver,
                                  std::function<void(const models::ScreenStateDto&)> cb) override;

    void postScreenOverlay(const QString& pcId, const models::ScreenOverlayPostDto& dto,
                           QObject* receiver,
                           std::function<void(int, bool, const QString&)> cb) override;

  private:
    net::WifiConnectionManager* wifi_ = nullptr;
    net::ConnectionStore* store_ = nullptr;
};

} // namespace dish::source::screen
