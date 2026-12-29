// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/StreamSettingsMaps.h"

#include "core/reducer/AudioVideoSettingsReducer.h"

#include <QString>
#include <QVariant>

#include <optional>
#include <string>

namespace dish::qml {

dish::screen::StreamSettingsOverrides overridesFromVariantMap(const QVariantMap& values) {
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

QVariantMap overridesToVariantMap(const dish::screen::StreamSettingsOverrides& o) {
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

QVariantMap resolvedToVariantMap(const dish::screen::ResolvedStreamSettings& r) {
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

void attachHostCapsToVariantMap(QVariantMap& out, const dish::screen::HostStreamCapabilities& c) {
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

QVariantMap globalSettingsToVariantMap(const composer::StreamSettingsTierSnapshot& snap) {
    QVariantMap out = resolvedToVariantMap(snap.resolved);
    attachHostCapsToVariantMap(out, snap.hostCaps);
    out[QStringLiteral("overrides")] = overridesToVariantMap(snap.overrides);
    out[QStringLiteral("hasOverrides")] = snap.hasOverrides;
    out[QStringLiteral("hasVideoOverrides")] = snap.hasVideoOverrides;
    out[QStringLiteral("hasAudioOverrides")] = snap.hasAudioOverrides;
    out[QStringLiteral("autoDisplaySummary")] = snap.autoDisplaySummary;
    return out;
}

QVariantMap perPcSettingsToVariantMap(const composer::StreamSettingsTierSnapshot& snap) {
    QVariantMap out = resolvedToVariantMap(snap.resolved);
    attachHostCapsToVariantMap(out, snap.hostCaps);
    out[QStringLiteral("overrides")] = overridesToVariantMap(snap.overrides);
    if (snap.inherited.has_value()) {
        out[QStringLiteral("inherited")] = resolvedToVariantMap(*snap.inherited);
    }
    out[QStringLiteral("hasOverrides")] = snap.hasOverrides;
    out[QStringLiteral("hasVideoOverrides")] = snap.hasVideoOverrides;
    out[QStringLiteral("hasAudioOverrides")] = snap.hasAudioOverrides;
    out[QStringLiteral("isAllAuto")] = snap.isAllAuto;
    out[QStringLiteral("autoDisplaySummary")] = snap.autoDisplaySummary;
    return out;
}

QVariantMap perGameSettingsToVariantMap(const composer::StreamSettingsTierSnapshot& snap) {
    QVariantMap out = resolvedToVariantMap(snap.resolved);
    attachHostCapsToVariantMap(out, snap.hostCaps);
    out[QStringLiteral("overrides")] = overridesToVariantMap(snap.overrides);
    if (snap.inherited.has_value()) {
        out[QStringLiteral("inherited")] = resolvedToVariantMap(*snap.inherited);
    }
    out[QStringLiteral("hasOverrides")] = snap.hasOverrides;
    out[QStringLiteral("hasVideoOverrides")] = snap.hasVideoOverrides;
    out[QStringLiteral("hasAudioOverrides")] = snap.hasAudioOverrides;
    out[QStringLiteral("autoDisplaySummary")] = snap.autoDisplaySummary;
    return out;
}

QVariantMap liveSettingsToVariantMap(const composer::StreamSettingsTierSnapshot& snap) {
    QVariantMap out = resolvedToVariantMap(snap.resolved);
    attachHostCapsToVariantMap(out, snap.hostCaps);
    out[QStringLiteral("liveOverrides")] = overridesToVariantMap(snap.overrides);
    out[QStringLiteral("hasLiveOverrides")] = snap.hasOverrides;
    out[QStringLiteral("hasLiveVideoOverrides")] = snap.hasVideoOverrides;
    out[QStringLiteral("hasLiveAudioOverrides")] = snap.hasAudioOverrides;
    out[QStringLiteral("autoDisplaySummary")] = snap.autoDisplaySummary;
    out[QStringLiteral("isMoonlight")] = snap.isMoonlight;
    out[QStringLiteral("isAllAuto")] = snap.isAllAuto;
    return out;
}

} // namespace dish::qml
