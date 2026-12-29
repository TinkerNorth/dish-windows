// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/PlayViewMaps.h"

namespace dish::qml {

QVariantMap moonlightCountersToVariantMap(const composer::MoonlightMediaCountersView& c) {
    if (!c.valid) { return {}; }
    QVariantMap out;
    out[QStringLiteral("decodeUs")] = static_cast<qulonglong>(c.decodeUs);
    out[QStringLiteral("bitsPerSecond")] = static_cast<qulonglong>(c.bitsPerSecond);
    out[QStringLiteral("shownPerSecond")] = c.shownPerSecond;
    return out;
}

QVariantMap extractPlayStatsFields(const QVariantMap& playState, const QString& pcId) {
    if (!pcId.isEmpty() && playState.value(QStringLiteral("pcId")).toString() != pcId) {
        return {};
    }
    QVariantMap out;
    for (const char* key : {"videoWidth",
                            "videoHeight",
                            "videoFps",
                            "codec",
                            "captureStrategy",
                            "latencyUs",
                            "roundTripUs",
                            "decodeUs",
                            "bitsPerSecond",
                            "hasLossSample",
                            "lossPercent",
                            "audioTelemetryState",
                            "telemetryLine1",
                            "telemetryLine2",
                            "telemetryLine3",
                            "telemetryLine4",
                            "telemetryCompact",
                            "pictureFigures",
                            "soundPlaying",
                            "soundChannels",
                            "soundCapturedChannels",
                            "soundBitrateKbps",
                            "soundStrategyActive",
                            "soundStrategyLockedByHost",
                            "soundRecovering",
                            "soundOutputDeviceName",
                            "soundOutputDeviceChannels",
                            "soundWaitingFrames",
                            "soundWantedFrames",
                            "soundEnginePeriodFrames",
                            "soundUsedAudioClient3",
                            "soundUnderruns",
                            "hdrActive"}) {
        const QString k = QString::fromLatin1(key);
        out[k] = playState.value(k);
    }
    return out;
}

} // namespace dish::qml
