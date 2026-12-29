// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/StreamSettingsViewModel.h"

#include "Network/MoonlightSession.h"
#include "composer/AudioVideoSettingsController.h"
#include "qml/PlayViewMaps.h"
#include "qml/StreamSettingsMaps.h"
#include "source/screen/DisplayProbe.h"
#include "source/screen/ScreenVideoDecoder.h"

#include <utility>

namespace dish::qml {

StreamSettingsViewModel::StreamSettingsViewModel(composer::AudioVideoSettingsController* controller,
                                                 StreamSettingsPorts ports, QObject* parent)
    : QObject(parent), controller_(controller), ports_(std::move(ports)) {}

dish::screen::HostStreamCapabilities
StreamSettingsViewModel::hostCapsFor(const QString& pcId) const {
    if (ports_.hostCapabilitiesFor) { return ports_.hostCapabilitiesFor(pcId); }
    dish::screen::HostStreamCapabilities caps{};
    caps.supportsChroma444 = source::screen::ScreenVideoDecoder::supportsYuv444();
    return caps;
}

QString StreamSettingsViewModel::autoDisplaySummary() const {
    return controller_ != nullptr ? controller_->autoDisplaySummary() : QString();
}

void StreamSettingsViewModel::refreshDisplayProbe() {
    if (controller_ == nullptr) { return; }
    void* hwnd = ports_.targetPlayWindow ? ports_.targetPlayWindow() : nullptr;
    if (controller_->refreshDisplayProbe(hwnd)) {
        emit displayProbeChanged();
        emit streamSettingsChanged();
    }
}

QVariantMap StreamSettingsViewModel::globalStreamSettings() const {
    if (controller_ == nullptr) { return {}; }
    dish::screen::HostStreamCapabilities defaultCaps{};
    defaultCaps.supportsChroma444 = source::screen::ScreenVideoDecoder::supportsYuv444();
    return globalSettingsToVariantMap(controller_->globalSettings(defaultCaps));
}

void StreamSettingsViewModel::saveGlobalStreamSettings(const QVariantMap& values) {
    if (controller_ == nullptr) { return; }
    controller_->saveGlobalSettings(overridesFromVariantMap(values));
    emit streamSettingsChanged();
    if (ports_.notifyScreenStateChanged) { ports_.notifyScreenStateChanged(); }
}

void StreamSettingsViewModel::resetGlobalStreamSettings() {
    if (controller_ == nullptr) { return; }
    controller_->resetGlobalSettings();
    emit streamSettingsChanged();
    if (ports_.notifyScreenStateChanged) { ports_.notifyScreenStateChanged(); }
}

QVariantMap StreamSettingsViewModel::perPcStreamSettings(const QString& pcId) const {
    if (controller_ == nullptr) { return {}; }
    return perPcSettingsToVariantMap(controller_->perPcSettings(pcId, hostCapsFor(pcId)));
}

void StreamSettingsViewModel::savePerPcStreamSettings(const QString& pcId,
                                                      const QVariantMap& values) {
    if (controller_ == nullptr || pcId.isEmpty()) { return; }
    controller_->savePerPcSettings(pcId, overridesFromVariantMap(values));
    emit streamQuickSettingsChanged(pcId);
    emit streamSettingsChanged();
    if (ports_.notifyScreenStateChanged) { ports_.notifyScreenStateChanged(); }
}

void StreamSettingsViewModel::resetPerPcStreamSettings(const QString& pcId) {
    if (controller_ == nullptr || pcId.isEmpty()) { return; }
    controller_->resetPerPcSettings(pcId);
    emit streamQuickSettingsChanged(pcId);
    emit streamSettingsChanged();
    if (ports_.notifyScreenStateChanged) { ports_.notifyScreenStateChanged(); }
}

QVariantMap StreamSettingsViewModel::perGameStreamSettings(const QString& pcId,
                                                           const QString& appId) const {
    if (controller_ == nullptr) { return {}; }
    return perGameSettingsToVariantMap(
        controller_->perGameSettings(pcId, appId, hostCapsFor(pcId)));
}

void StreamSettingsViewModel::savePerGameStreamSettings(const QString& pcId, const QString& appId,
                                                        const QVariantMap& values) {
    if (controller_ == nullptr || pcId.isEmpty() || appId.isEmpty()) { return; }
    controller_->savePerGameSettings(pcId, appId, overridesFromVariantMap(values));
    emit streamSettingsChanged();
    if (ports_.notifyAppLibraryChanged) { ports_.notifyAppLibraryChanged(pcId); }
    if (ports_.notifyScreenStateChanged) { ports_.notifyScreenStateChanged(); }
}

void StreamSettingsViewModel::resetPerGameStreamSettings(const QString& pcId,
                                                         const QString& appId) {
    if (controller_ == nullptr || pcId.isEmpty() || appId.isEmpty()) { return; }
    controller_->resetPerGameSettings(pcId, appId);
    emit streamSettingsChanged();
    if (ports_.notifyAppLibraryChanged) { ports_.notifyAppLibraryChanged(pcId); }
    if (ports_.notifyScreenStateChanged) { ports_.notifyScreenStateChanged(); }
}

QVariantMap StreamSettingsViewModel::liveStreamSettings(const QString& pcId,
                                                        const QString& appId) const {
    if (controller_ == nullptr) { return {}; }
    const bool isMoon = ports_.isMoonlightHost && ports_.isMoonlightHost(pcId);
    return liveSettingsToVariantMap(
        controller_->liveSettings(pcId, appId, hostCapsFor(pcId), isMoon));
}

void StreamSettingsViewModel::dispatchLiveSettingsResult(
    const QString& pcId, const QString& appId, const composer::LiveSettingsApplyResult& res) {
    const auto& prev = res.previous;
    const auto& next = res.resolved;
    const auto path = res.path;

    if ((next.sessionMode == "game" || next.sessionMode == "desktop") &&
        ports_.setSessionInputMode) {
        ports_.setSessionInputMode(QString::fromStdString(next.sessionMode));
    }

    const bool isMoon = ports_.isMoonlightHost && ports_.isMoonlightHost(pcId);
    if (isMoon) {
        if (ports_.isMoonlightPlayActiveFor && ports_.isMoonlightPlayActiveFor(pcId) &&
            ports_.buildMoonlightStreamOptions && ports_.reconfigureMoonlightMedia) {
            const auto prevOpts = ports_.buildMoonlightStreamOptions(pcId, prev);
            const auto nextOpts = ports_.buildMoonlightStreamOptions(pcId, next);
            if (moonlightStreamOptionsDiffer(prevOpts, nextOpts)) {
                const QString targetApp = appId.isEmpty() && ports_.moonlightPlayAppId
                                              ? ports_.moonlightPlayAppId()
                                              : appId;
                ports_.reconfigureMoonlightMedia(pcId, targetApp, nextOpts);
            }
        }
    } else {
        const auto hostCaps = hostCapsFor(pcId);
        if (path == dish::screen::LiveApplyPath::FastPath1) {
            if (ports_.applySatelliteLiveQuickSettings) {
                ports_.applySatelliteLiveQuickSettings(pcId, next, path);
            }
        } else if (path == dish::screen::LiveApplyPath::FastPath2 ||
                   path == dish::screen::LiveApplyPath::FastPath3) {
            if (hostCaps.liveReconfigureSupported) {
                if (ports_.applySatelliteLiveQuickSettings) {
                    ports_.applySatelliteLiveQuickSettings(pcId, next, path);
                }
            } else if (ports_.setSatelliteReconfigureNotice) {
                ports_.setSatelliteReconfigureNotice(pcId, tr("Applies on next launch."));
            }
        }
    }

    emit streamQuickSettingsChanged(pcId);
    emit streamSettingsChanged();
    if (ports_.notifyScreenStateChanged) { ports_.notifyScreenStateChanged(); }
}

void StreamSettingsViewModel::applyLiveStreamSettings(const QString& pcId, const QString& appId,
                                                      const QVariantMap& values) {
    if (controller_ == nullptr || pcId.isEmpty()) { return; }
    void* hwnd = ports_.targetPlayWindow ? ports_.targetPlayWindow() : nullptr;
    const auto display = source::screen::probeTargetDisplay(hwnd);
    const auto res = controller_->applyLivePatch(pcId, appId, overridesFromVariantMap(values),
                                                 values.isEmpty(), display, hostCapsFor(pcId));
    dispatchLiveSettingsResult(pcId, appId, res);
}

void StreamSettingsViewModel::resetLiveVideoSettings(const QString& pcId, const QString& appId) {
    if (controller_ == nullptr || pcId.isEmpty()) { return; }
    void* hwnd = ports_.targetPlayWindow ? ports_.targetPlayWindow() : nullptr;
    const auto display = source::screen::probeTargetDisplay(hwnd);
    const auto res = controller_->resetLiveVideoSettings(pcId, appId, display, hostCapsFor(pcId));
    dispatchLiveSettingsResult(pcId, appId, res);
}

void StreamSettingsViewModel::resetLiveAudioSettings(const QString& pcId, const QString& appId) {
    if (controller_ == nullptr || pcId.isEmpty()) { return; }
    void* hwnd = ports_.targetPlayWindow ? ports_.targetPlayWindow() : nullptr;
    const auto display = source::screen::probeTargetDisplay(hwnd);
    const auto res = controller_->resetLiveAudioSettings(pcId, appId, display, hostCapsFor(pcId));
    dispatchLiveSettingsResult(pcId, appId, res);
}

void StreamSettingsViewModel::promoteLiveSettingsToGame(const QString& pcId, const QString& appId) {
    if (controller_ == nullptr || !controller_->promoteLiveAllToGame(pcId, appId)) { return; }
    emit streamSettingsChanged();
    if (ports_.notifyAppLibraryChanged) { ports_.notifyAppLibraryChanged(pcId); }
    if (ports_.notifyScreenStateChanged) { ports_.notifyScreenStateChanged(); }
}

void StreamSettingsViewModel::promoteLiveSettingsToPc(const QString& pcId) {
    if (controller_ == nullptr || !controller_->promoteLiveAllToPc(pcId)) { return; }
    emit streamQuickSettingsChanged(pcId);
    emit streamSettingsChanged();
    if (ports_.notifyScreenStateChanged) { ports_.notifyScreenStateChanged(); }
}

void StreamSettingsViewModel::promoteLiveVideoSettingsToGame(const QString& pcId,
                                                             const QString& appId) {
    if (controller_ == nullptr || !controller_->promoteLiveVideoToGame(pcId, appId)) { return; }
    emit streamSettingsChanged();
    if (ports_.notifyAppLibraryChanged) { ports_.notifyAppLibraryChanged(pcId); }
    if (ports_.notifyScreenStateChanged) { ports_.notifyScreenStateChanged(); }
}

void StreamSettingsViewModel::promoteLiveVideoSettingsToPc(const QString& pcId) {
    if (controller_ == nullptr || !controller_->promoteLiveVideoToPc(pcId)) { return; }
    emit streamQuickSettingsChanged(pcId);
    emit streamSettingsChanged();
    if (ports_.notifyScreenStateChanged) { ports_.notifyScreenStateChanged(); }
}

void StreamSettingsViewModel::promoteLiveAudioSettingsToGame(const QString& pcId,
                                                             const QString& appId) {
    if (controller_ == nullptr || !controller_->promoteLiveAudioToGame(pcId, appId)) { return; }
    emit streamSettingsChanged();
    if (ports_.notifyAppLibraryChanged) { ports_.notifyAppLibraryChanged(pcId); }
    if (ports_.notifyScreenStateChanged) { ports_.notifyScreenStateChanged(); }
}

void StreamSettingsViewModel::promoteLiveAudioSettingsToPc(const QString& pcId) {
    if (controller_ == nullptr || !controller_->promoteLiveAudioToPc(pcId)) { return; }
    emit streamQuickSettingsChanged(pcId);
    emit streamSettingsChanged();
    if (ports_.notifyScreenStateChanged) { ports_.notifyScreenStateChanged(); }
}

QVariantMap StreamSettingsViewModel::streamQuickSettings(const QString& pcId) const {
    const QString appId = ports_.activeAppIdForPc ? ports_.activeAppIdForPc(pcId) : QString();
    return liveStreamSettings(pcId, appId);
}

void StreamSettingsViewModel::saveStreamQuickSettings(const QString& pcId,
                                                      const QVariantMap& values) {
    const QString appId = ports_.activeAppIdForPc ? ports_.activeAppIdForPc(pcId) : QString();
    applyLiveStreamSettings(pcId, appId, values);
}

void StreamSettingsViewModel::resetStreamQuickSettings(const QString& pcId) {
    if (controller_ == nullptr) { return; }
    controller_->clearLiveSession();
    controller_->resetPerPcSettings(pcId);
    const QString appId = ports_.activeAppIdForPc ? ports_.activeAppIdForPc(pcId) : QString();
    if (ports_.playWindowOpen && ports_.playWindowOpen()) {
        applyLiveStreamSettings(pcId, appId, QVariantMap{});
    }
    emit streamQuickSettingsChanged(pcId);
    emit streamSettingsChanged();
    if (ports_.notifyScreenStateChanged) { ports_.notifyScreenStateChanged(); }
}

} // namespace dish::qml
