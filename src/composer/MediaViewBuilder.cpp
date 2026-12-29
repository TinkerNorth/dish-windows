// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/MediaViewBuilder.h"

#include "core/util/Hex.h"
#include "composer/ScreenSessionRegistry.h"
#include "core/reducer/AudioVideoSettingsReducer.h"
#include "core/screen/MediaCrypto.h"
#include "source/screen/IScreenControlTransport.h"

#include <QStringList>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <utility>

namespace dish::composer::media_view {

models::ViewerDto buildViewerOfferDto(std::uint16_t port, const std::string& saltHex,
                                      const std::vector<models::ViewerVideoDto>& probedVideoCaps,
                                      const dish::screen::DisplayProbeInfo& display,
                                      bool supports444, const QString& linkKind) {
    const auto audioOffer = dish::reducer::buildViewerAudioOffer(display.audioChannels);

    models::ViewerDto dto;
    dto.port = static_cast<int>(port);
    dto.salt = QString::fromStdString(saltHex);
    for (models::ViewerVideoDto cap : probedVideoCaps) {
        cap.maxWidth = std::max(cap.maxWidth, display.width);
        cap.maxHeight = std::max(cap.maxHeight, display.height);
        cap.maxFps = std::max(cap.maxFps, display.refreshHz);
        cap.chroma444 = supports444;
        dto.video.append(std::move(cap));
    }

    dto.display.width = display.width;
    dto.display.height = display.height;
    dto.display.refreshHz = display.refreshHz;
    dto.display.refreshRateX100 = display.refreshRateX100;
    dto.display.hdr10 = display.hdrActive;
    dto.display.hdrCapable = display.hdrCapable;
    dto.display.maxLuminanceNits = display.maxLuminanceNits;

    dto.audio.codecs = QStringList{QStringLiteral("opus")};
    dto.audio.maxChannels = audioOffer.maxChannels;
    dto.audio.preferredChannels = audioOffer.preferredChannels;
    dto.liveAudioSwitch = audioOffer.liveAudioSwitch;
    if (dish::screen::hasHardwareAes()) {
        dto.aead = QStringList{QStringLiteral("aes256gcm"), QStringLiteral("chacha20poly1305")};
    } else {
        dto.aead = QStringList{QStringLiteral("chacha20poly1305")};
    }
    dto.link = linkKind;
    return dto;
}

source::screen::MediaStreamMetadata
buildStreamMetadata(const QString& pcId, const models::ScreenStateDto& state,
                    const source::screen::IScreenControlTransport* transport) {
    source::screen::MediaStreamMetadata meta{};
    if (transport != nullptr) {
        const auto scr = transport->hostScreenCapabilities(pcId);
        const auto snd = transport->hostSoundCapabilities(pcId);
        meta.strategyActive =
            dish::screen::parseHostDisplayStrategy(scr.strategyActive.toStdString());
        if (meta.strategyActive == dish::screen::HostDisplayStrategy::Unknown) {
            meta.strategyActive =
                dish::screen::parseHostDisplayStrategy(scr.strategyConfigured.toStdString());
        }
        meta.soundStrategyActive =
            dish::screen::parseHostSoundStrategy(snd.strategyActive.toStdString());
        if (meta.soundStrategyActive == dish::screen::HostSoundStrategy::Unknown) {
            meta.soundStrategyActive =
                dish::screen::parseHostSoundStrategy(snd.strategyConfigured.toStdString());
        }
        meta.softwareEncoder = scr.softwareEncoder;
        meta.encoderBackend = scr.encoderName.toStdString();
        if (scr.hdrActive.has_value()) {
            meta.hdr = *scr.hdrActive ? dish::screen::ScreenHdrProfile::Hdr10
                                      : dish::screen::ScreenHdrProfile::Sdr;
        }
    }
    if (state.stream.has_value()) {
        const auto& stream = *state.stream;
        if (stream.video.has_value()) {
            meta.codec = dish::screen::parseScreenCodec(stream.video->codec.toStdString());
            if (!stream.video->hdr.isEmpty()) {
                meta.hdr = dish::screen::parseScreenHdrProfile(stream.video->hdr.toStdString());
            } else if (stream.video->isHdr10()) {
                meta.hdr = dish::screen::ScreenHdrProfile::Hdr10;
            } else if (meta.hdr == dish::screen::ScreenHdrProfile::Unknown) {
                meta.hdr = dish::screen::ScreenHdrProfile::Sdr;
            }
            if (!stream.video->displayMode.isEmpty()) {
                meta.displayMode =
                    dish::screen::parseHostDisplayStrategy(stream.video->displayMode.toStdString());
            }
            if (stream.video->virtualRefreshHz > 0) {
                meta.virtualRefreshHz = static_cast<std::uint32_t>(stream.video->virtualRefreshHz);
            }
        }
        if (stream.audio.has_value() && !stream.audio->soundStrategy.isEmpty()) {
            const auto parsed =
                dish::screen::parseHostSoundStrategy(stream.audio->soundStrategy.toStdString());
            if (parsed != dish::screen::HostSoundStrategy::Unknown) {
                meta.soundStrategyActive = parsed;
            }
        }
        if (stream.telemetry.has_value()) {
            const auto& t = *stream.telemetry;
            if (!t.codec.isEmpty()) {
                const auto c = dish::screen::parseScreenCodec(t.codec.toStdString());
                if (c != dish::screen::ScreenCodec::Unknown) { meta.codec = c; }
            }
            if (!t.hdr.isEmpty()) {
                const auto h = dish::screen::parseScreenHdrProfile(t.hdr.toStdString());
                if (h != dish::screen::ScreenHdrProfile::Unknown) { meta.hdr = h; }
            }
            if (!t.displayMode.isEmpty()) {
                const auto dm = dish::screen::parseHostDisplayStrategy(t.displayMode.toStdString());
                if (dm != dish::screen::HostDisplayStrategy::Unknown) { meta.displayMode = dm; }
            }
            if (!t.strategyActive.isEmpty()) {
                const auto st =
                    dish::screen::parseHostDisplayStrategy(t.strategyActive.toStdString());
                if (st != dish::screen::HostDisplayStrategy::Unknown) { meta.strategyActive = st; }
            }
            if (!t.soundStrategyActive.isEmpty()) {
                const auto ss =
                    dish::screen::parseHostSoundStrategy(t.soundStrategyActive.toStdString());
                if (ss != dish::screen::HostSoundStrategy::Unknown) {
                    meta.soundStrategyActive = ss;
                }
            }
            if (!t.encoderName.isEmpty()) { meta.encoderBackend = t.encoderName.toStdString(); }
            if (t.hasSoftwareEncoder) { meta.softwareEncoder = t.softwareEncoder; }
        }
    }
    if (meta.displayMode == dish::screen::HostDisplayStrategy::Unknown) {
        meta.displayMode = meta.strategyActive;
    }
    if (meta.strategyActive == dish::screen::HostDisplayStrategy::Unknown) {
        meta.strategyActive = meta.displayMode;
    }
    return meta;
}

void enrichPlayWindowView(PlayWindowView& snap, const ScreenSessionRegistry& registry,
                          const source::screen::IScreenControlTransport* transport,
                          const QString& activeV8PcId, const QString& activeV8StreamId) {
    const std::int64_t curMs = registry.nowMs();
    const auto& tr = registry.transients();
    snap.stillRunningTransient = tr.stillRunningActive(curMs);
    snap.soundFailedTransient = tr.soundFailedActive(curMs);
    snap.soundOffTransient = tr.soundOffActive(curMs);
    snap.applyingSettings = tr.applyingSettingsActive(curMs);
    snap.switchingSettings = tr.switchingSettingsActive(curMs);
    snap.reconfigureNotice = QString::fromStdString(tr.activeReconfigureNotice(curMs));

    if (transport != nullptr) {
        snap.hostSoundSupported = transport->hostSoundSupported(snap.pcId);
        const auto snd = transport->hostSoundCapabilities(snap.pcId);
        snap.soundStrategyActive = snd.strategyActive;
        snap.hostSoundPeriodMs = snd.periodMs;
        const QString cfg = snd.strategyConfigured.trimmed();
        snap.soundStrategyLockedByHost =
            !cfg.isEmpty() && cfg.compare(QStringLiteral("auto"), Qt::CaseInsensitive) != 0;
    }

    const auto* entry = registry.findEntry(snap.pcId);
    if (entry == nullptr) { return; }
    snap.closingApp = entry->closingApp;
    if (!entry->stillRunningAppId.isEmpty()) {
        snap.appStillRunning = true;
        snap.stillRunningTransient = true;
        snap.stillRunningAppId = entry->stillRunningAppId;
        snap.stillRunningAppName = entry->stillRunningAppName;
    }
    if (!entry->liveState.has_value()) {
        if (entry->pendingAppId.has_value()) {
            snap.appId = *entry->pendingAppId;
            snap.appStarting = true;
        }
        return;
    }

    const models::ScreenStateDto& st = *entry->liveState;
    snap.audioPlace = st.audio.on;
    snap.audioCastName = (st.audio.on == QLatin1String("cast")) ? st.video.name : QString();
    snap.audioOn = dish::screen::parsePlaceKind(st.audio.on.toStdString());
    snap.audioRoute = dish::screen::parseAudioRoute(st.audio.route.toStdString());
    if (snap.audioOn == dish::screen::PlaceKind::Self &&
        snap.audioRoute != dish::screen::AudioRoute::None) {
        snap.mutedLocally = false;
    }
    if (st.stream.has_value()) {
        if (st.stream->audio.has_value()) {
            const auto& aud = *st.stream->audio;
            if (snap.soundChannels <= 0 && aud.channels > 0) { snap.soundChannels = aud.channels; }
            if (aud.capturedChannels > 0) { snap.soundCapturedChannels = aud.capturedChannels; }
            if (aud.bitrateKbps > 0) { snap.soundBitrateKbps = aud.bitrateKbps; }
            if (!aud.soundStrategy.isEmpty()) { snap.soundStrategyActive = aud.soundStrategy; }
            snap.soundRecovering = aud.recovering;
            if (aud.soundStrategyLocked) { snap.soundStrategyLockedByHost = true; }
        }
        if (st.stream->telemetry.has_value() &&
            !st.stream->telemetry->soundStrategyActive.isEmpty()) {
            snap.soundStrategyActive = st.stream->telemetry->soundStrategyActive;
        }
    }
    if (snap.v8AudioRoute.isEmpty() && !st.audio.route.isEmpty()) {
        snap.v8AudioRoute = models::legacyAudioRouteToV8(st.audio.route);
    }
    if (st.app.has_value()) {
        snap.appId = st.app->id;
        snap.appStarting = dish::screen::parseAppRunState(st.app->state.toStdString()) ==
                           dish::screen::AppRunState::Starting;
        for (const auto& app : st.apps) {
            if (app.id == st.app->id) {
                snap.appKind = app.kind;
                snap.appName = app.name;
                break;
            }
        }
    }
    snap.multiStream = st.multiStream;
    snap.myRole = st.myRole;
    snap.myStreamId = (activeV8PcId == snap.pcId && !activeV8StreamId.isEmpty()) ? activeV8StreamId
                                                                                 : st.myStreamId;
    snap.myInputPolicy = st.myInputPolicy;
    const auto cap = st.capacity.value_or(models::ScreenMultiStreamCapacityDto{});
    snap.activeViewerCount =
        std::max({1, st.activeViewerCount, cap.activeViewerCount,
                  static_cast<int>(st.roster.size()), static_cast<int>(st.streams.size())});
}

bool buildMediaOpenRequest(const QString& serverIp, const QString& keyHex,
                           const models::ScreenStreamDto& stream, bool serverWantsPic,
                           bool soundActive, source::screen::MediaOpenRequest& req,
                           QString& outEffectiveStrategy) {
    auto parseHexFixed = [](const QString& hex, auto& out) {
        const auto decoded = dish::util::fromHex(hex.toStdString());
        if (!decoded.has_value() || decoded->size() != out.size()) { return false; }
        std::memcpy(out.data(), decoded->data(), out.size());
        return true;
    };
    dish::screen::MediaCipher cipher = dish::screen::MediaCipher::ChaCha20Poly1305;
    if (!parseHexFixed(keyHex, req.pairingKey) || !parseHexFixed(stream.salt, req.streamSalt) ||
        !parseHexFixed(stream.viewerTag, req.offeredTag) ||
        !dish::screen::parseMediaCipher(stream.aead.toStdString(), cipher)) {
        return false;
    }

    req.hostIp = serverIp.toStdString();
    req.hostPort = static_cast<std::uint16_t>(std::clamp(stream.port, 1, 65535));
    req.offer.streamId = stream.id;
    req.offer.cipher = cipher;
    req.offer.maxFrameBytes = serverWantsPic ? stream.maxFrameBytes : 0U;
    req.offer.reportEveryFrames = static_cast<std::uint32_t>(std::max(1, stream.reportEveryFrames));
    req.offer.fps = stream.video.has_value() && stream.video->fps > 0
                        ? static_cast<std::uint32_t>(stream.video->fps)
                        : 60U;
    req.offer.hdr10 = serverWantsPic && stream.video.has_value() && stream.video->isHdr10();
    const int offeredAudioCh = stream.audio.has_value()
                                   ? stream.audio->channels
                                   : static_cast<int>(dish::screen::kSoundChannels);
    req.offer.audioChannels =
        static_cast<std::uint8_t>(dish::screen::clampAudioChannelCount(offeredAudioCh));
    req.videoCodec =
        (serverWantsPic && stream.video.has_value()) ? stream.video->codec.toStdString() : "";
    req.wantPicture = serverWantsPic;
    req.wantSoundLoop = true;
    req.soundActive = soundActive;

    outEffectiveStrategy = stream.captureStrategy;
    if (outEffectiveStrategy.isEmpty() && stream.video.has_value() &&
        !stream.video->displayMode.isEmpty()) {
        outEffectiveStrategy = stream.video->displayMode;
    }
    if (outEffectiveStrategy.isEmpty() && stream.telemetry.has_value()) {
        outEffectiveStrategy = !stream.telemetry->strategyActive.isEmpty()
                                   ? stream.telemetry->strategyActive
                                   : stream.telemetry->displayMode;
    }
    req.captureStrategy = outEffectiveStrategy.toStdString();
    return true;
}

PollDelta applyViewerReading(LiveTelemetryState& s, std::deque<LossSample>& lossHistory,
                             const source::screen::MediaViewerReading& reading, std::int64_t curMs,
                             std::uint64_t nowUs) {
    constexpr std::int64_t kLossWindowMs = 2'000LL;
    PollDelta delta{};

    if (reading.framesShown > 0U && !s.hasFirstFrame) {
        s.hasFirstFrame = true;
        delta.firstFrameJustArrived = true;
        delta.stateMoved = true;
    }
    if (reading.lastFrameUs != 0ULL && reading.lastFrameUs != s.lastSinkFrameUs) {
        s.lastSinkFrameUs = reading.lastFrameUs;
        s.lastFrameShownUs = nowUs;
    }
    if (reading.videoWidth > 0U && reading.videoHeight > 0U &&
        (s.videoWidth != static_cast<int>(reading.videoWidth) ||
         s.videoHeight != static_cast<int>(reading.videoHeight))) {
        s.videoWidth = static_cast<int>(reading.videoWidth);
        s.videoHeight = static_cast<int>(reading.videoHeight);
        delta.stateMoved = true;
    }
    if (reading.shownPerSecond > 0U && s.videoFps != static_cast<int>(reading.shownPerSecond)) {
        s.videoFps = static_cast<int>(reading.shownPerSecond);
        delta.telemetryMoved = true;
    }
    if (!reading.codec.empty()) {
        if (const QString next = QString::fromStdString(reading.codec); s.videoCodec != next) {
            s.videoCodec = next;
            delta.telemetryMoved = true;
        }
    }
    if (!reading.captureStrategy.empty()) {
        if (const QString next = QString::fromStdString(reading.captureStrategy);
            s.captureStrategy != next) {
            s.captureStrategy = next;
            delta.telemetryMoved = true;
        }
    }
    if (s.latencyUs != reading.latencyUs || s.roundTripUs != reading.roundTripUs ||
        s.decodeUs != reading.decodeUs || s.bitsPerSecond != reading.bitsPerSecond) {
        s.latencyUs = reading.latencyUs;
        s.roundTripUs = reading.roundTripUs;
        s.decodeUs = reading.decodeUs;
        s.bitsPerSecond = reading.bitsPerSecond;
        delta.telemetryMoved = true;
    }
    const int sCh = static_cast<int>(reading.soundChannels);
    const int sWait = static_cast<int>(reading.soundWaitingFrames);
    const int sWant = static_cast<int>(reading.soundWantedFrames);
    const int sPer = static_cast<int>(reading.soundEnginePeriodFrames);
    const int sDry = static_cast<int>(reading.soundUnderruns);
    if (s.soundPlaying != reading.soundPlaying || s.soundChannels != sCh ||
        s.soundWaitingFrames != sWait || s.soundWantedFrames != sWant ||
        s.soundEnginePeriodFrames != sPer ||
        s.soundUsedAudioClient3 != reading.soundUsedAudioClient3 || s.soundUnderruns != sDry) {
        s.soundPlaying = reading.soundPlaying;
        s.soundChannels = sCh;
        s.soundWaitingFrames = sWait;
        s.soundWantedFrames = sWant;
        s.soundEnginePeriodFrames = sPer;
        s.soundUsedAudioClient3 = reading.soundUsedAudioClient3;
        s.soundUnderruns = sDry;
        delta.telemetryMoved = true;
    }

    lossHistory.push_back(LossSample{curMs, reading.framesShown, reading.framesLost});
    while (lossHistory.size() > 1U && (curMs - lossHistory.front().atMs) > kLossWindowMs) {
        lossHistory.pop_front();
    }
    if (lossHistory.size() >= 2U) {
        const auto& oldest = lossHistory.front();
        const auto& newest = lossHistory.back();
        const std::uint64_t dShown =
            newest.shown >= oldest.shown ? (newest.shown - oldest.shown) : 0U;
        const std::uint64_t dLost = newest.lost >= oldest.lost ? (newest.lost - oldest.lost) : 0U;
        if (const std::uint64_t total = dShown + dLost; total > 0U) {
            const double nextLoss =
                (100.0 * static_cast<double>(dLost)) / static_cast<double>(total);
            if (!s.hasLossSample || std::abs(s.lossPercent - nextLoss) >= 0.05) {
                s.hasLossSample = true;
                s.lossPercent = nextLoss;
                delta.telemetryMoved = true;
            }
        }
    }
    if (s.hdrActive != reading.hdr10Active && reading.framesShown > 0U) {
        s.hdrActive = reading.hdr10Active;
        delta.stateMoved = true;
    }
    const bool stalled = reading.phase == source::screen::MediaViewerPhase::Stalled ||
                         reading.phase == source::screen::MediaViewerPhase::Silent;
    if (s.viewerStalled != stalled) {
        s.viewerStalled = stalled;
        delta.stateMoved = true;
    }
    if (s.cannotCapture != reading.cannotCapture) {
        s.cannotCapture = reading.cannotCapture;
        delta.stateMoved = true;
    }
    return delta;
}

} // namespace dish::composer::media_view
