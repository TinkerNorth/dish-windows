// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Abstract Protocol 6/7/8 screen control-plane transport port.
// Decouples dish_composer (ScreenSessionRegistry, MultiStreamController,
// MediaPipelineSupervisor, PowerLifecycleBridge) and CastTargetPoller from
// WifiConnectionManager / ConnectionStore / QtNetwork so every coordinator
// can be tested deterministically over FakeScreenControlTransport.

#pragma once

#include "Models/Models.h"
#include "Models/ScreenModels.h"

#include <QList>
#include <QObject>
#include <QSet>
#include <QString>

#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace dish::source::screen {

enum class PcLinkPhase : std::uint8_t {
    Idle,
    Linking,
    Live,
    Faltering,
    Stale,
};

struct PcTransportSnapshot {
    QString pcId;
    PcLinkPhase linkPhase = PcLinkPhase::Idle;
    bool screenGranted = false;
    std::uint64_t sessionRevision = 0U;
    bool speaksV8 = false;
};

class IScreenControlTransport : public QObject {
    Q_OBJECT

  public:
    explicit IScreenControlTransport(QObject* parent = nullptr) : QObject(parent) {}
    ~IScreenControlTransport() override = default;

    virtual QString deviceId() const = 0;
    virtual QString pcLabelFor(const QString& pcId) const = 0;
    virtual bool pcIsLiveAndGranted(const QString& pcId) const = 0;
    virtual bool speaksProtocolV8(const QString& pcId) const = 0;
    virtual QString serverIpFor(const QString& pcId) const = 0;
    virtual std::optional<QString> sharedKeyHexFor(const QString& pcId) const = 0;

    virtual bool hostSoundSupported(const QString& pcId) const = 0;
    virtual models::HostSoundCapabilitiesDto hostSoundCapabilities(const QString& pcId) const = 0;
    virtual models::HostScreenCapabilitiesDto hostScreenCapabilities(const QString& pcId) const = 0;

    virtual QList<models::RememberedScreenGrant> rememberedScreenGrants() const = 0;
    virtual QSet<QString> knownPcIds() const = 0;
    virtual std::vector<PcTransportSnapshot> connectedPcs() const = 0;

    virtual void reconnectRemembered(const QString& pcId) = 0;

    virtual bool fetchScreenState(const QString& pcId, const QString& acceptLanguage,
                                  QObject* receiver,
                                  std::function<void(const models::ScreenStateDto&)> cb) = 0;

    virtual bool postScreenAction(const QString& pcId, const QString& acceptLanguage,
                                  const models::ScreenPostDto& write, QObject* receiver,
                                  std::function<void(const models::ScreenStateDto&)> cb) = 0;

    virtual bool closeScreenApp(const QString& pcId, const QString& appId,
                                const QString& acceptLanguage, bool force, QObject* receiver,
                                std::function<void(const models::ScreenStateDto&)> cb) = 0;

    virtual bool fetchScreenTargets(const QString& pcId, QObject* receiver,
                                    std::function<void(const models::CastTargetsDto&)> cb) = 0;

    virtual bool fetchScreenDisplays(const QString& pcId, QObject* receiver,
                                     std::function<void(const models::ScreenDisplaysDto&)> cb) = 0;

    virtual bool
    fetchScreenStreams(const QString& pcId, QObject* receiver,
                       std::function<void(const models::ScreenStreamsListDto&)> cb) = 0;

    virtual bool
    createScreenStream(const QString& pcId, const QString& acceptLanguage,
                       const models::ScreenStreamCreateDto& create, QObject* receiver,
                       std::function<void(const models::ScreenStreamResponseDto&)> cb) = 0;

    virtual bool
    patchScreenStream(const QString& pcId, const QString& streamId, const QString& acceptLanguage,
                      const models::ScreenStreamPatchDto& patch, QObject* receiver,
                      std::function<void(const models::ScreenStreamResponseDto&)> cb) = 0;

    virtual bool deleteScreenStream(const QString& pcId, const QString& streamId,
                                    const QString& acceptLanguage, bool stopApp, QObject* receiver,
                                    std::function<void(const models::ScreenStateDto&)> cb) = 0;

    virtual bool
    setScreenStreamInputPolicy(const QString& pcId, const QString& streamId,
                               const QString& inputPolicy, const QString& acceptLanguage,
                               QObject* receiver,
                               std::function<void(const models::ScreenStateDto&)> cb) = 0;

    virtual bool
    setScreenRosterPanicMute(const QString& pcId, bool paused, const QString& acceptLanguage,
                             QObject* receiver,
                             std::function<void(const models::ScreenStateDto&)> cb) = 0;

    virtual void postScreenOverlay(const QString& pcId, const models::ScreenOverlayPostDto& dto,
                                   QObject* receiver,
                                   std::function<void(int, bool, const QString&)> cb) = 0;

  signals:
    void poolChanged();
    void screenGrantChanged(const QString& pcId);
    void screenStateEpochChanged(const QString& pcId, std::uint32_t epoch);
};

} // namespace dish::source::screen
