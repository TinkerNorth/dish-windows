// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/ScreenControlTransport.h"

#include "Network/ConnectionStore.h"
#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"

#include <QPointer>

#include <utility>

namespace dish::source::screen {

namespace {

PcLinkPhase toLinkPhase(net::SessionState st) noexcept {
    switch (st) {
    case net::SessionState::Idle:
        return PcLinkPhase::Idle;
    case net::SessionState::Linking:
        return PcLinkPhase::Linking;
    case net::SessionState::Live:
        return PcLinkPhase::Live;
    case net::SessionState::Faltering:
        return PcLinkPhase::Faltering;
    case net::SessionState::Stale:
        return PcLinkPhase::Stale;
    }
    return PcLinkPhase::Idle;
}

template <typename Fn, typename... Args> auto guarded(QObject* receiver, Fn&& fn) {
    QPointer<QObject> guard(receiver);
    const bool hasReceiver = (receiver != nullptr);
    return [guard, hasReceiver, cb = std::forward<Fn>(fn)](Args... args) {
        if (hasReceiver && guard.isNull()) { return; }
        if (cb) { cb(std::forward<Args>(args)...); }
    };
}

} // namespace

ScreenControlTransport::ScreenControlTransport(net::WifiConnectionManager* wifi,
                                               net::ConnectionStore* store, QObject* parent)
    : IScreenControlTransport(parent), wifi_(wifi), store_(store) {
    if (wifi_ != nullptr) {
        QObject::connect(wifi_, &net::WifiConnectionManager::poolChanged, this,
                         &IScreenControlTransport::poolChanged);
        QObject::connect(wifi_, &net::WifiConnectionManager::screenGrantChanged, this,
                         &IScreenControlTransport::screenGrantChanged);
        QObject::connect(wifi_, &net::WifiConnectionManager::screenStateEpochChanged, this,
                         &IScreenControlTransport::screenStateEpochChanged);
    }
}

QString ScreenControlTransport::deviceId() const {
    return wifi_ != nullptr ? wifi_->deviceId() : QString();
}

QString ScreenControlTransport::pcLabelFor(const QString& pcId) const {
    if (wifi_ != nullptr) {
        if (const auto* conn = wifi_->get(pcId); conn != nullptr) {
            const QString name = conn->server().name.trimmed();
            return name.isEmpty() ? conn->server().ip : name;
        }
        for (const auto& rem : wifi_->remembered()) {
            if (rem.id == pcId) {
                const QString name = rem.name.trimmed();
                return name.isEmpty() ? rem.ip : name;
            }
        }
    }
    return pcId;
}

bool ScreenControlTransport::pcIsLiveAndGranted(const QString& pcId) const {
    if (wifi_ == nullptr) { return false; }
    const auto* conn = wifi_->get(pcId);
    return conn != nullptr && conn->state() == net::SessionState::Live && conn->screenGranted();
}

bool ScreenControlTransport::speaksProtocolV8(const QString& pcId) const {
    if (wifi_ == nullptr || pcId.isEmpty()) { return false; }
    const auto* conn = wifi_->get(pcId);
    return conn != nullptr && proto::settledSpeaksV8(conn->settledProtocolVersion());
}

QString ScreenControlTransport::serverIpFor(const QString& pcId) const {
    if (wifi_ == nullptr || pcId.isEmpty()) { return {}; }
    if (const auto* conn = wifi_->get(pcId); conn != nullptr) { return conn->server().ip; }
    return {};
}

std::optional<QString> ScreenControlTransport::sharedKeyHexFor(const QString& pcId) const {
    if (store_ == nullptr || pcId.isEmpty()) { return std::nullopt; }
    return store_->sharedKey(pcId);
}

bool ScreenControlTransport::hostSoundSupported(const QString& pcId) const {
    if (wifi_ == nullptr || pcId.isEmpty()) { return true; }
    if (const auto* conn = wifi_->get(pcId); conn != nullptr) { return conn->hostSoundSupported(); }
    return true;
}

models::HostSoundCapabilitiesDto
ScreenControlTransport::hostSoundCapabilities(const QString& pcId) const {
    if (wifi_ != nullptr && !pcId.isEmpty()) {
        if (const auto* conn = wifi_->get(pcId); conn != nullptr) {
            return conn->hostSoundCapabilities();
        }
    }
    return {};
}

models::HostScreenCapabilitiesDto
ScreenControlTransport::hostScreenCapabilities(const QString& pcId) const {
    if (wifi_ != nullptr && !pcId.isEmpty()) {
        if (const auto* conn = wifi_->get(pcId); conn != nullptr) {
            return conn->hostScreenCapabilities();
        }
    }
    return {};
}

QList<models::RememberedScreenGrant> ScreenControlTransport::rememberedScreenGrants() const {
    QList<models::RememberedScreenGrant> out;
    if (store_ == nullptr) { return out; }
    const auto all = store_->screenGrants().all();
    out.reserve(static_cast<qsizetype>(all.size()));
    for (const auto& g : all) { out.append(g); }
    return out;
}

QSet<QString> ScreenControlTransport::knownPcIds() const {
    QSet<QString> out;
    if (wifi_ == nullptr) { return out; }
    for (const auto& rem : wifi_->remembered()) { out.insert(rem.id); }
    for (auto it = wifi_->connections().cbegin(); it != wifi_->connections().cend(); ++it) {
        out.insert(it.key());
    }
    return out;
}

std::vector<PcTransportSnapshot> ScreenControlTransport::connectedPcs() const {
    std::vector<PcTransportSnapshot> out;
    if (wifi_ == nullptr) { return out; }
    for (auto it = wifi_->connections().cbegin(); it != wifi_->connections().cend(); ++it) {
        const net::WifiConnection* conn = it.value();
        if (conn == nullptr) { continue; }
        PcTransportSnapshot snap;
        snap.pcId = it.key();
        snap.linkPhase = toLinkPhase(conn->state());
        snap.screenGranted = conn->screenGranted();
        snap.sessionRevision = conn->sessionRevision();
        snap.speaksV8 = proto::settledSpeaksV8(conn->settledProtocolVersion());
        out.push_back(std::move(snap));
    }
    return out;
}

void ScreenControlTransport::reconnectRemembered(const QString& pcId) {
    if (wifi_ == nullptr || pcId.isEmpty()) { return; }
    for (const auto& rem : wifi_->remembered()) {
        if (rem.id == pcId) {
            wifi_->reconnectRemembered(rem, net::ConnectIntent::UserInitiated);
            return;
        }
    }
}

bool ScreenControlTransport::fetchScreenState(
    const QString& pcId, const QString& acceptLanguage, QObject* receiver,
    std::function<void(const models::ScreenStateDto&)> cb) {
    if (wifi_ == nullptr) { return false; }
    return wifi_->fetchScreenState(
        pcId, acceptLanguage,
        guarded<decltype(cb), const models::ScreenStateDto&>(receiver, std::move(cb)));
}

bool ScreenControlTransport::postScreenAction(
    const QString& pcId, const QString& acceptLanguage, const models::ScreenPostDto& write,
    QObject* receiver, std::function<void(const models::ScreenStateDto&)> cb) {
    if (wifi_ == nullptr) { return false; }
    return wifi_->postScreenAction(
        pcId, acceptLanguage, write,
        guarded<decltype(cb), const models::ScreenStateDto&>(receiver, std::move(cb)));
}

bool ScreenControlTransport::closeScreenApp(const QString& pcId, const QString& appId,
                                            const QString& acceptLanguage, bool force,
                                            QObject* receiver,
                                            std::function<void(const models::ScreenStateDto&)> cb) {
    if (wifi_ == nullptr) { return false; }
    return wifi_->closeScreenApp(
        pcId, appId, acceptLanguage,
        guarded<decltype(cb), const models::ScreenStateDto&>(receiver, std::move(cb)), force);
}

bool ScreenControlTransport::fetchScreenTargets(
    const QString& pcId, QObject* receiver, std::function<void(const models::CastTargetsDto&)> cb) {
    if (wifi_ == nullptr) { return false; }
    return wifi_->fetchScreenTargets(
        pcId, guarded<decltype(cb), const models::CastTargetsDto&>(receiver, std::move(cb)));
}

bool ScreenControlTransport::fetchScreenDisplays(
    const QString& pcId, QObject* receiver,
    std::function<void(const models::ScreenDisplaysDto&)> cb) {
    if (wifi_ == nullptr) { return false; }
    return wifi_->fetchScreenDisplays(
        pcId, guarded<decltype(cb), const models::ScreenDisplaysDto&>(receiver, std::move(cb)));
}

bool ScreenControlTransport::fetchScreenStreams(
    const QString& pcId, QObject* receiver,
    std::function<void(const models::ScreenStreamsListDto&)> cb) {
    if (wifi_ == nullptr) { return false; }
    return wifi_->fetchScreenStreams(
        pcId, guarded<decltype(cb), const models::ScreenStreamsListDto&>(receiver, std::move(cb)));
}

bool ScreenControlTransport::createScreenStream(
    const QString& pcId, const QString& acceptLanguage, const models::ScreenStreamCreateDto& create,
    QObject* receiver, std::function<void(const models::ScreenStreamResponseDto&)> cb) {
    if (wifi_ == nullptr) { return false; }
    return wifi_->createScreenStream(
        pcId, acceptLanguage, create,
        guarded<decltype(cb), const models::ScreenStreamResponseDto&>(receiver, std::move(cb)));
}

bool ScreenControlTransport::patchScreenStream(
    const QString& pcId, const QString& streamId, const QString& acceptLanguage,
    const models::ScreenStreamPatchDto& patch, QObject* receiver,
    std::function<void(const models::ScreenStreamResponseDto&)> cb) {
    if (wifi_ == nullptr) { return false; }
    return wifi_->patchScreenStream(
        pcId, streamId, acceptLanguage, patch,
        guarded<decltype(cb), const models::ScreenStreamResponseDto&>(receiver, std::move(cb)));
}

bool ScreenControlTransport::deleteScreenStream(
    const QString& pcId, const QString& streamId, const QString& acceptLanguage, bool stopApp,
    QObject* receiver, std::function<void(const models::ScreenStateDto&)> cb) {
    if (wifi_ == nullptr) { return false; }
    return wifi_->deleteScreenStream(
        pcId, streamId, acceptLanguage,
        guarded<decltype(cb), const models::ScreenStateDto&>(receiver, std::move(cb)), stopApp);
}

bool ScreenControlTransport::setScreenStreamInputPolicy(
    const QString& pcId, const QString& streamId, const QString& inputPolicy,
    const QString& acceptLanguage, QObject* receiver,
    std::function<void(const models::ScreenStateDto&)> cb) {
    if (wifi_ == nullptr) { return false; }
    return wifi_->setScreenStreamInputPolicy(
        pcId, streamId, inputPolicy, acceptLanguage,
        guarded<decltype(cb), const models::ScreenStateDto&>(receiver, std::move(cb)));
}

bool ScreenControlTransport::setScreenRosterPanicMute(
    const QString& pcId, bool paused, const QString& acceptLanguage, QObject* receiver,
    std::function<void(const models::ScreenStateDto&)> cb) {
    if (wifi_ == nullptr) { return false; }
    return wifi_->setScreenRosterPanicMute(
        pcId, paused, acceptLanguage,
        guarded<decltype(cb), const models::ScreenStateDto&>(receiver, std::move(cb)));
}

void ScreenControlTransport::postScreenOverlay(const QString& pcId,
                                               const models::ScreenOverlayPostDto& dto,
                                               QObject* receiver,
                                               std::function<void(int, bool, const QString&)> cb) {
    if (wifi_ == nullptr) { return; }
    wifi_->postScreenOverlay(
        pcId, dto, guarded<decltype(cb), int, bool, const QString&>(receiver, std::move(cb)));
}

} // namespace dish::source::screen
