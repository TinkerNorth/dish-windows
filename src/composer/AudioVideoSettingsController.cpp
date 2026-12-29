// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/AudioVideoSettingsController.h"

#include "source/screen/DisplayProbe.h"

namespace dish::composer {

AudioVideoSettingsController::AudioVideoSettingsController(QObject* parent) : QObject(parent) {
    cachedDisplayProbe_ = source::screen::probeTargetDisplay(nullptr);
}

bool AudioVideoSettingsController::refreshDisplayProbe(void* hwnd) {
    const auto next = source::screen::probeTargetDisplay(hwnd);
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

dish::screen::StreamSettingsOverrides
AudioVideoSettingsController::overridesFromVariantMap(const QVariantMap& values) {
    dish::screen::StreamSettingsOverrides o;
    const auto readStr = [&](const char* key) -> std::optional<std::string> {
        const QString k = QLatin1String(key);
        if (!values.contains(k)) { return std::nullopt; }
        const QVariant v = values.value(k);
        if (v.isNull() || !v.isValid()) { return std::nullopt; }
        const QString s = v.toString().trimmed();
        if (s.isEmpty() || s == QLatin1String("inherit")) { return std::nullopt; }
        return s.toStdString();
    };
    const auto readInt = [&](const char* key) -> std::optional<int> {
        const QString k = QLatin1String(key);
        if (!values.contains(k)) { return std::nullopt; }
        const QVariant v = values.value(k);
        if (v.isNull() || !v.isValid()) { return std::nullopt; }
        if (v.typeId() == QMetaType::QString && v.toString() == QLatin1String("inherit")) {
            return std::nullopt;
        }
        const int n = v.toInt();
        if (n < 0) { return std::nullopt; }
        return n;
    };

    o.resolution = readStr("resolution");
    if (!o.resolution.has_value() && (values.contains(QStringLiteral("maxWidth")) ||
                                      values.contains(QStringLiteral("maxHeight")))) {
        const int mw = values.value(QStringLiteral("maxWidth"), 0).toInt();
        const int mh = values.value(QStringLiteral("maxHeight"), 0).toInt();
        if (mw > 0 || mh > 0) {
            o.resolution = dish::screen::resolutionTokenFromDimensions(mw, mh);
        } else {
            o.resolution = std::string("auto");
        }
    }
    o.refreshRateHz = readInt("refreshRateHz");
    if (!o.refreshRateHz.has_value() && values.contains(QStringLiteral("maxFps"))) {
        o.refreshRateHz = readInt("maxFps");
    }
    if (const auto rawHdr = readStr("hdr"); rawHdr.has_value()) {
        o.hdr = std::string(
            dish::reducer::hdrPreferenceWire(dish::reducer::parseHdrPreference(*rawHdr)));
    }
    o.maxBitrateKbps = readInt("maxBitrateKbps");
    o.pacingMode = readStr("pacingMode");
    o.codec = readStr("codec");
    o.chroma = readStr("chroma");
    o.audioChannels = readInt("audioChannels");
    o.soundStrategy = readStr("soundStrategy");
    o.displayStrategy = readStr("displayStrategy");
    o.sessionMode = readStr("sessionMode");
    o.sanitizeInPlace();
    return o;
}

QVariantMap AudioVideoSettingsController::overridesToVariantMap(
    const dish::screen::StreamSettingsOverrides& o) {
    QVariantMap m;
    if (o.resolution.has_value()) {
        m[QStringLiteral("resolution")] = QString::fromStdString(*o.resolution);
    }
    if (o.refreshRateHz.has_value()) { m[QStringLiteral("refreshRateHz")] = *o.refreshRateHz; }
    if (o.maxBitrateKbps.has_value()) { m[QStringLiteral("maxBitrateKbps")] = *o.maxBitrateKbps; }
    if (o.hdr.has_value()) { m[QStringLiteral("hdr")] = QString::fromStdString(*o.hdr); }
    if (o.codec.has_value()) { m[QStringLiteral("codec")] = QString::fromStdString(*o.codec); }
    if (o.chroma.has_value()) { m[QStringLiteral("chroma")] = QString::fromStdString(*o.chroma); }
    if (o.audioChannels.has_value()) { m[QStringLiteral("audioChannels")] = *o.audioChannels; }
    if (o.soundStrategy.has_value()) {
        m[QStringLiteral("soundStrategy")] = QString::fromStdString(*o.soundStrategy);
    }
    if (o.pacingMode.has_value()) {
        m[QStringLiteral("pacingMode")] = QString::fromStdString(*o.pacingMode);
    }
    if (o.displayStrategy.has_value()) {
        m[QStringLiteral("displayStrategy")] = QString::fromStdString(*o.displayStrategy);
    }
    if (o.sessionMode.has_value()) {
        m[QStringLiteral("sessionMode")] = QString::fromStdString(*o.sessionMode);
    }
    return m;
}

QVariantMap
AudioVideoSettingsController::resolvedToVariantMap(const dish::screen::ResolvedStreamSettings& r) {
    QVariantMap m;
    m[QStringLiteral("resolution")] = QString::fromStdString(r.resolution);
    m[QStringLiteral("maxWidth")] = (r.resolution == "auto") ? 0 : r.effectiveWidth;
    m[QStringLiteral("maxHeight")] = (r.resolution == "auto") ? 0 : r.effectiveHeight;
    m[QStringLiteral("effectiveWidth")] = r.effectiveWidth;
    m[QStringLiteral("effectiveHeight")] = r.effectiveHeight;
    m[QStringLiteral("refreshRateHz")] = r.refreshRateHz;
    m[QStringLiteral("maxFps")] = r.refreshRateHz;
    m[QStringLiteral("effectiveFps")] = r.effectiveFps;
    m[QStringLiteral("effectiveRefreshRateX100")] = r.effectiveRefreshRateX100;
    m[QStringLiteral("hdr")] = QString::fromStdString(r.hdr);
    m[QStringLiteral("effectiveHdr10")] = r.effectiveHdr10;
    m[QStringLiteral("maxBitrateKbps")] = r.maxBitrateKbps;
    m[QStringLiteral("effectiveMoonlightBitrateKbps")] = r.effectiveMoonlightBitrateKbps;
    m[QStringLiteral("effectiveSatelliteAutoStartMbps")] =
        r.effectiveSatelliteAutoBitrate.startMbps;
    m[QStringLiteral("effectiveSatelliteAutoCeilingMbps")] =
        r.effectiveSatelliteAutoBitrate.ceilingMbps;
    m[QStringLiteral("pacingMode")] = QString::fromStdString(r.pacingMode);
    m[QStringLiteral("effectivePacingMode")] = QString::fromStdString(r.effectivePacingMode);
    m[QStringLiteral("codec")] = QString::fromStdString(r.codec);
    m[QStringLiteral("chroma")] = QString::fromStdString(r.chroma);
    m[QStringLiteral("effectiveChroma")] = QString::fromStdString(r.effectiveChroma);
    m[QStringLiteral("audioChannels")] = r.audioChannels;
    m[QStringLiteral("effectiveAudioChannels")] = r.effectiveAudioChannels;
    m[QStringLiteral("soundStrategy")] = QString::fromStdString(r.soundStrategy);
    m[QStringLiteral("displayStrategy")] = QString::fromStdString(r.displayStrategy);
    m[QStringLiteral("sessionMode")] = QString::fromStdString(r.sessionMode);
    const auto srcStr = [](dish::screen::StreamSettingSource s) {
        const auto sv = dish::screen::streamSettingSourceName(s);
        return QString::fromLatin1(sv.data(), static_cast<qsizetype>(sv.size()));
    };
    m[QStringLiteral("resolutionSource")] = srcStr(r.resolutionSource);
    m[QStringLiteral("refreshRateSource")] = srcStr(r.refreshRateSource);
    m[QStringLiteral("hdrSource")] = srcStr(r.hdrSource);
    m[QStringLiteral("maxBitrateSource")] = srcStr(r.maxBitrateSource);
    m[QStringLiteral("pacingModeSource")] = srcStr(r.pacingModeSource);
    m[QStringLiteral("codecSource")] = srcStr(r.codecSource);
    m[QStringLiteral("chromaSource")] = srcStr(r.chromaSource);
    m[QStringLiteral("audioChannelsSource")] = srcStr(r.audioChannelsSource);
    m[QStringLiteral("soundStrategySource")] = srcStr(r.soundStrategySource);
    m[QStringLiteral("displayStrategySource")] = srcStr(r.displayStrategySource);
    m[QStringLiteral("sessionModeSource")] = srcStr(r.sessionModeSource);
    return m;
}

void AudioVideoSettingsController::attachHostCapsToVariantMap(
    QVariantMap& out, const dish::screen::HostStreamCapabilities& c) {
    out[QStringLiteral("supportsHdr")] = c.supportsHdr;
    out[QStringLiteral("supportsVirtualDisplay")] = c.supportsVirtualDisplay;
    out[QStringLiteral("supportsAv1")] = c.supportsAv1;
    out[QStringLiteral("supportsHevc")] = c.supportsHevc;
    out[QStringLiteral("supportsPyroWave")] = c.supportsPyroWave;
    out[QStringLiteral("supportsChroma444")] = c.supportsChroma444;
    out[QStringLiteral("isMoonlight")] = c.isMoonlight;
    out[QStringLiteral("virtualDisplayMaxWidth")] = c.virtualDisplayMaxWidth;
    out[QStringLiteral("virtualDisplayMaxHeight")] = c.virtualDisplayMaxHeight;
    out[QStringLiteral("virtualDisplayMaxRefreshHz")] = c.virtualDisplayMaxRefreshHz;
    out[QStringLiteral("physicalMaxRefreshHz")] = c.physicalMaxRefreshHz;
    out[QStringLiteral("liveReconfigureSupported")] = c.liveReconfigureSupported;
    out[QStringLiteral("maxAudioChannels")] = c.maxAudioChannels;
}

QVariantMap AudioVideoSettingsController::globalSettings(
    const dish::screen::HostStreamCapabilities& defaultCaps) const {
    const auto overrides = globalStore_.load();
    const auto resolved = dish::screen::resolveStreamSettings(overrides, {}, {}, {},
                                                              cachedDisplayProbe_, defaultCaps);
    QVariantMap out = resolvedToVariantMap(resolved);
    attachHostCapsToVariantMap(out, defaultCaps);
    out[QStringLiteral("overrides")] = overridesToVariantMap(overrides);
    out[QStringLiteral("hasOverrides")] = !overrides.isEmpty();
    out[QStringLiteral("hasVideoOverrides")] =
        !dish::reducer::videoOverrideFromLegacy(overrides).isEmpty();
    out[QStringLiteral("hasAudioOverrides")] =
        !dish::reducer::audioOverrideFromLegacy(overrides).isEmpty();
    out[QStringLiteral("autoDisplaySummary")] = autoDisplaySummary();
    return out;
}

void AudioVideoSettingsController::saveGlobalSettings(const QVariantMap& values) {
    auto overrides = overridesFromVariantMap(values);
    overrides.stripRedundantAutoInPlace();
    globalStore_.save(overrides);
}

void AudioVideoSettingsController::resetGlobalSettings() { globalStore_.reset(); }

QVariantMap AudioVideoSettingsController::perPcSettings(
    const QString& pcId, const dish::screen::HostStreamCapabilities& hostCaps) const {
    const auto global = globalStore_.load();
    const auto perPc = perPcStore_.overridesFor(pcId);
    const auto inherited =
        dish::screen::resolveStreamSettings(global, {}, {}, {}, cachedDisplayProbe_, hostCaps);
    const auto resolved =
        dish::screen::resolveStreamSettings(global, perPc, {}, {}, cachedDisplayProbe_, hostCaps);
    QVariantMap out = resolvedToVariantMap(resolved);
    attachHostCapsToVariantMap(out, hostCaps);
    out[QStringLiteral("overrides")] = overridesToVariantMap(perPc);
    out[QStringLiteral("inherited")] = resolvedToVariantMap(inherited);
    out[QStringLiteral("hasOverrides")] = !perPc.isEmpty();
    out[QStringLiteral("hasVideoOverrides")] =
        !dish::reducer::videoOverrideFromLegacy(perPc).isEmpty();
    out[QStringLiteral("hasAudioOverrides")] =
        !dish::reducer::audioOverrideFromLegacy(perPc).isEmpty();
    out[QStringLiteral("isAllAuto")] = perPc.isEmpty() && global.isEmpty();
    out[QStringLiteral("autoDisplaySummary")] = autoDisplaySummary();
    return out;
}

void AudioVideoSettingsController::savePerPcSettings(const QString& pcId,
                                                     const QVariantMap& values) {
    if (pcId.isEmpty()) { return; }
    perPcStore_.saveOverrides(pcId, overridesFromVariantMap(values));
}

void AudioVideoSettingsController::resetPerPcSettings(const QString& pcId) {
    if (pcId.isEmpty()) { return; }
    perPcStore_.resetOverrides(pcId);
}

QVariantMap AudioVideoSettingsController::perGameSettings(
    const QString& pcId, const QString& appId,
    const dish::screen::HostStreamCapabilities& hostCaps) const {
    const auto global = globalStore_.load();
    const auto perPc = perPcStore_.overridesFor(pcId);
    const auto perGame = perGameStore_.overridesFor(pcId, appId);
    const auto inherited =
        dish::screen::resolveStreamSettings(global, perPc, {}, {}, cachedDisplayProbe_, hostCaps);
    const auto resolved = dish::screen::resolveStreamSettings(global, perPc, perGame, {},
                                                              cachedDisplayProbe_, hostCaps);
    QVariantMap out = resolvedToVariantMap(resolved);
    attachHostCapsToVariantMap(out, hostCaps);
    out[QStringLiteral("overrides")] = overridesToVariantMap(perGame);
    out[QStringLiteral("inherited")] = resolvedToVariantMap(inherited);
    out[QStringLiteral("hasOverrides")] = !perGame.isEmpty();
    out[QStringLiteral("hasVideoOverrides")] =
        !dish::reducer::videoOverrideFromLegacy(perGame).isEmpty();
    out[QStringLiteral("hasAudioOverrides")] =
        !dish::reducer::audioOverrideFromLegacy(perGame).isEmpty();
    out[QStringLiteral("autoDisplaySummary")] = autoDisplaySummary();
    return out;
}

void AudioVideoSettingsController::savePerGameSettings(const QString& pcId, const QString& appId,
                                                       const QVariantMap& values) {
    if (pcId.isEmpty() || appId.isEmpty()) { return; }
    perGameStore_.saveOverrides(pcId, appId, overridesFromVariantMap(values));
}

void AudioVideoSettingsController::resetPerGameSettings(const QString& pcId, const QString& appId) {
    if (pcId.isEmpty() || appId.isEmpty()) { return; }
    perGameStore_.resetOverrides(pcId, appId);
}

QVariantMap
AudioVideoSettingsController::liveSettings(const QString& pcId, const QString& appId,
                                           const dish::screen::HostStreamCapabilities& hostCaps,
                                           bool isMoonlight) const {
    const auto resolved = resolveFor(pcId, appId, cachedDisplayProbe_, hostCaps, true);
    QVariantMap out = resolvedToVariantMap(resolved);
    attachHostCapsToVariantMap(out, hostCaps);
    out[QStringLiteral("liveOverrides")] = overridesToVariantMap(liveOverrides_);
    out[QStringLiteral("hasLiveOverrides")] = !liveOverrides_.isEmpty();
    out[QStringLiteral("hasLiveVideoOverrides")] =
        !dish::reducer::videoOverrideFromLegacy(liveOverrides_).isEmpty();
    out[QStringLiteral("hasLiveAudioOverrides")] =
        !dish::reducer::audioOverrideFromLegacy(liveOverrides_).isEmpty();
    out[QStringLiteral("autoDisplaySummary")] = autoDisplaySummary();
    out[QStringLiteral("isMoonlight")] = isMoonlight;
    out[QStringLiteral("isAllAuto")] =
        liveOverrides_.isEmpty() && perGameStore_.overridesFor(pcId, appId).isEmpty() &&
        perPcStore_.overridesFor(pcId).isEmpty() && globalStore_.load().isEmpty();
    return out;
}

LiveSettingsApplyResult
AudioVideoSettingsController::applyLivePatch(const QString& pcId, const QString& appId,
                                             const QVariantMap& values,
                                             const dish::screen::DisplayProbeInfo& display,
                                             const dish::screen::HostStreamCapabilities& hostCaps) {
    cachedDisplayProbe_ = display;
    const auto prev = hasActiveLiveResolved_ ? activeLiveResolved_
                                             : resolveFor(pcId, appId, display, hostCaps, true);
    if (values.isEmpty()) {
        liveOverrides_ = dish::screen::StreamSettingsOverrides{};
    } else {
        liveOverrides_.mergeFrom(overridesFromVariantMap(values));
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
