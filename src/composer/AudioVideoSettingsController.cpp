// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/AudioVideoSettingsController.h"

#include "source/screen/DisplayProbe.h"

#include <utility>

namespace dish::composer {

AudioVideoSettingsController::AudioVideoSettingsController(QObject* parent)
    : QObject(parent),
      displayProbe_([](void* hwnd) { return source::screen::probeTargetDisplay(hwnd); }) {
    cachedDisplayProbe_ = displayProbe_(nullptr);
}

AudioVideoSettingsController::AudioVideoSettingsController(
    source::GlobalStreamSettingsStore globalStore, source::PerPcStreamSettingsStore perPcStore,
    source::PerGameStreamSettingsStore perGameStore, DisplayProbeFn displayProbe, QObject* parent)
    : QObject(parent), globalStore_(std::move(globalStore)), perPcStore_(std::move(perPcStore)),
      perGameStore_(std::move(perGameStore)), displayProbe_(std::move(displayProbe)) {
    if (displayProbe_) { cachedDisplayProbe_ = displayProbe_(nullptr); }
}

bool AudioVideoSettingsController::refreshDisplayProbe(void* hwnd) {
    if (!displayProbe_) { return false; }
    const auto next = displayProbe_(hwnd);
    if (next == cachedDisplayProbe_) { return false; }
    cachedDisplayProbe_ = next;
    return true;
}

QString AudioVideoSettingsController::autoDisplaySummary() const {
    return QString::fromStdString(dish::screen::formatAutoDisplaySummary(cachedDisplayProbe_));
}

dish::screen::ResolvedStreamSettings AudioVideoSettingsController::resolveFor(
    const QString& pcId, const QString& appId, const dish::screen::DisplayProbeInfo& display,
    const dish::screen::HostStreamCapabilities& hostCaps, bool includeLiveOverrides) const {
    const auto global = globalStore_.load();
    const auto perPc = perPcStore_.overridesFor(pcId);
    const auto perGame = perGameStore_.overridesFor(pcId, appId);
    const auto live =
        includeLiveOverrides ? liveOverrides_ : dish::screen::StreamSettingsOverrides{};
    return dish::screen::resolveStreamSettings(global, perPc, perGame, live, display, hostCaps);
}

void AudioVideoSettingsController::beginSessionWithResolved(
    const dish::screen::ResolvedStreamSettings& resolved) {
    liveOverrides_ = dish::screen::StreamSettingsOverrides{};
    activeLiveResolved_ = resolved;
    hasActiveLiveResolved_ = true;
}

void AudioVideoSettingsController::clearLiveSession() {
    liveOverrides_ = dish::screen::StreamSettingsOverrides{};
    hasActiveLiveResolved_ = false;
}

StreamSettingsTierSnapshot AudioVideoSettingsController::globalSettings(
    const dish::screen::HostStreamCapabilities& defaultCaps) const {
    const auto overrides = globalStore_.load();
    StreamSettingsTierSnapshot snap;
    snap.resolved = dish::screen::resolveStreamSettings(overrides, {}, {}, {}, cachedDisplayProbe_,
                                                        defaultCaps);
    snap.hostCaps = defaultCaps;
    snap.overrides = overrides;
    snap.hasOverrides = !overrides.isEmpty();
    snap.hasVideoOverrides = !dish::reducer::videoOverrideFromLegacy(overrides).isEmpty();
    snap.hasAudioOverrides = !dish::reducer::audioOverrideFromLegacy(overrides).isEmpty();
    snap.isAllAuto = overrides.isEmpty();
    snap.autoDisplaySummary = autoDisplaySummary();
    return snap;
}

void AudioVideoSettingsController::saveGlobalSettings(
    dish::screen::StreamSettingsOverrides overrides) {
    overrides.sanitizeInPlace();
    overrides.stripRedundantAutoInPlace();
    globalStore_.save(overrides);
}

void AudioVideoSettingsController::resetGlobalSettings() { globalStore_.reset(); }

StreamSettingsTierSnapshot AudioVideoSettingsController::perPcSettings(
    const QString& pcId, const dish::screen::HostStreamCapabilities& hostCaps) const {
    const auto global = globalStore_.load();
    const auto perPc = perPcStore_.overridesFor(pcId);
    StreamSettingsTierSnapshot snap;
    snap.inherited =
        dish::screen::resolveStreamSettings(global, {}, {}, {}, cachedDisplayProbe_, hostCaps);
    snap.resolved =
        dish::screen::resolveStreamSettings(global, perPc, {}, {}, cachedDisplayProbe_, hostCaps);
    snap.hostCaps = hostCaps;
    snap.overrides = perPc;
    snap.hasOverrides = !perPc.isEmpty();
    snap.hasVideoOverrides = !dish::reducer::videoOverrideFromLegacy(perPc).isEmpty();
    snap.hasAudioOverrides = !dish::reducer::audioOverrideFromLegacy(perPc).isEmpty();
    snap.isAllAuto = perPc.isEmpty() && global.isEmpty();
    snap.autoDisplaySummary = autoDisplaySummary();
    return snap;
}

void AudioVideoSettingsController::savePerPcSettings(
    const QString& pcId, const dish::screen::StreamSettingsOverrides& overrides) {
    if (pcId.isEmpty()) { return; }
    perPcStore_.saveOverrides(pcId, overrides);
}

void AudioVideoSettingsController::resetPerPcSettings(const QString& pcId) {
    if (pcId.isEmpty()) { return; }
    perPcStore_.resetOverrides(pcId);
}

StreamSettingsTierSnapshot AudioVideoSettingsController::perGameSettings(
    const QString& pcId, const QString& appId,
    const dish::screen::HostStreamCapabilities& hostCaps) const {
    const auto global = globalStore_.load();
    const auto perPc = perPcStore_.overridesFor(pcId);
    const auto perGame = perGameStore_.overridesFor(pcId, appId);
    StreamSettingsTierSnapshot snap;
    snap.inherited =
        dish::screen::resolveStreamSettings(global, perPc, {}, {}, cachedDisplayProbe_, hostCaps);
    snap.resolved = dish::screen::resolveStreamSettings(global, perPc, perGame, {},
                                                        cachedDisplayProbe_, hostCaps);
    snap.hostCaps = hostCaps;
    snap.overrides = perGame;
    snap.hasOverrides = !perGame.isEmpty();
    snap.hasVideoOverrides = !dish::reducer::videoOverrideFromLegacy(perGame).isEmpty();
    snap.hasAudioOverrides = !dish::reducer::audioOverrideFromLegacy(perGame).isEmpty();
    snap.isAllAuto = perGame.isEmpty() && perPc.isEmpty() && global.isEmpty();
    snap.autoDisplaySummary = autoDisplaySummary();
    return snap;
}

void AudioVideoSettingsController::savePerGameSettings(
    const QString& pcId, const QString& appId,
    const dish::screen::StreamSettingsOverrides& overrides) {
    if (pcId.isEmpty() || appId.isEmpty()) { return; }
    perGameStore_.saveOverrides(pcId, appId, overrides);
}

void AudioVideoSettingsController::resetPerGameSettings(const QString& pcId, const QString& appId) {
    if (pcId.isEmpty() || appId.isEmpty()) { return; }
    perGameStore_.resetOverrides(pcId, appId);
}

StreamSettingsTierSnapshot
AudioVideoSettingsController::liveSettings(const QString& pcId, const QString& appId,
                                           const dish::screen::HostStreamCapabilities& hostCaps,
                                           bool isMoonlight) const {
    StreamSettingsTierSnapshot snap;
    snap.resolved = resolveFor(pcId, appId, cachedDisplayProbe_, hostCaps, true);
    snap.hostCaps = hostCaps;
    snap.overrides = liveOverrides_;
    snap.hasOverrides = !liveOverrides_.isEmpty();
    snap.hasVideoOverrides = !dish::reducer::videoOverrideFromLegacy(liveOverrides_).isEmpty();
    snap.hasAudioOverrides = !dish::reducer::audioOverrideFromLegacy(liveOverrides_).isEmpty();
    snap.autoDisplaySummary = autoDisplaySummary();
    snap.isMoonlight = isMoonlight;
    snap.isAllAuto = liveOverrides_.isEmpty() &&
                     perGameStore_.overridesFor(pcId, appId).isEmpty() &&
                     perPcStore_.overridesFor(pcId).isEmpty() && globalStore_.load().isEmpty();
    return snap;
}

LiveSettingsApplyResult AudioVideoSettingsController::applyLivePatch(
    const QString& pcId, const QString& appId, const dish::screen::StreamSettingsOverrides& patch,
    bool clearAllWhenEmpty, const dish::screen::DisplayProbeInfo& display,
    const dish::screen::HostStreamCapabilities& hostCaps) {
    cachedDisplayProbe_ = display;
    const auto prev = hasActiveLiveResolved_ ? activeLiveResolved_
                                             : resolveFor(pcId, appId, display, hostCaps, true);
    if (clearAllWhenEmpty) {
        liveOverrides_ = dish::screen::StreamSettingsOverrides{};
    } else {
        auto clean = patch;
        clean.sanitizeInPlace();
        liveOverrides_.mergeFrom(clean);
    }
    const auto next = resolveFor(pcId, appId, display, hostCaps, true);
    const auto path = dish::screen::classifyLiveSettingsChange(prev, next);
    activeLiveResolved_ = next;
    hasActiveLiveResolved_ = true;
    return LiveSettingsApplyResult{prev, next, path};
}

LiveSettingsApplyResult AudioVideoSettingsController::resetLiveVideoSettings(
    const QString& pcId, const QString& appId, const dish::screen::DisplayProbeInfo& display,
    const dish::screen::HostStreamCapabilities& hostCaps) {
    cachedDisplayProbe_ = display;
    const auto prev = hasActiveLiveResolved_ ? activeLiveResolved_
                                             : resolveFor(pcId, appId, display, hostCaps, true);
    const auto audioOnly = dish::reducer::audioOverrideFromLegacy(liveOverrides_);
    liveOverrides_ =
        dish::reducer::mergeDomainsToLegacy(dish::reducer::VideoSettingsOverride{}, audioOnly);
    const auto next = resolveFor(pcId, appId, display, hostCaps, true);
    const auto path = dish::screen::classifyLiveSettingsChange(prev, next);
    activeLiveResolved_ = next;
    hasActiveLiveResolved_ = true;
    return LiveSettingsApplyResult{prev, next, path};
}

LiveSettingsApplyResult AudioVideoSettingsController::resetLiveAudioSettings(
    const QString& pcId, const QString& appId, const dish::screen::DisplayProbeInfo& display,
    const dish::screen::HostStreamCapabilities& hostCaps) {
    cachedDisplayProbe_ = display;
    const auto prev = hasActiveLiveResolved_ ? activeLiveResolved_
                                             : resolveFor(pcId, appId, display, hostCaps, true);
    const auto videoOnly = dish::reducer::videoOverrideFromLegacy(liveOverrides_);
    liveOverrides_ =
        dish::reducer::mergeDomainsToLegacy(videoOnly, dish::reducer::AudioSettingsOverride{});
    const auto next = resolveFor(pcId, appId, display, hostCaps, true);
    const auto path = dish::screen::classifyLiveSettingsChange(prev, next);
    activeLiveResolved_ = next;
    hasActiveLiveResolved_ = true;
    return LiveSettingsApplyResult{prev, next, path};
}

bool AudioVideoSettingsController::promoteLiveAllToGame(const QString& pcId, const QString& appId) {
    if (pcId.isEmpty() || appId.isEmpty() || liveOverrides_.isEmpty()) { return false; }
    auto existing = perGameStore_.overridesFor(pcId, appId);
    existing.mergeFrom(liveOverrides_);
    perGameStore_.saveOverrides(pcId, appId, existing);
    liveOverrides_ = dish::screen::StreamSettingsOverrides{};
    return true;
}

bool AudioVideoSettingsController::promoteLiveAllToPc(const QString& pcId) {
    if (pcId.isEmpty() || liveOverrides_.isEmpty()) { return false; }
    auto existing = perPcStore_.overridesFor(pcId);
    existing.mergeFrom(liveOverrides_);
    perPcStore_.saveOverrides(pcId, existing);
    liveOverrides_ = dish::screen::StreamSettingsOverrides{};
    return true;
}

bool AudioVideoSettingsController::promoteLiveVideoToGame(const QString& pcId,
                                                          const QString& appId) {
    const auto liveVid = dish::reducer::videoOverrideFromLegacy(liveOverrides_);
    if (pcId.isEmpty() || appId.isEmpty() || liveVid.isEmpty()) { return false; }
    auto existing = perGameStore_.overridesFor(pcId, appId);
    auto mergedVid = dish::reducer::videoOverrideFromLegacy(existing);
    mergedVid.mergeFrom(liveVid);
    existing = dish::reducer::mergeDomainsToLegacy(
        mergedVid, dish::reducer::audioOverrideFromLegacy(existing));
    perGameStore_.saveOverrides(pcId, appId, existing);
    liveOverrides_ =
        dish::reducer::mergeDomainsToLegacy(dish::reducer::VideoSettingsOverride{},
                                            dish::reducer::audioOverrideFromLegacy(liveOverrides_));
    return true;
}

bool AudioVideoSettingsController::promoteLiveVideoToPc(const QString& pcId) {
    const auto liveVid = dish::reducer::videoOverrideFromLegacy(liveOverrides_);
    if (pcId.isEmpty() || liveVid.isEmpty()) { return false; }
    auto existing = perPcStore_.overridesFor(pcId);
    auto mergedVid = dish::reducer::videoOverrideFromLegacy(existing);
    mergedVid.mergeFrom(liveVid);
    existing = dish::reducer::mergeDomainsToLegacy(
        mergedVid, dish::reducer::audioOverrideFromLegacy(existing));
    perPcStore_.saveOverrides(pcId, existing);
    liveOverrides_ =
        dish::reducer::mergeDomainsToLegacy(dish::reducer::VideoSettingsOverride{},
                                            dish::reducer::audioOverrideFromLegacy(liveOverrides_));
    return true;
}

bool AudioVideoSettingsController::promoteLiveAudioToGame(const QString& pcId,
                                                          const QString& appId) {
    const auto liveAud = dish::reducer::audioOverrideFromLegacy(liveOverrides_);
    if (pcId.isEmpty() || appId.isEmpty() || liveAud.isEmpty()) { return false; }
    auto existing = perGameStore_.overridesFor(pcId, appId);
    auto mergedAud = dish::reducer::audioOverrideFromLegacy(existing);
    mergedAud.mergeFrom(liveAud);
    existing = dish::reducer::mergeDomainsToLegacy(dish::reducer::videoOverrideFromLegacy(existing),
                                                   mergedAud);
    perGameStore_.saveOverrides(pcId, appId, existing);
    liveOverrides_ =
        dish::reducer::mergeDomainsToLegacy(dish::reducer::videoOverrideFromLegacy(liveOverrides_),
                                            dish::reducer::AudioSettingsOverride{});
    return true;
}

bool AudioVideoSettingsController::promoteLiveAudioToPc(const QString& pcId) {
    const auto liveAud = dish::reducer::audioOverrideFromLegacy(liveOverrides_);
    if (pcId.isEmpty() || liveAud.isEmpty()) { return false; }
    auto existing = perPcStore_.overridesFor(pcId);
    auto mergedAud = dish::reducer::audioOverrideFromLegacy(existing);
    mergedAud.mergeFrom(liveAud);
    existing = dish::reducer::mergeDomainsToLegacy(dish::reducer::videoOverrideFromLegacy(existing),
                                                   mergedAud);
    perPcStore_.saveOverrides(pcId, existing);
    liveOverrides_ =
        dish::reducer::mergeDomainsToLegacy(dish::reducer::videoOverrideFromLegacy(liveOverrides_),
                                            dish::reducer::AudioSettingsOverride{});
    return true;
}

} // namespace dish::composer
