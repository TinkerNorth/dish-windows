// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#endif

#include "source/screen/ScreenSessionCoordinator.h"

#include "Network/ConnectionStore.h"
#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"
#include "Util/Hex.h"
#include "core/reducer/AudioVideoSettingsReducer.h"
#include "core/reducer/MultiStreamSessionReducer.h"
#include "core/screen/MediaCrypto.h"
#include "source/screen/DisplayProbe.h"
#include "source/screen/ScreenVideoDecoder.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QLocale>
#include <QLoggingCategory>
#include <QMetaObject>
#include <QPointer>
#include <QScreen>
#include <QSet>
#include <QTimer>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

namespace dish::source::screen {

namespace {

Q_LOGGING_CATEGORY(lcScreenCoord, "dish.screen.session")

constexpr int kViewerPollIntervalMs = 250;
constexpr int kCastPollIntervalMs = 2'000;
constexpr int kQuitFlushTimeoutMs = 400;
constexpr std::int64_t kEndingExpiryMs = 10LL * 60LL * 1'000LL;
constexpr std::int64_t kSilentRegetCooldownMs = 3'000LL;
constexpr std::int64_t kLossWindowMs = 2'000LL;
constexpr std::int64_t kTelemetryEmitIntervalMs = 500LL;
constexpr std::int64_t kApplyingSettingsTimeoutMs = 4'000LL;
constexpr std::int64_t kSwitchingSettingsTimeoutMs = 6'000LL;
constexpr std::int64_t kSleepResumeWindowMs = 15'000LL;
constexpr std::array<std::int64_t, 5> kRestartBackoffMs{250LL, 500LL, 1'000LL, 2'000LL, 2'000LL};

QString probeLinkKindForTargetIp(const QString& targetIp) {
#ifdef _WIN32
    if (targetIp.isEmpty()) { return QStringLiteral("wifi"); }
    struct sockaddr_in destAddr{};
    destAddr.sin_family = AF_INET;
    const QByteArray ipUtf8 = targetIp.toUtf8();
    if (::inet_pton(AF_INET, ipUtf8.constData(), &destAddr.sin_addr) != 1) {
        return QStringLiteral("wifi");
    }
    const HMODULE mod = ::LoadLibraryExW(L"iphlpapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (mod == nullptr) { return QStringLiteral("wifi"); }

    using GetBestInterfaceExFn = DWORD(WINAPI*)(struct sockaddr*, PDWORD);
    using GetIfEntry2Fn = NETIO_STATUS(NETIOAPI_API_*)(PMIB_IF_ROW2);
    const auto getBestIf =
        reinterpret_cast<GetBestInterfaceExFn>(::GetProcAddress(mod, "GetBestInterfaceEx"));
    const auto getIfEntry2 = reinterpret_cast<GetIfEntry2Fn>(::GetProcAddress(mod, "GetIfEntry2"));

    QString link = QStringLiteral("wifi");
    if (getBestIf != nullptr && getIfEntry2 != nullptr) {
        DWORD bestIdx = 0U;
        if (getBestIf(reinterpret_cast<struct sockaddr*>(&destAddr), &bestIdx) == NO_ERROR &&
            bestIdx != 0U) {
            MIB_IF_ROW2 row;
            std::memset(&row, 0, sizeof(row));
            row.InterfaceIndex = bestIdx;
            if (getIfEntry2(&row) == NO_ERROR) {
                if (row.Type == IF_TYPE_ETHERNET_CSMACD) {
                    link = QStringLiteral("ethernet");
                } else if (row.Type == IF_TYPE_IEEE80211) {
                    link = QStringLiteral("wifi");
                }
            }
        }
    }
    ::FreeLibrary(mod);
    return link;
#else
    (void)targetIp;
    return QStringLiteral("wifi");
#endif
}

models::ScreenQuickSettingsPostDto
buildQuickSettingsPostDto(const dish::screen::ResolvedStreamSettings& r, bool includeAllExplicit,
                          bool audioOnly = false) {
    models::ScreenQuickSettingsPostDto qs;
    if (!audioOnly) {
        if (includeAllExplicit || r.resolution != "auto") {
            qs.maxWidth = (r.resolution == "auto") ? 0 : r.effectiveWidth;
            qs.maxHeight = (r.resolution == "auto") ? 0 : r.effectiveHeight;
        }
        if (includeAllExplicit || r.refreshRateHz > 0) { qs.maxFps = r.refreshRateHz; }
        if (includeAllExplicit || r.maxBitrateKbps > 0) { qs.maxBitrateKbps = r.maxBitrateKbps; }
        if (includeAllExplicit || r.hdr != "auto") { qs.hdr = QString::fromStdString(r.hdr); }
        if (includeAllExplicit || r.codec != "auto") { qs.codec = QString::fromStdString(r.codec); }
        // Satellite accepts only concrete "420"|"444" and "lowest_latency"|"balanced"|"smooth"
        // (never "auto"), so always emit the resolved effective tokens.
        if (includeAllExplicit || r.chroma != "auto") {
            qs.chroma = QString::fromStdString(r.effectiveChroma);
        }
        if (includeAllExplicit || r.pacingMode != "auto") {
            qs.pacingMode = QString::fromStdString(r.effectivePacingMode);
        }
        if (includeAllExplicit || r.displayStrategy != "auto") {
            qs.displayStrategy = QString::fromStdString(r.displayStrategy);
        }
    }
    if (includeAllExplicit || r.audioChannels > 0) { qs.audioChannels = r.audioChannels; }
    if (includeAllExplicit || r.soundStrategy != "auto") {
        qs.soundStrategy = QString::fromStdString(r.soundStrategy);
    }
    return qs;
}

QString appDisplayNameFor(const QList<models::ScreenAppDto>& liveApps,
                          const QList<models::ScreenAppDto>& rememberedApps, const QString& appId) {
    for (const auto& app : liveApps) {
        if (app.id == appId && !app.name.isEmpty()) { return app.name; }
    }
    for (const auto& app : rememberedApps) {
        if (app.id == appId && !app.name.isEmpty()) { return app.name; }
    }
    return appId;
}

template <std::size_t N> bool parseHexFixed(const QString& hex, std::array<std::uint8_t, N>& out) {
    const auto decoded = dish::util::fromHex(hex.toStdString());
    if (!decoded.has_value() || decoded->size() != N) { return false; }
    std::memcpy(out.data(), decoded->data(), N);
    return true;
}

} // namespace

ScreenSessionCoordinator::ScreenSessionCoordinator(net::WifiConnectionManager* wifi,
                                                   net::ConnectionStore* store, QObject* parent)
    : QObject(parent), wifi_(wifi), store_(store), viewerPollTimer_(new QTimer(this)),
      castPollTimer_(new QTimer(this)), transientTimer_(new QTimer(this)) {
    viewerPollTimer_->setInterval(kViewerPollIntervalMs);
    QObject::connect(viewerPollTimer_, &QTimer::timeout, this,
                     &ScreenSessionCoordinator::onViewerPollTick);

    castPollTimer_->setInterval(kCastPollIntervalMs);
    QObject::connect(castPollTimer_, &QTimer::timeout, this,
                     &ScreenSessionCoordinator::onCastPollTick);

    transientTimer_->setSingleShot(true);
    QObject::connect(transientTimer_, &QTimer::timeout, this,
                     &ScreenSessionCoordinator::onTransientTimerTimeout);

    seedRememberedGrants();

    if (wifi_ != nullptr) {
        QObject::connect(wifi_, &net::WifiConnectionManager::poolChanged, this,
                         &ScreenSessionCoordinator::syncConnectionsFromPool);
        QObject::connect(wifi_, &net::WifiConnectionManager::screenGrantChanged, this,
                         &ScreenSessionCoordinator::onScreenGrantChanged);
        QObject::connect(wifi_, &net::WifiConnectionManager::screenStateEpochChanged, this,
                         &ScreenSessionCoordinator::onScreenStateEpochChanged);
    }
}

ScreenSessionCoordinator::~ScreenSessionCoordinator() { shutdownForQuit(); }

std::int64_t ScreenSessionCoordinator::nowMs() const {
    if (clockMsOverride_) { return clockMsOverride_(); }
    return steadyNowMs();
}

std::int64_t ScreenSessionCoordinator::steadyNowMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

std::uint64_t ScreenSessionCoordinator::steadyNowUs() noexcept {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

QString ScreenSessionCoordinator::acceptLanguageHeader() {
    const QStringList langs = QLocale::system().uiLanguages();
    if (!langs.isEmpty() && !langs.first().trimmed().isEmpty()) { return langs.first().trimmed(); }
    return QStringLiteral("en");
}

QString ScreenSessionCoordinator::pcLabelFor(const QString& pcId) const {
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

bool ScreenSessionCoordinator::pcIsLiveAndGranted(const QString& pcId) const {
    if (wifi_ == nullptr) { return false; }
    const auto* conn = wifi_->get(pcId);
    return conn != nullptr && conn->state() == net::SessionState::Live && conn->screenGranted();
}

bool ScreenSessionCoordinator::holdsViewerFor(const QString& pcId) const {
    return !activeViewerPcId_.isEmpty() && activeViewerPcId_ == pcId && activeStreamId_ != 0U;
}

dish::screen::ScreenWriteContext
ScreenSessionCoordinator::writeContextFor(const QString& pcId) const {
    dish::screen::ScreenWriteContext ctx;
    const auto it = entries_.constFind(pcId);
    if (it != entries_.constEnd()) {
        const auto& liveState = it->liveState;
        if (liveState.has_value()) {
            const models::ScreenStateDto& st = *liveState;
            ctx.hasCurrentApp = st.app.has_value() && !st.app->id.isEmpty();
            ctx.videoOn = dish::screen::parsePlaceKind(st.video.on.toStdString());
            ctx.audioOn = dish::screen::parsePlaceKind(st.audio.on.toStdString());
            ctx.audioRoute = dish::screen::parseAudioRoute(st.audio.route.toStdString());
        }
    }
    ctx.holdsViewer = holdsViewerFor(pcId);
    if (ctx.holdsViewer) { ctx.activeStreamId = activeStreamId_; }
    return ctx;
}

void ScreenSessionCoordinator::attachSmtcWindow(void* hwnd) {
    if (hwnd == nullptr) {
        smtc_.detach();
        return;
    }
    QPointer<ScreenSessionCoordinator> self(this);
    smtc_.attachWindow(
        hwnd,
        [self] {
            if (self == nullptr) { return; }
            QMetaObject::invokeMethod(
                self,
                [self] {
                    if (self != nullptr) { self->onSmtcPlayPressed(); }
                },
                Qt::QueuedConnection);
        },
        [self] {
            if (self == nullptr) { return; }
            QMetaObject::invokeMethod(
                self,
                [self] {
                    if (self != nullptr) { self->onSmtcPausePressed(); }
                },
                Qt::QueuedConnection);
        });
    updateSmtcState();
}

void ScreenSessionCoordinator::setSmtcTitle(const QString& title) {
    const QString cleaned =
        title.trimmed().isEmpty() ? QStringLiteral("PC sound") : title.trimmed();
    if (smtcTitle_ == cleaned) { return; }
    smtcTitle_ = cleaned;
    updateSmtcState();
}

ScreenVideoSink* ScreenSessionCoordinator::videoSink() const noexcept {
    return viewer_ ? &viewer_->videoSink() : nullptr;
}

bool ScreenSessionCoordinator::isVisibleInSession(const QString& pcId) const {
    const auto it = entries_.constFind(pcId);
    return it != entries_.constEnd() && it->visibleInSession;
}

PcScreenSnapshot ScreenSessionCoordinator::snapshotFor(const QString& pcId) const {
    PcScreenSnapshot snap;
    snap.pcId = pcId;
    const auto it = entries_.constFind(pcId);
    if (it == entries_.constEnd()) { return snap; }
    const PcEntry& entry = it.value();
    snap.visibleInSession = entry.visibleInSession;
    snap.hasLiveState = entry.liveState.has_value();
    if (entry.liveState.has_value()) { snap.liveState = *entry.liveState; }
    snap.rememberedApps = entry.rememberedApps;
    snap.pendingAppId = entry.pendingAppId;
    snap.localPictureEnding = entry.localPictureEnding;
    snap.closingApp = entry.closingApp;
    snap.closingAppId = entry.closingAppId;
    snap.appStillRunning = !entry.stillRunningAppId.isEmpty();
    snap.stillRunningAppId = entry.stillRunningAppId;
    snap.stillRunningAppName = entry.stillRunningAppName;
    snap.holdsViewer = holdsViewerFor(pcId);
    snap.castTargets = entry.castTargets;
    snap.castTargetsSearching = entry.castTargetsSearching;
    snap.tvOverlayMode = entry.liveState.has_value() && !entry.liveState->overlayMode.isEmpty()
                             ? entry.liveState->overlayMode
                             : entry.tvOverlayMode;
    return snap;
}

PlayWindowSnapshot ScreenSessionCoordinator::playWindowSnapshot() const {
    PlayWindowSnapshot snap;
    snap.open = playWindowOpen_;
    snap.pcId = playWindowPcId_;
    if (!playWindowOpen_ || playWindowPcId_.isEmpty()) { return snap; }

    const std::int64_t curMs = nowMs();
    snap.hasFirstFrame = hasFirstFrame_;
    snap.viewerStalled = viewerStalled_;
    snap.cannotCapture = cannotCapture_;
    snap.stillRunningTransient = curMs < stillRunningUntilMs_;
    snap.soundFailedTransient = curMs < soundFailedUntilMs_;
    snap.soundOffTransient = curMs < soundOffUntilMs_;
    snap.applyingSettings = curMs < applyingSettingsUntilMs_;
    snap.switchingSettings = curMs < switchingSettingsUntilMs_;
    if (curMs < reconfigureNoticeUntilMs_) { snap.reconfigureNotice = reconfigureNotice_; }
    snap.mutedLocally = mutedLocally_;
    snap.userLocalSoundMuted = userLocalSoundMuted_;
    snap.audioReceiving = activeHasSound_ && activeViewerPcId_ == playWindowPcId_;
    snap.soundPlaying = soundPlaying_;
    snap.soundChannels = soundChannels_;
    snap.soundWaitingFrames = soundWaitingFrames_;
    snap.soundWantedFrames = soundWantedFrames_;
    snap.soundEnginePeriodFrames = soundEnginePeriodFrames_;
    snap.soundUsedAudioClient3 = soundUsedAudioClient3_;
    snap.soundUnderruns = soundUnderruns_;
    if (viewer_ != nullptr) {
        snap.soundOutputDeviceName = QString::fromStdString(viewer_->activeAudioEndpointName());
        snap.soundOutputDeviceChannels = static_cast<int>(viewer_->activeAudioEndpointChannels());
    }
    if (snap.soundOutputDeviceChannels <= 0) {
        snap.soundOutputDeviceChannels = probeTargetDisplay(targetPlayHwnd_).audioChannels;
    }
    snap.v8AudioRoute = activeV8AudioRoute_;
    snap.v8AudioSource = activeV8AudioSource_;
    snap.videoWidth = videoWidth_;
    snap.videoHeight = videoHeight_;
    snap.videoFps = videoFps_;
    snap.codec = videoCodec_;
    snap.captureStrategy = captureStrategy_;
    snap.latencyUs = latencyUs_;
    snap.roundTripUs = roundTripUs_;
    snap.decodeUs = decodeUs_;
    snap.bitsPerSecond = bitsPerSecond_;
    snap.hasLossSample = hasLossSample_;
    snap.lossPercent = lossPercent_;
    snap.hdrActive = hdrActive_;

    if (wifi_ != nullptr) {
        if (const auto* conn = wifi_->get(playWindowPcId_); conn != nullptr) {
            snap.hostSoundSupported = conn->hostSoundSupported();
            const auto& snd = conn->hostSoundCapabilities();
            snap.soundStrategyActive = snd.strategyActive;
            snap.hostSoundPeriodMs = snd.periodMs;
            const QString cfg = snd.strategyConfigured.trimmed();
            snap.soundStrategyLockedByHost =
                !cfg.isEmpty() && cfg.compare(QStringLiteral("auto"), Qt::CaseInsensitive) != 0;
        }
    }

    const auto it = entries_.constFind(playWindowPcId_);
    if (it != entries_.constEnd()) {
        const PcEntry& entry = it.value();
        snap.closingApp = entry.closingApp;
        if (!entry.stillRunningAppId.isEmpty()) {
            snap.appStillRunning = true;
            snap.stillRunningTransient = true;
            snap.stillRunningAppId = entry.stillRunningAppId;
            snap.stillRunningAppName = entry.stillRunningAppName;
        }
        if (entry.liveState.has_value()) {
            const models::ScreenStateDto& st = *entry.liveState;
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
                    if (snap.soundChannels <= 0 && aud.channels > 0) {
                        snap.soundChannels = aud.channels;
                    }
                    if (aud.capturedChannels > 0) {
                        snap.soundCapturedChannels = aud.capturedChannels;
                    }
                    if (aud.bitrateKbps > 0) { snap.soundBitrateKbps = aud.bitrateKbps; }
                    if (!aud.soundStrategy.isEmpty()) {
                        snap.soundStrategyActive = aud.soundStrategy;
                    }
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
            snap.myStreamId = (activeV8PcId_ == playWindowPcId_ && !activeV8StreamId_.isEmpty())
                                  ? activeV8StreamId_
                                  : st.myStreamId;
            snap.myInputPolicy = st.myInputPolicy;
            const auto cap = st.capacity.value_or(models::ScreenMultiStreamCapacityDto{});
            snap.activeViewerCount =
                std::max({1, st.activeViewerCount, cap.activeViewerCount,
                          static_cast<int>(st.roster.size()), static_cast<int>(st.streams.size())});
        } else if (entry.pendingAppId.has_value()) {
            snap.appId = *entry.pendingAppId;
            snap.appStarting = true;
        }
    }
    return snap;
}

QString ScreenSessionCoordinator::soundAlonePcId() const {
    if (!activeHasPicture_ && activeHasSound_ && !activeViewerPcId_.isEmpty()) {
        return activeViewerPcId_;
    }
    return {};
}

dish::screen::ScreenTelemetrySnapshot ScreenSessionCoordinator::telemetrySnapshot() const {
    if (viewer_ != nullptr) { return viewer_->telemetrySnapshot(); }
    return {};
}

QString ScreenSessionCoordinator::soundAlonePcName() const {
    const QString pcId = soundAlonePcId();
    return pcId.isEmpty() ? QString() : pcLabelFor(pcId);
}

void ScreenSessionCoordinator::seedRememberedGrants() {
    if (store_ == nullptr) { return; }
    for (const auto& grant : store_->screenGrants().all()) {
        if (!grant.granted || grant.id.isEmpty()) { continue; }
        PcEntry& entry = entries_[grant.id];
        entry.visibleInSession = true;
        entry.rememberedApps = grant.apps;
    }
}

void ScreenSessionCoordinator::syncConnectionsFromPool() {
    if (wifi_ == nullptr || shuttingDown_) { return; }
    bool anyChanged = false;

    // Detect forgotten PCs (removed from both remembered and live connections).
    QSet<QString> knownIds;
    for (const auto& rem : wifi_->remembered()) { knownIds.insert(rem.id); }
    for (auto it = wifi_->connections().cbegin(); it != wifi_->connections().cend(); ++it) {
        knownIds.insert(it.key());
    }
    for (auto it = entries_.begin(); it != entries_.end();) {
        if (!knownIds.contains(it.key())) {
            const QString goneId = it.key();
            if (activeViewerPcId_ == goneId) { stopActiveViewer(/*closePlayWin=*/true); }
            if (awaitingRestartPcId_ == goneId) { clearAwaitingRestart(); }
            if (playWindowPcId_ == goneId) {
                playWindowOpen_ = false;
                playWindowPcId_.clear();
            }
            if (smtcPausedPcId_ == goneId) { smtcPausedPcId_.clear(); }
            if (targetPickerPcId_ == goneId) {
                targetPickerPcId_.clear();
                castPollTimer_->stop();
            }
            it = entries_.erase(it);
            anyChanged = true;
        } else {
            ++it;
        }
    }

    for (auto it = wifi_->connections().cbegin(); it != wifi_->connections().cend(); ++it) {
        const QString& pcId = it.key();
        const net::WifiConnection* conn = it.value();
        if (conn == nullptr) { continue; }
        const bool isLive = conn->state() == net::SessionState::Live;
        const bool isLinking = conn->state() == net::SessionState::Linking;
        const bool isFaltering = conn->state() == net::SessionState::Faltering;

        if (conn->screenGranted()) {
            PcEntry& entry = entries_[pcId];
            if (!entry.visibleInSession) {
                entry.visibleInSession = true;
                anyChanged = true;
            }
        }

        auto entryIt = entries_.find(pcId);
        if (entryIt == entries_.end()) { continue; }
        PcEntry& entry = entryIt.value();

        if (isLive) {
            if (entry.lastSessionRevision != conn->sessionRevision()) {
                entry.lastSessionRevision = conn->sessionRevision();
                entry.liveState.reset();
                entry.lastSeenSoundEndedEpoch = 0U;
                entry.orphanCleanupSent = false;
                entry.closingApp = false;
                entry.closingAppId.clear();
                entry.stillRunningAppId.clear();
                entry.stillRunningAppName.clear();
                if (conn->screenGranted()) {
                    requestScreenState(pcId);
                    tryResumePendingSleepSession(pcId);
                } else if (entry.pendingAppId.has_value()) {
                    // Connected without screen grant -> forget buffered play press.
                    entry.pendingAppId.reset();
                    anyChanged = true;
                }
            } else if (conn->screenGranted()) {
                tryResumePendingSleepSession(pcId);
            }
        } else if (!isLinking && !isFaltering) {
            // Link dropped / disconnected / stale.
            const bool hadLive = entry.liveState.has_value() || entry.pendingAppId.has_value() ||
                                 holdsViewerFor(pcId) || playWindowPcId_ == pcId;
            clearPcLiveState(pcId, /*clearPending=*/true);
            if (hadLive) { anyChanged = true; }
        }
    }

    updateSmtcState();
    updateDisplayAwake(steadyNowUs());
    updateSoundAloneState();
    if (anyChanged) { emit changed(); }
}

void ScreenSessionCoordinator::onScreenGrantChanged(const QString& pcId) {
    if (wifi_ == nullptr || shuttingDown_) { return; }
    const auto* conn = wifi_->get(pcId);
    if (conn == nullptr) { return; }

    if (conn->screenGranted()) {
        PcEntry& entry = entries_[pcId];
        entry.visibleInSession = true;
        entry.orphanCleanupSent = false;
        if (conn->state() == net::SessionState::Live) { requestScreenState(pcId); }
    } else if (entries_.contains(pcId)) {
        clearPcLiveState(pcId, /*clearPending=*/true);
    }

    updateSmtcState();
    updateDisplayAwake(steadyNowUs());
    updateSoundAloneState();
    emit changed();
}

void ScreenSessionCoordinator::onScreenStateEpochChanged(const QString& pcId, std::uint32_t epoch) {
    if (shuttingDown_ || !pcIsLiveAndGranted(pcId)) { return; }
    const auto it = entries_.constFind(pcId);
    if (it != entries_.constEnd()) {
        const PcEntry& entry = it.value();
        if (entry.liveState.has_value() && entry.liveState->epoch == epoch) { return; }
    }
    requestScreenState(pcId);
}

void ScreenSessionCoordinator::requestScreenState(const QString& pcId) {
    if (wifi_ == nullptr || shuttingDown_ || !pcIsLiveAndGranted(pcId)) { return; }
    PcEntry& entry = entries_[pcId];
    if (entry.fetchInFlight) {
        entry.fetchQueued = true;
        return;
    }
    entry.fetchInFlight = true;
    entry.fetchQueued = false;

    QPointer<ScreenSessionCoordinator> self(this);
    const bool sent = wifi_->fetchScreenState(
        pcId, acceptLanguageHeader(), [self, pcId](const models::ScreenStateDto& state) {
            if (self == nullptr || self->shuttingDown_) { return; }
            auto it = self->entries_.find(pcId);
            if (it == self->entries_.end()) { return; }
            it->fetchInFlight = false;
            const bool requeue = it->fetchQueued;
            it->fetchQueued = false;
            self->applyScreenStateReply(pcId, state, WritePurpose::Generic, QString());
            if (requeue) { self->requestScreenState(pcId); }
        });
    if (!sent) { entry.fetchInFlight = false; }
}

bool ScreenSessionCoordinator::ensureViewer() {
    if (viewer_) { return true; }
    viewer_ = ScreenViewer::bind();
    if (!viewer_) {
        qCWarning(lcScreenCoord) << "failed to bind ScreenViewer UDP socket";
        return false;
    }
    emit videoSinkChanged();
    return true;
}

std::optional<models::ViewerDto> ScreenSessionCoordinator::buildViewerDto(const QString& pcId) {
    if (!ensureViewer()) { return std::nullopt; }
    if (!videoCapsProbed_) {
        probedVideoCaps_ = probeViewerVideoCapabilities();
        videoCapsProbed_ = true;
    }

    const dish::screen::DisplayProbeInfo display = probeTargetDisplay(targetPlayHwnd_);
    const bool supports444 = ScreenVideoDecoder::supportsYuv444();
    const auto audioOffer = dish::reducer::buildViewerAudioOffer(display.audioChannels);

    models::ViewerDto dto;
    dto.port = static_cast<int>(viewer_->port());
    dto.salt = QString::fromStdString(viewer_->saltHex());
    for (models::ViewerVideoDto cap : probedVideoCaps_) {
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
    QString targetIp;
    if (wifi_ != nullptr && !pcId.isEmpty()) {
        if (const auto* conn = wifi_->get(pcId); conn != nullptr) { targetIp = conn->server().ip; }
    }
    dto.link = probeLinkKindForTargetIp(targetIp);
    return dto;
}

void ScreenSessionCoordinator::stopOtherPcMediaBeforeTaking(const QString& nextPcId) {
    const QString prevPcId = !activeViewerPcId_.isEmpty()
                                 ? activeViewerPcId_
                                 : (playWindowOpen_ ? playWindowPcId_ : QString());
    if (prevPcId.isEmpty() || prevPcId == nextPcId) { return; }
    auto ctx = writeContextFor(prevPcId);
    if ((activeViewerPcId_ == prevPcId && activeHasPicture_) ||
        (playWindowOpen_ && playWindowPcId_ == prevPcId)) {
        ctx.videoOn = dish::screen::PlaceKind::Self;
    }
    if (activeViewerPcId_ == prevPcId && activeHasSound_ && !activeHasPicture_) {
        ctx.audioOn = dish::screen::PlaceKind::Self;
        ctx.audioRoute = dish::screen::AudioRoute::Device;
    }
    const auto stopDelta =
        dish::screen::writeForUserAct(dish::screen::UserAct::AnotherPcTookMedia, ctx);
    if (awaitingRestartPcId_ == prevPcId) { clearAwaitingRestart(); }
    stopActiveViewer(/*closePlayWin=*/true);
    if (!stopDelta.empty()) { sendDeltaWrite(prevPcId, stopDelta, WritePurpose::SwitchAway); }
}

bool ScreenSessionCoordinator::sendDeltaWrite(const QString& pcId,
                                              const dish::screen::ScreenDeltaWrite& delta,
                                              WritePurpose purpose,
                                              const QString& requestedTarget) {
    if (wifi_ == nullptr || shuttingDown_ || delta.empty() || !pcIsLiveAndGranted(pcId)) {
        return false;
    }

    models::ScreenPostDto write;
    if (delta.app.has_value()) { write.app = QString::fromStdString(*delta.app); }
    if (delta.video.has_value()) { write.video = QString::fromStdString(*delta.video); }
    if (delta.audio.has_value()) { write.audio = QString::fromStdString(*delta.audio); }

    const bool addingPicture = delta.video.has_value() && *delta.video == "self" &&
                               (!holdsViewerFor(pcId) || !activeHasPicture_);
    const bool addingSound = delta.audio.has_value() && *delta.audio == "self" &&
                             (!holdsViewerFor(pcId) || !activeHasSound_);
    if (delta.keep.has_value() && !addingPicture && !addingSound) { write.keep = delta.keep; }

    if (delta.needsViewer) {
        const auto viewerDto = buildViewerDto(pcId);
        if (!viewerDto.has_value()) {
            if (purpose == WritePurpose::PlayApp || purpose == WritePurpose::ShowHere) {
                PcEntry& entry = entries_[pcId];
                setLocalPictureEnding(entry, dish::screen::EndReason::ViewerFailed, nowMs());
                if (playWindowPcId_ == pcId) {
                    playWindowOpen_ = false;
                    playWindowPcId_.clear();
                }
                emit changed();
            }
            return false;
        }
        write.viewer = *viewerDto;
    }

    if (settingsResolver_ &&
        (purpose == WritePurpose::PlayApp || purpose == WritePurpose::ShowHere)) {
        const dish::screen::DisplayProbeInfo display = probeTargetDisplay(targetPlayHwnd_);
        const dish::screen::ResolvedStreamSettings resolved =
            settingsResolver_(pcId, requestedTarget, display);
        const auto qs = buildQuickSettingsPostDto(resolved, /*includeAllExplicit=*/false);
        if (!qs.isEmpty()) { write.quickSettings = qs; }
        if (resolved.sessionMode != "auto") {
            write.sessionMode = QString::fromStdString(resolved.sessionMode);
        }
    }

    PcEntry& entry = entries_[pcId];
    ++entry.writesInFlight;
    QPointer<ScreenSessionCoordinator> self(this);
    const bool sent = wifi_->postScreenAction(
        pcId, acceptLanguageHeader(), write,
        [self, pcId, purpose, requestedTarget](const models::ScreenStateDto& state) {
            if (self == nullptr || self->shuttingDown_) { return; }
            if (auto it = self->entries_.find(pcId); it != self->entries_.end()) {
                if (it->writesInFlight > 0) { --it->writesInFlight; }
            }
            self->applyScreenStateReply(pcId, state, purpose, requestedTarget);
        });
    if (!sent && entry.writesInFlight > 0) { --entry.writesInFlight; }
    return sent;
}

void ScreenSessionCoordinator::applyScreenStateReply(const QString& pcId,
                                                     const models::ScreenStateDto& state,
                                                     WritePurpose purpose,
                                                     const QString& requestedTarget) {
    auto it = entries_.find(pcId);
    if (it == entries_.end()) { return; }
    PcEntry& entry = it.value();

    const std::int64_t curMs = nowMs();
    expireLocalEndings(curMs);

    if (!state.reachable || state.httpStatus != 200) {
        handleScreenErrorReply(pcId, state, purpose, requestedTarget);
        scheduleNextTransient(curMs);
        updateSmtcState();
        updateDisplayAwake(steadyNowUs());
        updateSoundAloneState();
        emit changed();
        return;
    }

    models::ScreenStateDto enriched = state;
    if (wifi_ != nullptr && !wifi_->deviceId().isEmpty()) {
        const QString selfId = wifi_->deviceId();
        for (auto& st : enriched.streams) {
            if (st.deviceId == selfId) {
                st.isSelf = true;
                if (enriched.myStreamId.isEmpty()) { enriched.myStreamId = st.streamId; }
                if (enriched.myRole.isEmpty()) { enriched.myRole = st.role; }
                if (enriched.myInputPolicy.isEmpty()) { enriched.myInputPolicy = st.inputPolicy; }
            }
        }
        for (auto& r : enriched.roster) {
            if (r.deviceId == selfId) { r.isSelf = true; }
        }
    }
    entry.liveState = std::move(enriched);
    if (!state.apps.isEmpty()) { entry.rememberedApps = state.apps; }

    // Reconcile closing / stillRunning app status from authoritative server state.
    if (entry.closingApp && !entry.closingAppId.isEmpty()) {
        bool stillRunning = false;
        bool serverMarkedStillRunning = false;
        QString matchedName;
        for (const auto& app : state.apps) {
            if (app.id == entry.closingAppId) {
                matchedName = app.name;
                stillRunning = app.running;
                if (app.running && app.closeState == QLatin1String("stillRunning")) {
                    serverMarkedStillRunning = true;
                }
                break;
            }
        }
        if (!stillRunning) {
            entry.closingApp = false;
            entry.closingAppId.clear();
            entry.closingStartedMs = 0;
            entry.stillRunningAppId.clear();
            entry.stillRunningAppName.clear();
        } else if (serverMarkedStillRunning) {
            const QString closedId = entry.closingAppId;
            entry.closingApp = false;
            entry.closingAppId.clear();
            entry.closingStartedMs = 0;
            entry.stillRunningAppId = closedId;
            entry.stillRunningAppName =
                matchedName.isEmpty()
                    ? appDisplayNameFor(state.apps, entry.rememberedApps, closedId)
                    : matchedName;
        }
    }
    // Honor unsolicited server closeState == "stillRunning" and auto-clear once the app exits.
    if (!entry.stillRunningAppId.isEmpty()) {
        bool stillRunning = false;
        for (const auto& app : state.apps) {
            if (app.id == entry.stillRunningAppId && app.running) {
                stillRunning = true;
                if (!app.name.isEmpty()) { entry.stillRunningAppName = app.name; }
                break;
            }
        }
        if (!stillRunning) {
            entry.stillRunningAppId.clear();
            entry.stillRunningAppName.clear();
        }
    } else if (!entry.closingApp) {
        for (const auto& app : state.apps) {
            if (app.running && app.closeState == QLatin1String("stillRunning")) {
                entry.stillRunningAppId = app.id;
                entry.stillRunningAppName = app.name.isEmpty() ? app.id : app.name;
                break;
            }
        }
    }

    // Clear stale local picture ending once picture is active again.
    if (dish::screen::parsePlaceKind(state.video.on.toStdString()) !=
        dish::screen::PlaceKind::None) {
        entry.localPictureEnding.reset();
        entry.localEndingSetMs = 0;
    }

    // Deduplicated sound-ending notifications (play-states.md §When a sound ends).
    if (state.ended.has_value()) {
        const auto endedWhat = dish::screen::parseEndedWhat(state.ended->what.toStdString());
        if (endedWhat == dish::screen::EndedWhat::Sound &&
            state.ended->epoch != entry.lastSeenSoundEndedEpoch) {
            entry.lastSeenSoundEndedEpoch = state.ended->epoch;
            const auto reason = dish::screen::endReasonFromName(state.ended->reason.toStdString());
            const auto notice =
                dish::screen::soundEndingNoticeFor(endedWhat, reason, /*isTv=*/false);
            if (notice != dish::screen::SoundEndingNotice::None) {
                if (playWindowOpen_ && playWindowPcId_ == pcId) {
                    if (notice == dish::screen::SoundEndingNotice::CouldNotPlaySound) {
                        armTransient(soundFailedUntilMs_, curMs);
                    } else if (notice == dish::screen::SoundEndingNotice::SoundStopped) {
                        armTransient(soundOffUntilMs_, curMs);
                    } else {
                        armTransient(soundOffUntilMs_, curMs);
                        emitOrDeferSoundNotice(pcId, notice);
                    }
                } else {
                    emitOrDeferSoundNotice(pcId, notice);
                }
            }
        }
    }

    if (purpose == WritePurpose::ApplyQuickSettings) {
        applyingSettingsUntilMs_ = 0;
        if (state.stream.has_value() && state.stream->id == activeStreamId_) {
            switchingSettingsUntilMs_ = 0;
        }
    }

    reconcileViewerForState(pcId, state);

    // If a buffered tile press was waiting for this PC to connect and answer
    // /api/screen, execute it now.
    if (purpose == WritePurpose::Generic && entry.pendingAppId.has_value()) {
        executePendingPlayIfReady(pcId);
    }

    scheduleNextTransient(curMs);
    updateSmtcState();
    updateDisplayAwake(steadyNowUs());
    updateSoundAloneState();
    emit changed();
}

void ScreenSessionCoordinator::handleScreenErrorReply(const QString& pcId,
                                                      const models::ScreenStateDto& state,
                                                      WritePurpose purpose,
                                                      const QString& requestedTarget) {
    auto it = entries_.find(pcId);
    if (it == entries_.end()) { return; }
    PcEntry& entry = it.value();
    const std::int64_t curMs = nowMs();
    const QString code = state.code.value_or(QString());
    const QString error = state.error.value_or(QString());

    entry.pendingAppId.reset();

    if (state.httpStatus == 403 && code == QLatin1String("SCREEN_NOT_GRANTED")) {
        clearPcLiveState(pcId, /*clearPending=*/true);
        return;
    }

    if (state.httpStatus == 404 && error == QLatin1String("unknownTarget")) {
        QString goneName;
        for (const auto& t : entry.castTargets) {
            if (t.id == requestedTarget) {
                goneName = t.name;
                break;
            }
        }
        entry.castTargets.erase(
            std::remove_if(entry.castTargets.begin(), entry.castTargets.end(),
                           [&](const models::CastTargetDto& t) { return t.id == requestedTarget; }),
            entry.castTargets.end());
        setLocalPictureEnding(entry, dish::screen::EndReason::CastTargetGone, curMs);
        emit castTargetGone(pcId, requestedTarget, goneName);
        if (targetPickerPcId_ == pcId) { onCastPollTick(); }
        return;
    }

    if (state.httpStatus == 404 && error == QLatin1String("unknownApp")) {
        setLocalPictureEnding(entry, dish::screen::EndReason::LaunchFailed, curMs);
        if (playWindowPcId_ == pcId && !activeHasPicture_) {
            playWindowOpen_ = false;
            playWindowPcId_.clear();
        }
        requestScreenState(pcId);
        return;
    }

    if (purpose == WritePurpose::SoundToggle) {
        if (playWindowOpen_ && playWindowPcId_ == pcId) {
            armTransient(soundFailedUntilMs_, curMs);
        } else {
            emitOrDeferSoundNotice(pcId, dish::screen::SoundEndingNotice::CouldNotPlaySound);
        }
        return;
    }

    if (purpose == WritePurpose::PlayApp || purpose == WritePurpose::ShowHere ||
        purpose == WritePurpose::ShowOnCast) {
        setLocalPictureEnding(entry,
                              purpose == WritePurpose::PlayApp
                                  ? dish::screen::EndReason::LaunchFailed
                                  : dish::screen::EndReason::CaptureFailed,
                              curMs);
        if (playWindowPcId_ == pcId && !activeHasPicture_) {
            playWindowOpen_ = false;
            playWindowPcId_.clear();
        }
    }
}

void ScreenSessionCoordinator::reconcileViewerForState(const QString& pcId,
                                                       const models::ScreenStateDto& state) {
    auto it = entries_.find(pcId);
    if (it == entries_.end()) { return; }
    PcEntry& entry = it.value();

    const auto videoOn = dish::screen::parsePlaceKind(state.video.on.toStdString());
    const auto audioOn = dish::screen::parsePlaceKind(state.audio.on.toStdString());
    const bool serverWantsPic = (videoOn == dish::screen::PlaceKind::Self);
    const bool serverWantsSound = (audioOn == dish::screen::PlaceKind::Self);

    if (!serverWantsPic && !serverWantsSound) {
        // Law MS-1: a v8 stream opened via HTTP 201 must NOT be torn down by a
        // follow-up legacy GET /api/screen reporting video.on == "none".
        dish::reducer::MultiStreamPcState msState{};
        if (activeV8PcId_ == pcId && !activeV8StreamId_.isEmpty()) {
            dish::reducer::ActiveV8Stream activeV8{};
            activeV8.streamId = activeV8StreamId_.toStdString();
            activeV8.createdAtMs = activeV8CreatedAtMs_;
            activeV8.hasVideo = activeV8HasVideo_;
            activeV8.hasAudio = activeV8HasAudio_;
            activeV8.mediaStreamId = activeStreamId_;
            msState.ownStream = std::move(activeV8);
            msState.phase = activeV8HasVideo_ ? dish::reducer::MultiStreamPhase::LiveHere
                                              : dish::reducer::MultiStreamPhase::SoundAlone;
        }
        bool listedInV8 = false;
        if (!activeV8StreamId_.isEmpty()) {
            for (const auto& s : state.streams) {
                if (s.streamId == activeV8StreamId_) {
                    listedInV8 = true;
                    break;
                }
            }
        }
        const auto action = dish::reducer::reconcileViewerOnLegacyState(
            msState, dish::reducer::LegacyVideoOn::None,
            state.stream.has_value() && state.stream->id != 0U, listedInV8, nowMs());
        if (action == dish::reducer::ViewerReconcileAction::Keep) { return; }

        if (awaitingRestartPcId_ == pcId) { clearAwaitingRestart(); }
        if (activeViewerPcId_ == pcId) { stopActiveViewer(/*closePlayWin=*/true); }
        if (playWindowPcId_ == pcId && entry.writesInFlight == 0) {
            playWindowOpen_ = false;
            playWindowPcId_.clear();
        }
        if (smtcPausedPcId_ == pcId && audioOn == dish::screen::PlaceKind::Other) {
            smtcPausedPcId_.clear();
        }
        return;
    }

    // Server claims video.on == "self" or audio.on == "self". Verify viewerTag
    // matches this running process's ScreenViewer; otherwise it is an orphaned
    // "self" left behind by a prior run and must be reconciled once (only when
    // no write of our own is in flight, per satellite/docs/contract.md §Keys).
    const bool tagMatches =
        viewer_ != nullptr && state.stream.has_value() && state.stream->id != 0U &&
        state.stream->viewerTag.compare(QString::fromStdString(viewer_->tagHex()),
                                        Qt::CaseInsensitive) == 0;
    if (!tagMatches) {
        if (awaitingRestartPcId_ == pcId) { clearAwaitingRestart(); }
        if (playWindowPcId_ == pcId && !activeHasPicture_ && entry.writesInFlight == 0) {
            playWindowOpen_ = false;
            playWindowPcId_.clear();
        }
        if (!entry.orphanCleanupSent && entry.writesInFlight == 0) {
            entry.orphanCleanupSent = true;
            const auto cleanup = dish::screen::writeForUserAct(
                dish::screen::UserAct::ReconcileOrphanedSelf, writeContextFor(pcId));
            if (!cleanup.empty()) { sendDeltaWrite(pcId, cleanup, WritePurpose::ReconcileOrphan); }
        }
        return;
    }

    entry.orphanCleanupSent = false;
    const models::ScreenStreamDto& stream = *state.stream;

    // A GET /api/screen issued right after END restarted may race ahead of the
    // host creating the replacement stream and return the just-ended stream.id.
    // Wait for the bounded backoff retry / epoch push instead of re-opening the
    // dead id (which ViewerIdentity::deriveOnce would refuse as ViewerFailed).
    if (awaitingRestartPcId_ == pcId && stream.id == awaitingRestartOldStreamId_) { return; }
    if (awaitingRestartPcId_ == pcId) { clearAwaitingRestart(); }

    (void)openOrUpdateViewerFromOffer(pcId, stream, serverWantsPic, serverWantsSound, &state);
}

bool ScreenSessionCoordinator::openOrUpdateViewerFromOffer(
    const QString& pcId, const models::ScreenStreamDto& stream, bool serverWantsPic,
    bool serverWantsSound, const models::ScreenStateDto* optionalState) {
    auto it = entries_.find(pcId);
    if (it == entries_.end()) { return false; }
    PcEntry& entry = it.value();
    if (!ensureViewer() || stream.id == 0U) { return false; }

    // Already open on this exact stream.id: refresh metadata, sound, live audio
    // channel count, video decoder/fps, and window flags.
    if (activeViewerPcId_ == pcId && activeStreamId_ == stream.id) {
        if (optionalState != nullptr) { publishViewerMetadata(pcId, *optionalState); }
        viewer_->setSound(serverWantsSound && !userLocalSoundMuted_);
        if (stream.audio.has_value() && stream.audio->channels > 0) {
            const auto nextCh = static_cast<std::uint8_t>(
                dish::screen::clampAudioChannelCount(stream.audio->channels));
            viewer_->setAudioChannels(nextCh);
        }
        const bool wasPicture = activeHasPicture_;
        activeHasPicture_ = serverWantsPic;
        activeHasSound_ = serverWantsSound;
        if (serverWantsPic && stream.video.has_value()) {
            const bool nextHdr = stream.video->isHdr10();
            const QString nextCodec = stream.video->codec;
            const bool codecOrPictureChanged = !wasPicture ||
                                               (!nextCodec.isEmpty() && nextCodec != videoCodec_) ||
                                               (nextHdr != hdrActive_);
            hdrActive_ = nextHdr;
            if (!nextCodec.isEmpty()) { videoCodec_ = nextCodec; }
            if (codecOrPictureChanged && !videoCodec_.isEmpty()) {
                viewer_->reconfigureVideoDecoder(videoCodec_.toStdString(), hdrActive_);
            }
            if (stream.video->fps > 0 && stream.video->fps != videoFps_) {
                videoFps_ = stream.video->fps;
                viewer_->updateTargetFps(static_cast<std::uint32_t>(stream.video->fps));
            }
        } else if (!serverWantsPic && wasPicture) {
            viewer_->stopVideoPipelineOnly();
        }
        if (serverWantsPic) {
            playWindowOpen_ = true;
            playWindowPcId_ = pcId;
            smtcPausedPcId_.clear();
        } else if (playWindowPcId_ == pcId) {
            playWindowOpen_ = false;
            playWindowPcId_.clear();
        }
        return true;
    }

    // Opening a new stream.id on our ScreenViewer.
    if (store_ == nullptr || wifi_ == nullptr) { return false; }
    const auto* conn = wifi_->get(pcId);
    const auto keyHex = store_->sharedKey(pcId);
    if (conn == nullptr || !keyHex.has_value()) { return false; }

    std::array<std::uint8_t, dish::screen::kMediaKeyBytes> pairingKey{};
    dish::screen::StreamSalt streamSalt{};
    dish::screen::ViewerTag offeredTag{};
    dish::screen::MediaCipher cipher = dish::screen::MediaCipher::ChaCha20Poly1305;
    if (!parseHexFixed(*keyHex, pairingKey) || !parseHexFixed(stream.salt, streamSalt) ||
        !parseHexFixed(stream.viewerTag, offeredTag) ||
        !dish::screen::parseMediaCipher(stream.aead.toStdString(), cipher)) {
        qCWarning(lcScreenCoord) << "malformed screen stream offer from" << pcId;
        if (serverWantsPic) {
            setLocalPictureEnding(entry, dish::screen::EndReason::ViewerFailed, nowMs());
            if (playWindowPcId_ == pcId) {
                playWindowOpen_ = false;
                playWindowPcId_.clear();
            }
            dish::screen::ScreenDeltaWrite stopWrite;
            stopWrite.video = "none";
            sendDeltaWrite(pcId, stopWrite, WritePurpose::StopPicture);
        }
        return false;
    }

    const QByteArray ipUtf8 = conn->server().ip.toUtf8();
    const MediaEndpoint host = ScreenMediaSocket::parseIpv4(
        ipUtf8.constData(), static_cast<std::uint16_t>(std::clamp(stream.port, 1, 65535)));

    dish::screen::StreamOffer offer{};
    offer.streamId = stream.id;
    offer.cipher = cipher;
    offer.maxFrameBytes = serverWantsPic ? stream.maxFrameBytes : 0U;
    offer.reportEveryFrames = static_cast<std::uint32_t>(std::max(1, stream.reportEveryFrames));
    offer.fps = stream.video.has_value() && stream.video->fps > 0
                    ? static_cast<std::uint32_t>(stream.video->fps)
                    : 60U;
    offer.hdr10 = serverWantsPic && stream.video.has_value() && stream.video->isHdr10();
    const int offeredAudioCh = stream.audio.has_value()
                                   ? stream.audio->channels
                                   : static_cast<int>(dish::screen::kSoundChannels);
    offer.audioChannels =
        static_cast<std::uint8_t>(dish::screen::clampAudioChannelCount(offeredAudioCh));

    const std::string videoCodec =
        (serverWantsPic && stream.video.has_value()) ? stream.video->codec.toStdString() : "";
    QString effectiveStrategy = stream.captureStrategy;
    if (effectiveStrategy.isEmpty() && stream.video.has_value() &&
        !stream.video->displayMode.isEmpty()) {
        effectiveStrategy = stream.video->displayMode;
    }
    if (effectiveStrategy.isEmpty() && stream.telemetry.has_value()) {
        if (!stream.telemetry->strategyActive.isEmpty()) {
            effectiveStrategy = stream.telemetry->strategyActive;
        } else if (!stream.telemetry->displayMode.isEmpty()) {
            effectiveStrategy = stream.telemetry->displayMode;
        }
    }
    const std::string strategy = effectiveStrategy.toStdString();
    // Always arm a paused SoundDecodeLoop (WASAPI stays closed until setSound(true))
    // so a video-only stream can gain sound later on the same stream.id.
    const bool wantSoundLoop = true;

    QPointer<ScreenSessionCoordinator> self(this);
    const std::uint32_t openedStreamId = stream.id;
    const bool opened = viewer_->open(
        offer, pairingKey, streamSalt, offeredTag, host, videoCodec, serverWantsPic, wantSoundLoop,
        serverWantsSound && !userLocalSoundMuted_,
        [self, pcId, openedStreamId](ScreenAudioOutput::StopCause cause) {
            if (self == nullptr) { return; }
            QMetaObject::invokeMethod(
                self,
                [self, pcId, openedStreamId, cause] {
                    if (self != nullptr) {
                        self->onAudioSystemStopped(pcId, openedStreamId, cause);
                    }
                },
                Qt::QueuedConnection);
        },
        strategy);

    if (!opened) {
        qCWarning(lcScreenCoord) << "ScreenViewer::open failed for" << pcId << "stream"
                                 << stream.id;
        if (serverWantsPic) {
            setLocalPictureEnding(entry, dish::screen::EndReason::ViewerFailed, nowMs());
            if (playWindowPcId_ == pcId) {
                playWindowOpen_ = false;
                playWindowPcId_.clear();
            }
            dish::screen::ScreenDeltaWrite stopWrite;
            stopWrite.video = "none";
            sendDeltaWrite(pcId, stopWrite, WritePurpose::StopPicture);
        } else if (serverWantsSound) {
            dish::screen::ScreenDeltaWrite stopWrite;
            stopWrite.audio = "none";
            sendDeltaWrite(pcId, stopWrite, WritePurpose::SoundToggle);
            emitOrDeferSoundNotice(pcId, dish::screen::SoundEndingNotice::CouldNotPlaySound);
        }
        return false;
    }

    activeViewerPcId_ = pcId;
    activeStreamId_ = stream.id;
    activeHasPicture_ = serverWantsPic;
    activeHasSound_ = serverWantsSound;
    hasFirstFrame_ = false;
    viewerStalled_ = false;
    cannotCapture_ = false;
    lastSinkFrameUs_ = 0ULL;
    lastFrameShownUs_ = steadyNowUs();
    lastSilentRegetMs_ = 0;
    videoWidth_ = stream.video.has_value() ? stream.video->width : 0;
    videoHeight_ = stream.video.has_value() ? stream.video->height : 0;
    videoFps_ = stream.video.has_value() ? stream.video->fps : 0;
    videoCodec_ = stream.video.has_value() ? stream.video->codec : QString();
    captureStrategy_ = std::move(effectiveStrategy);
    latencyUs_ = dish::screen::kUnknownUs;
    roundTripUs_ = dish::screen::kUnknownUs;
    decodeUs_ = dish::screen::kUnknownUs;
    bitsPerSecond_ = 0U;
    hasLossSample_ = false;
    lossPercent_ = 0.0;
    lossHistory_.clear();
    lastTelemetryEmitMs_ = 0;
    if (serverWantsSound) { mutedLocally_ = false; }
    hdrActive_ = offer.hdr10;
    if (optionalState != nullptr) { publishViewerMetadata(pcId, *optionalState); }

    if (serverWantsPic) {
        playWindowOpen_ = true;
        playWindowPcId_ = pcId;
        smtcPausedPcId_.clear();
    } else if (playWindowPcId_ == pcId) {
        playWindowOpen_ = false;
        playWindowPcId_.clear();
    }

    if (!viewerPollTimer_->isActive()) { viewerPollTimer_->start(); }
    return true;
}

void ScreenSessionCoordinator::stopActiveViewer(bool closePlayWin) {
    if (viewer_) { viewer_->stopStream(); }
    viewerPollTimer_->stop();
    activeViewerPcId_.clear();
    activeStreamId_ = 0U;
    activeHasPicture_ = false;
    activeHasSound_ = false;
    activeV8PcId_.clear();
    activeV8StreamId_.clear();
    activeV8CreatedAtMs_ = 0;
    activeV8HasVideo_ = false;
    activeV8HasAudio_ = false;
    activeV8AudioRoute_.clear();
    activeV8AudioSource_.clear();
    hasFirstFrame_ = false;
    viewerStalled_ = false;
    cannotCapture_ = false;
    videoWidth_ = 0;
    videoHeight_ = 0;
    videoFps_ = 0;
    videoCodec_.clear();
    captureStrategy_.clear();
    latencyUs_ = dish::screen::kUnknownUs;
    roundTripUs_ = dish::screen::kUnknownUs;
    decodeUs_ = dish::screen::kUnknownUs;
    bitsPerSecond_ = 0U;
    hasLossSample_ = false;
    lossPercent_ = 0.0;
    lossHistory_.clear();
    lastTelemetryEmitMs_ = 0;
    mutedLocally_ = false;
    userLocalSoundMuted_ = false;
    soundPlaying_ = false;
    soundChannels_ = 0;
    soundWaitingFrames_ = 0;
    soundWantedFrames_ = 0;
    soundEnginePeriodFrames_ = 0;
    soundUsedAudioClient3_ = false;
    soundUnderruns_ = 0;
    hdrActive_ = false;
    lastSinkFrameUs_ = 0ULL;
    lastFrameShownUs_ = 0ULL;
    if (closePlayWin) {
        playWindowOpen_ = false;
        playWindowPcId_.clear();
        applyingSettingsUntilMs_ = 0;
        switchingSettingsUntilMs_ = 0;
        reconfigureNotice_.clear();
        reconfigureNoticeUntilMs_ = 0;
    }
}

void ScreenSessionCoordinator::clearPcLiveState(const QString& pcId, bool clearPending) {
    auto it = entries_.find(pcId);
    if (it == entries_.end()) { return; }
    PcEntry& entry = it.value();
    entry.liveState.reset();
    entry.closingApp = false;
    entry.closingAppId.clear();
    entry.closingStartedMs = 0;
    entry.stillRunningAppId.clear();
    entry.stillRunningAppName.clear();
    entry.orphanCleanupSent = false;
    if (clearPending) { entry.pendingAppId.reset(); }
    if (activeViewerPcId_ == pcId) { stopActiveViewer(/*closePlayWin=*/true); }
    if (awaitingRestartPcId_ == pcId) { clearAwaitingRestart(); }
    if (playWindowPcId_ == pcId) {
        playWindowOpen_ = false;
        playWindowPcId_.clear();
    }
    if (smtcPausedPcId_ == pcId) { smtcPausedPcId_.clear(); }
    if (targetPickerPcId_ == pcId) {
        targetPickerPcId_.clear();
        castPollTimer_->stop();
    }
}

void ScreenSessionCoordinator::playApp(const QString& pcId, const QString& appId) {
    if (pcId.isEmpty() || appId.isEmpty() || shuttingDown_) { return; }
    PcEntry& entry = entries_[pcId];
    entry.localPictureEnding.reset();
    entry.localEndingSetMs = 0;

    if (!pcIsLiveAndGranted(pcId)) {
        // Play-states A2/A3: buffer press while Not connected / Connecting.
        entry.pendingAppId = appId;
        if (wifi_ != nullptr) {
            for (const auto& rem : wifi_->remembered()) {
                if (rem.id == pcId) {
                    wifi_->reconnectRemembered(rem, net::ConnectIntent::UserInitiated);
                    break;
                }
            }
        }
        emit changed();
        return;
    }

    entry.pendingAppId.reset();
    const auto ctx = writeContextFor(pcId);
    const auto delta =
        dish::screen::writeForUserAct(dish::screen::UserAct::PlayAppTile, ctx, appId.toStdString());
    if (delta.empty()) { return; }

    const bool opensPictureHere = delta.video.has_value() && *delta.video == "self";
    const bool alreadyShowingHere = playWindowOpen_ && playWindowPcId_ == pcId;
    if (opensPictureHere) {
        stopOtherPcMediaBeforeTaking(pcId);
        if (awaitingRestartPcId_ == pcId) { clearAwaitingRestart(); }
        smtcPausedPcId_.clear();
        playWindowOpen_ = true;
        playWindowPcId_ = pcId;
        hasFirstFrame_ = false;
        viewerStalled_ = false;
        cannotCapture_ = false;
    } else if (alreadyShowingHere) {
        emit raisePlayWindowRequested();
    }

    triggerAutoBind(pcId, opensPictureHere || alreadyShowingHere);
    if (!sendDeltaWrite(pcId, delta, WritePurpose::PlayApp, appId) && opensPictureHere) {
        playWindowOpen_ = false;
        playWindowPcId_.clear();
    }
    updateSmtcState();
    updateDisplayAwake(steadyNowUs());
    updateSoundAloneState();
    emit changed();
}

void ScreenSessionCoordinator::playAppOnCast(const QString& pcId, const QString& appId,
                                             const QString& targetId) {
    if (pcId.isEmpty() || appId.isEmpty() || targetId.isEmpty() || shuttingDown_) { return; }
    PcEntry& entry = entries_[pcId];
    entry.localPictureEnding.reset();
    entry.localEndingSetMs = 0;

    if (!pcIsLiveAndGranted(pcId)) {
        // Reconnect first; user can re-tap once live.
        if (wifi_ != nullptr) {
            for (const auto& rem : wifi_->remembered()) {
                if (rem.id == pcId) {
                    wifi_->reconnectRemembered(rem, net::ConnectIntent::UserInitiated);
                    break;
                }
            }
        }
        emit changed();
        return;
    }

    // Single atomic POST /api/screen with app + cast target: never flashes the
    // local Play window or issues dual conflicting POSTs.
    const auto ctx = writeContextFor(pcId);
    dish::screen::ScreenDeltaWrite delta{};
    delta.app = appId.toStdString();
    delta.video = targetId.toStdString();
    const bool keepSoundAlone = ctx.audioOn == dish::screen::PlaceKind::Self &&
                                ctx.audioRoute == dish::screen::AudioRoute::Device;
    if (!keepSoundAlone) { delta.audio = "picture"; }

    if (playWindowPcId_ == pcId) {
        playWindowOpen_ = false;
        playWindowPcId_.clear();
    }
    if (awaitingRestartPcId_ == pcId) { clearAwaitingRestart(); }
    if (activeViewerPcId_ == pcId && activeHasPicture_) {
        activeHasPicture_ = false;
        if (keepSoundAlone && viewer_ != nullptr) { viewer_->stopVideoPipelineOnly(); }
    }

    triggerAutoBind(pcId, /*pictureOpensHere=*/false);
    sendDeltaWrite(pcId, delta, WritePurpose::ShowOnCast, targetId);
    updateSmtcState();
    updateDisplayAwake(steadyNowUs());
    updateSoundAloneState();
    emit changed();
}

void ScreenSessionCoordinator::executePendingPlayIfReady(const QString& pcId) {
    auto it = entries_.find(pcId);
    if (it == entries_.end()) { return; }
    auto& pendingAppId = it->pendingAppId;
    if (!pendingAppId.has_value()) { return; }
    const QString appId = *pendingAppId;
    pendingAppId.reset();
    if (!pcIsLiveAndGranted(pcId)) { return; }
    playApp(pcId, appId);
}

void ScreenSessionCoordinator::showHere(const QString& pcId) {
    if (pcId.isEmpty() || shuttingDown_ || !pcIsLiveAndGranted(pcId)) { return; }
    PcEntry& entry = entries_[pcId];
    entry.localPictureEnding.reset();
    entry.localEndingSetMs = 0;

    const auto delta =
        dish::screen::writeForUserAct(dish::screen::UserAct::ShowHere, writeContextFor(pcId));
    if (delta.empty()) { return; }

    const bool alreadyShowingHere = playWindowOpen_ && playWindowPcId_ == pcId;
    if (alreadyShowingHere) {
        emit raisePlayWindowRequested();
        return;
    }
    stopOtherPcMediaBeforeTaking(pcId);
    smtcPausedPcId_.clear();
    playWindowOpen_ = true;
    playWindowPcId_ = pcId;
    hasFirstFrame_ = false;
    viewerStalled_ = false;
    cannotCapture_ = false;

    triggerAutoBind(pcId, /*pictureOpensHere=*/true);
    if (!sendDeltaWrite(pcId, delta, WritePurpose::ShowHere)) {
        playWindowOpen_ = false;
        playWindowPcId_.clear();
    }
    updateSmtcState();
    updateDisplayAwake(steadyNowUs());
    updateSoundAloneState();
    emit changed();
}

void ScreenSessionCoordinator::showOnCast(const QString& pcId, const QString& targetId) {
    if (pcId.isEmpty() || targetId.isEmpty() || shuttingDown_ || !pcIsLiveAndGranted(pcId)) {
        return;
    }
    PcEntry& entry = entries_[pcId];
    entry.localPictureEnding.reset();
    entry.localEndingSetMs = 0;

    const auto delta = dish::screen::writeForUserAct(dish::screen::UserAct::ShowOnCast,
                                                     writeContextFor(pcId), targetId.toStdString());
    if (delta.empty()) { return; }

    if (playWindowPcId_ == pcId) {
        playWindowOpen_ = false;
        playWindowPcId_.clear();
    }
    if (awaitingRestartPcId_ == pcId) { clearAwaitingRestart(); }
    if (activeViewerPcId_ == pcId && activeHasPicture_) {
        // Picture moved to Cast: stop only the video pipeline if Sound-Alone
        // continues on this device so ViewerIdentity stays alive on stream.id.
        const auto castCtx = writeContextFor(pcId);
        const bool keepSoundAlone = castCtx.audioOn == dish::screen::PlaceKind::Self &&
                                    castCtx.audioRoute == dish::screen::AudioRoute::Device;
        activeHasPicture_ = false;
        if (keepSoundAlone && viewer_ != nullptr) { viewer_->stopVideoPipelineOnly(); }
    }

    triggerAutoBind(pcId, /*pictureOpensHere=*/false);
    sendDeltaWrite(pcId, delta, WritePurpose::ShowOnCast, targetId);
    updateSmtcState();
    updateDisplayAwake(steadyNowUs());
    updateSoundAloneState();
    emit changed();
}

void ScreenSessionCoordinator::stopPicture(const QString& pcId) {
    if (pcId.isEmpty() || shuttingDown_ || !pcIsLiveAndGranted(pcId)) { return; }
    const auto delta =
        dish::screen::writeForUserAct(dish::screen::UserAct::StopPicture, writeContextFor(pcId));
    if (playWindowPcId_ == pcId) {
        playWindowOpen_ = false;
        playWindowPcId_.clear();
    }
    if (awaitingRestartPcId_ == pcId) { clearAwaitingRestart(); }
    if (activeViewerPcId_ == pcId && activeHasPicture_ && !activeHasSound_) {
        stopActiveViewer(/*closePlayWin=*/true);
    }
    if (!delta.empty()) { sendDeltaWrite(pcId, delta, WritePurpose::StopPicture); }
    updateSmtcState();
    updateDisplayAwake(steadyNowUs());
    updateSoundAloneState();
    emit changed();
}

void ScreenSessionCoordinator::closePlayWindow() {
    if (!playWindowOpen_ || playWindowPcId_.isEmpty()) { return; }
    const QString pcId = playWindowPcId_;
    const auto ctx = writeContextFor(pcId);
    const auto delta = dish::screen::writeForUserAct(dish::screen::UserAct::LeavePlaySurface, ctx);
    const bool keepSoundAlone = ctx.audioOn == dish::screen::PlaceKind::Self &&
                                ctx.audioRoute == dish::screen::AudioRoute::Device;
    playWindowOpen_ = false;
    playWindowPcId_.clear();
    if (awaitingRestartPcId_ == pcId) { clearAwaitingRestart(); }
    if (activeViewerPcId_ == pcId) {
        if (keepSoundAlone && viewer_ != nullptr) {
            // Leave-keeps-Sound-Alone: close ONLY video decoder/presenter while
            // preserving activeViewerPcId_, activeStreamId_, ViewerIdentity, and WASAPI audio.
            viewer_->stopVideoPipelineOnly();
            activeHasPicture_ = false;
            hasFirstFrame_ = false;
            videoWidth_ = 0;
            videoHeight_ = 0;
        } else {
            stopActiveViewer(/*closePlayWin=*/true);
        }
    }
    if (!delta.empty() && pcIsLiveAndGranted(pcId)) {
        sendDeltaWrite(pcId, delta, WritePurpose::StopPicture);
    }
    updateSmtcState();
    updateDisplayAwake(steadyNowUs());
    updateSoundAloneState();
    emit changed();
}

void ScreenSessionCoordinator::setSoundHere(const QString& pcId, bool on) {
    if (pcId.isEmpty() || shuttingDown_ || !pcIsLiveAndGranted(pcId)) { return; }
    const auto act = on ? dish::screen::UserAct::SoundHereOn : dish::screen::UserAct::SoundHereOff;
    const auto delta = dish::screen::writeForUserAct(act, writeContextFor(pcId));
    if (delta.empty()) { return; }

    if (on) {
        stopOtherPcMediaBeforeTaking(pcId);
        smtcPausedPcId_.clear();
        mutedLocally_ = false;
        userLocalSoundMuted_ = false;
    } else if (smtcPausedPcId_ == pcId) {
        smtcPausedPcId_.clear();
    }

    sendDeltaWrite(pcId, delta, WritePurpose::SoundToggle);
    updateSmtcState();
    updateSoundAloneState();
    emit changed();
}

void ScreenSessionCoordinator::setSoundWithScreen(const QString& pcId) {
    if (pcId.isEmpty() || shuttingDown_ || !pcIsLiveAndGranted(pcId)) { return; }
    const auto ctx = writeContextFor(pcId);
    // Always send {"audio":"picture"} so "With the screen" stays highlighted
    // and moving picture to Cast carries sound automatically.
    const auto delta = dish::screen::writeForUserAct(dish::screen::UserAct::SoundWithScreen, ctx);
    if (delta.empty()) { return; }
    if (smtcPausedPcId_ == pcId) { smtcPausedPcId_.clear(); }
    mutedLocally_ = false;
    userLocalSoundMuted_ = false;
    if (holdsViewerFor(pcId) && activeHasSound_ && viewer_) { viewer_->setSound(true); }
    sendDeltaWrite(pcId, delta, WritePurpose::SoundToggle);
    updateSmtcState();
    updateSoundAloneState();
    emit changed();
}

void ScreenSessionCoordinator::setSoundOff(const QString& pcId) {
    if (pcId.isEmpty() || shuttingDown_ || !pcIsLiveAndGranted(pcId)) { return; }
    const auto delta =
        dish::screen::writeForUserAct(dish::screen::UserAct::SoundOff, writeContextFor(pcId));
    if (delta.empty()) { return; }
    if (smtcPausedPcId_ == pcId) { smtcPausedPcId_.clear(); }
    if (playWindowOpen_ && playWindowPcId_ == pcId) {
        mutedLocally_ = true;
        userLocalSoundMuted_ = false;
        armTransient(soundOffUntilMs_, nowMs());
    }
    sendDeltaWrite(pcId, delta, WritePurpose::SoundToggle);
    updateSmtcState();
    updateSoundAloneState();
    emit changed();
}

void ScreenSessionCoordinator::setLocalSoundMuted(const QString& pcId, bool muted) {
    if (pcId.isEmpty() || shuttingDown_) { return; }
    if (userLocalSoundMuted_ == muted) { return; }
    userLocalSoundMuted_ = muted;
    if (holdsViewerFor(pcId) && viewer_) {
        viewer_->setSound(activeHasSound_ && !userLocalSoundMuted_);
    }
    emit changed();
}

void ScreenSessionCoordinator::stopBackgroundSound() {
    const QString pcId = !soundAlonePcId().isEmpty() ? soundAlonePcId() : smtcPausedPcId_;
    if (pcId.isEmpty()) { return; }
    smtcPausedPcId_.clear();
    setSoundOff(pcId);
}

void ScreenSessionCoordinator::closeApp(const QString& pcId, const QString& appId, bool force) {
    if (pcId.isEmpty() || appId.isEmpty() || shuttingDown_ || !pcIsLiveAndGranted(pcId) ||
        wifi_ == nullptr) {
        return;
    }
    const std::int64_t curMs = nowMs();
    PcEntry& entry = entries_[pcId];
    entry.closingApp = true;
    entry.closingAppId = appId;
    entry.closingStartedMs = curMs;
    if (entry.stillRunningAppId == appId || force) {
        entry.stillRunningAppId.clear();
        entry.stillRunningAppName.clear();
    }
    stillRunningUntilMs_ = 0;
    scheduleNextTransient(curMs);
    emit changed();

    QPointer<ScreenSessionCoordinator> self(this);
    const bool sent = wifi_->closeScreenApp(
        pcId, appId, acceptLanguageHeader(),
        [self, pcId, appId](const models::ScreenStateDto& state) {
            if (self == nullptr || self->shuttingDown_) { return; }
            self->applyScreenStateReply(pcId, state, WritePurpose::Generic, appId);
        },
        force);
    if (!sent) {
        entry.closingApp = false;
        entry.closingAppId.clear();
        entry.closingStartedMs = 0;
        emit changed();
    }
}

void ScreenSessionCoordinator::dismissStillRunningBanner(const QString& pcId) {
    bool moved = false;
    if (stillRunningUntilMs_ != 0) {
        stillRunningUntilMs_ = 0;
        moved = true;
    }
    if (pcId.isEmpty()) {
        for (auto& entry : entries_) {
            if (!entry.stillRunningAppId.isEmpty()) {
                entry.stillRunningAppId.clear();
                entry.stillRunningAppName.clear();
                moved = true;
            }
        }
    } else if (auto it = entries_.find(pcId);
               it != entries_.end() && !it->stillRunningAppId.isEmpty()) {
        it->stillRunningAppId.clear();
        it->stillRunningAppName.clear();
        moved = true;
    }
    if (moved) { emit changed(); }
}

void ScreenSessionCoordinator::cancelPendingPlay(const QString& pcId) {
    bool moved = false;
    if (pcId.isEmpty()) {
        for (auto& entry : entries_) {
            if (entry.pendingAppId.has_value()) {
                entry.pendingAppId.reset();
                moved = true;
            }
        }
    } else if (auto it = entries_.find(pcId);
               it != entries_.end() && it->pendingAppId.has_value()) {
        it->pendingAppId.reset();
        moved = true;
    }
    if (moved) { emit changed(); }
}

void ScreenSessionCoordinator::setPlayWindowState(bool visible, bool minimized) {
    if (playWindowVisible_ == visible && playWindowMinimized_ == minimized) { return; }
    playWindowVisible_ = visible;
    playWindowMinimized_ = minimized;
    updateDisplayAwake(steadyNowUs());
}

void ScreenSessionCoordinator::setMainWindowVisible(bool visible) {
    if (mainWindowVisible_ == visible) { return; }
    mainWindowVisible_ = visible;
    if (visible && deferredSoundNotice_.has_value()) {
        const std::int64_t ageMs = nowMs() - deferredSoundNotice_->setAtMs;
        const DeferredSoundNotice pending = *deferredSoundNotice_;
        deferredSoundNotice_.reset();
        if (ageMs >= 0 && ageMs < kEndingExpiryMs &&
            pending.notice != dish::screen::SoundEndingNotice::None) {
            emit soundEndingNotice(pending.pcId, pcLabelFor(pending.pcId),
                                   static_cast<int>(pending.notice));
        }
    }
}

void ScreenSessionCoordinator::setTargetPickerOpen(const QString& pcId, bool open) {
    if (!open) {
        if (pcId.isEmpty() || targetPickerPcId_ == pcId) {
            targetPickerPcId_.clear();
            castPollTimer_->stop();
        }
        return;
    }
    if (pcId.isEmpty() || shuttingDown_) { return; }
    targetPickerPcId_ = pcId;
    onCastPollTick();
    if (!castPollTimer_->isActive()) { castPollTimer_->start(); }
}

void ScreenSessionCoordinator::applyLiveQuickSettings(
    const QString& pcId, const dish::screen::ResolvedStreamSettings& resolved,
    dish::screen::LiveApplyPath path) {
    if (pcId.isEmpty() || shuttingDown_ || wifi_ == nullptr || !holdsViewerFor(pcId) ||
        !pcIsLiveAndGranted(pcId)) {
        return;
    }
    if (path == dish::screen::LiveApplyPath::None) { return; }

    const std::int64_t curMs = nowMs();
    if (path == dish::screen::LiveApplyPath::FastPath2) {
        applyingSettingsUntilMs_ = curMs + kApplyingSettingsTimeoutMs;
        switchingSettingsUntilMs_ = 0;
        scheduleNextTransient(curMs);
        emit changed();
    } else if (path == dish::screen::LiveApplyPath::FastPath3) {
        switchingSettingsUntilMs_ = curMs + kSwitchingSettingsTimeoutMs;
        applyingSettingsUntilMs_ = 0;
        scheduleNextTransient(curMs);
        emit changed();
    }

    const bool soundAlone = !activeHasPicture_;
    PcEntry& entry = entries_[pcId];
    QPointer<ScreenSessionCoordinator> self(this);

    const QString v8StreamId =
        (activeV8PcId_ == pcId && !activeV8StreamId_.isEmpty())
            ? activeV8StreamId_
            : (entry.liveState.has_value() ? entry.liveState->myStreamId : QString());
    if (speaksMultiStreamV8(pcId) && !v8StreamId.isEmpty()) {
        models::ScreenStreamPatchDto patch;
        patch.quickSettings =
            buildQuickSettingsPostDto(resolved, /*includeAllExplicit=*/true, soundAlone);
        if (!soundAlone) { patch.sessionMode = QString::fromStdString(resolved.sessionMode); }
        if (path == dish::screen::LiveApplyPath::FastPath3) { patch.viewer = buildViewerDto(pcId); }
        ++entry.writesInFlight;
        auto resolvedPtr = std::make_shared<dish::screen::ResolvedStreamSettings>(resolved);
        const bool sent = wifi_->patchScreenStream(
            pcId, v8StreamId, acceptLanguageHeader(), patch,
            [self, pcId, resolvedPtr, path,
             soundAlone](const models::ScreenStreamResponseDto& resp) {
                if (self == nullptr || self->shuttingDown_) { return; }
                if (auto it = self->entries_.find(pcId); it != self->entries_.end()) {
                    if (it->writesInFlight > 0) { --it->writesInFlight; }
                }
                if (resp.httpStatus == 404 || resp.httpStatus == 405 || resp.httpStatus == 501) {
                    self->sendLegacyQuickSettingsPost(pcId, *resolvedPtr, path, soundAlone);
                    return;
                }
                self->applyingSettingsUntilMs_ = 0;
                if (resp.httpStatus >= 200 && resp.httpStatus < 300) {
                    if (resp.fastPath != 3) { self->switchingSettingsUntilMs_ = 0; }
                    if (resp.stream.has_value()) {
                        (void)self->openOrUpdateViewerFromOffer(
                            pcId, *resp.stream, self->activeHasPicture_, self->activeHasSound_,
                            resp.screen.has_value() ? &(*resp.screen) : nullptr);
                    }
                    if (resp.screen.has_value()) {
                        self->applyScreenStateReply(pcId, *resp.screen,
                                                    WritePurpose::ApplyQuickSettings, QString());
                    } else {
                        self->requestScreenState(pcId);
                        emit self->changed();
                    }
                    return;
                }
                self->switchingSettingsUntilMs_ = 0;
                if (dish::reducer::shouldRevokeScreenGrantForRestError(
                        resp.httpStatus, resp.code.value_or(QString()).toStdString())) {
                    self->clearPcLiveState(pcId, /*clearPending=*/true);
                }
                emit self->changed();
            });
        if (!sent) {
            if (entry.writesInFlight > 0) { --entry.writesInFlight; }
            applyingSettingsUntilMs_ = 0;
            switchingSettingsUntilMs_ = 0;
            reconfigureNotice_.clear();
            reconfigureNoticeUntilMs_ = 0;
            emit changed();
        }
        return;
    }

    sendLegacyQuickSettingsPost(pcId, resolved, path, soundAlone);
}

void ScreenSessionCoordinator::sendLegacyQuickSettingsPost(
    const QString& pcId, const dish::screen::ResolvedStreamSettings& resolved,
    dish::screen::LiveApplyPath path, bool soundAlone) {
    if (wifi_ == nullptr || shuttingDown_) { return; }
    QPointer<ScreenSessionCoordinator> self(this);
    models::ScreenPostDto write;
    write.keep = activeStreamId_;
    write.quickSettings =
        buildQuickSettingsPostDto(resolved, /*includeAllExplicit=*/true, soundAlone);
    if (!soundAlone) { write.sessionMode = QString::fromStdString(resolved.sessionMode); }
    if (path == dish::screen::LiveApplyPath::FastPath3) { write.viewer = buildViewerDto(pcId); }

    PcEntry& legacyEntry = entries_[pcId];
    ++legacyEntry.writesInFlight;
    const bool sent = wifi_->postScreenAction(
        pcId, acceptLanguageHeader(), write, [self, pcId](const models::ScreenStateDto& state) {
            if (self == nullptr || self->shuttingDown_) { return; }
            if (auto it = self->entries_.find(pcId); it != self->entries_.end()) {
                if (it->writesInFlight > 0) { --it->writesInFlight; }
            }
            self->applyScreenStateReply(pcId, state, WritePurpose::ApplyQuickSettings, QString());
        });
    if (!sent) {
        if (legacyEntry.writesInFlight > 0) { --legacyEntry.writesInFlight; }
        applyingSettingsUntilMs_ = 0;
        switchingSettingsUntilMs_ = 0;
        reconfigureNotice_.clear();
        reconfigureNoticeUntilMs_ = 0;
        emit changed();
    }
}

void ScreenSessionCoordinator::setReconfigureNotice(const QString& pcId, const QString& notice) {
    if (pcId.isEmpty() || pcId != playWindowPcId_) { return; }
    reconfigureNotice_ = notice;
    if (notice.isEmpty()) {
        reconfigureNoticeUntilMs_ = 0;
    } else {
        armTransient(reconfigureNoticeUntilMs_, nowMs());
    }
    emit changed();
}

bool ScreenSessionCoordinator::speaksMultiStreamV8(const QString& pcId) const {
    if (wifi_ == nullptr || pcId.isEmpty()) { return false; }
    const auto* conn = wifi_->get(pcId);
    if (conn == nullptr || !proto::settledSpeaksV8(conn->settledProtocolVersion())) {
        return false;
    }
    const auto it = entries_.constFind(pcId);
    if (it == entries_.constEnd()) { return true; }
    const auto& liveState = it->liveState;
    if (!liveState.has_value()) { return true; }
    return liveState->multiStream || !liveState->streams.isEmpty() ||
           liveState->capacity.has_value();
}

void ScreenSessionCoordinator::refreshDisplays(const QString& pcId) {
    if (wifi_ == nullptr || shuttingDown_ || !pcIsLiveAndGranted(pcId)) { return; }
    QPointer<ScreenSessionCoordinator> self(this);
    wifi_->fetchScreenDisplays(pcId, [self, pcId](const models::ScreenDisplaysDto& dto) {
        if (self == nullptr || self->shuttingDown_ || !dto.reachable || dto.httpStatus != 200) {
            return;
        }
        auto it = self->entries_.find(pcId);
        if (it == self->entries_.end()) { return; }
        auto& liveState = it->liveState;
        if (!liveState.has_value()) { liveState = models::ScreenStateDto{}; }
        models::ScreenStateDto& st = *liveState;
        bool moved = false;
        const auto assign = [&](auto& field, const auto& val) {
            if (field != val) {
                field = val;
                moved = true;
            }
        };
        assign(st.displays, dto.displays);
        assign(st.canCreateVirtualDisplay, dto.canCreateVirtualDisplay);
        assign(st.hasUnusedPhysicalDisplay, dto.hasUnusedPhysicalDisplay);
        assign(st.canStartSeparateScreen, dto.canStartSeparateScreen);
        assign(st.virtualDisplayUnavailableReason, dto.virtualDisplayUnavailableReason);
        assign(st.separateScreenReason, dto.separateScreenReason);
        assign(st.virtualDisplayDriver, dto.virtualDisplayDriver);
        if (!st.capacity.has_value()) { st.capacity = models::ScreenMultiStreamCapacityDto{}; }
        assign(st.capacity->maxVirtualDisplays, dto.maxVirtualDisplays);
        assign(st.capacity->activeVirtualDisplays, dto.activeVirtualDisplays);
        assign(st.capacity->supportsVirtualDisplays, dto.supportsVirtualDisplays);
        assign(st.capacity->canCreateVirtualDisplay, dto.canCreateVirtualDisplay);
        assign(st.capacity->hasUnusedPhysicalDisplay, dto.hasUnusedPhysicalDisplay);
        assign(st.capacity->canStartSeparateScreen, dto.canStartSeparateScreen);
        assign(st.capacity->virtualDisplayUnavailableReason, dto.virtualDisplayUnavailableReason);
        assign(st.capacity->separateScreenReason, dto.separateScreenReason);
        if (moved) { emit self->changed(); }
    });
}

void ScreenSessionCoordinator::refreshRosterV8(const QString& pcId) {
    if (wifi_ == nullptr || shuttingDown_ || !pcIsLiveAndGranted(pcId) ||
        !speaksMultiStreamV8(pcId)) {
        return;
    }
    QPointer<ScreenSessionCoordinator> self(this);
    wifi_->fetchScreenStreams(pcId, [self, pcId](const models::ScreenStreamsListDto& dto) {
        if (self == nullptr || self->shuttingDown_ || !dto.reachable || dto.httpStatus != 200) {
            return;
        }
        auto it = self->entries_.find(pcId);
        if (it == self->entries_.end()) { return; }
        auto& liveState = it->liveState;
        if (!liveState.has_value()) { liveState = models::ScreenStateDto{}; }
        models::ScreenStateDto& st = *liveState;
        st.multiStream = true;
        st.streams = dto.streams;
        // Unconditionally replace roster so leaving viewers never persist as ghosts (B8).
        st.roster = dto.roster;
        st.sessions = dto.sessions;
        if (!dto.displays.isEmpty()) { st.displays = dto.displays; }
        if (!dto.callerRole.isEmpty()) { st.myRole = dto.callerRole; }
        if (!st.capacity.has_value()) { st.capacity = models::ScreenMultiStreamCapacityDto{}; }
        st.capacity->panicMutedGuests = dto.panicMutedGuests;
        const int nextCount = std::max({dto.activeViewerCount, static_cast<int>(dto.roster.size()),
                                        static_cast<int>(dto.streams.size())});
        st.activeViewerCount = nextCount;
        st.capacity->activeViewerCount = nextCount;
        st.capacity->activeStreams = static_cast<int>(dto.streams.size());
        if (self->wifi_ != nullptr && !self->wifi_->deviceId().isEmpty()) {
            const QString selfId = self->wifi_->deviceId();
            for (auto& s : st.streams) {
                if (s.deviceId == selfId) {
                    s.isSelf = true;
                    st.myStreamId = s.streamId;
                    if (!s.role.isEmpty()) { st.myRole = s.role; }
                    if (!s.inputPolicy.isEmpty()) { st.myInputPolicy = s.inputPolicy; }
                }
            }
            for (auto& r : st.roster) {
                if (r.deviceId == selfId) { r.isSelf = true; }
            }
        }
        emit self->changed();
    });
}

void ScreenSessionCoordinator::createStreamV8(const QString& pcId, const QString& mode,
                                              const QString& displayId,
                                              const QString& targetStreamId, const QString& appId) {
    if (pcId.isEmpty() || shuttingDown_ || wifi_ == nullptr) { return; }
    if (!speaksMultiStreamV8(pcId)) {
        // v6/v7 fallback: single-viewer POST /api/screen.
        if (!appId.isEmpty()) {
            playApp(pcId, appId);
        } else {
            showHere(pcId);
        }
        return;
    }
    if (!pcIsLiveAndGranted(pcId)) {
        if (!appId.isEmpty()) { playApp(pcId, appId); }
        return;
    }

    stopOtherPcMediaBeforeTaking(pcId);
    if (!ensureViewer()) { return; }

    models::ScreenStreamCreateDto create;
    const QString effectiveMode = mode.isEmpty() ? QStringLiteral("join") : mode;
    create.mode = effectiveMode;
    if (!displayId.isEmpty()) { create.displayId = displayId; }
    if (!targetStreamId.isEmpty()) { create.targetStreamId = targetStreamId; }
    // Satellite rejects `app` on `attach`/`join` requests; only attach `app` on
    // new display/virtual/takeover sessions.
    const bool isAttach =
        effectiveMode == QLatin1String("join") || effectiveMode == QLatin1String("attach");
    if (!appId.isEmpty() && !isAttach) { create.app = appId; }
    create.audioRoute = models::legacyAudioRouteToV8(QStringLiteral("picture"));
    create.viewer = buildViewerDto(pcId);
    const auto display = probeTargetDisplay(targetPlayHwnd_);
    if (effectiveMode == QLatin1String("virtual") ||
        effectiveMode == QLatin1String("create_virtual")) {
        create.virtualWidth = display.width;
        create.virtualHeight = display.height;
        create.virtualRefreshHz = display.refreshHz;
        create.virtualHdr10 = display.hdrActive;
    }
    if (settingsResolver_) {
        const auto resolved = settingsResolver_(pcId, appId, display);
        create.quickSettings = buildQuickSettingsPostDto(resolved, /*includeAllExplicit=*/false);
        if (resolved.sessionMode == "game" || resolved.sessionMode == "desktop") {
            create.sessionMode = QString::fromStdString(resolved.sessionMode);
        }
        if ((effectiveMode == QLatin1String("virtual") ||
             effectiveMode == QLatin1String("create_virtual")) &&
            resolved.resolution != "auto" && resolved.effectiveWidth > 0 &&
            resolved.effectiveHeight > 0) {
            create.virtualWidth = resolved.effectiveWidth;
            create.virtualHeight = resolved.effectiveHeight;
        }
        if ((effectiveMode == QLatin1String("virtual") ||
             effectiveMode == QLatin1String("create_virtual")) &&
            resolved.refreshRateHz > 0) {
            create.virtualRefreshHz = resolved.refreshRateHz;
        }
    }

    playWindowOpen_ = true;
    playWindowPcId_ = pcId;
    emit raisePlayWindowRequested();
    emit changed();

    PcEntry& entry = entries_[pcId];
    ++entry.writesInFlight;
    QPointer<ScreenSessionCoordinator> self(this);
    const bool sent = wifi_->createScreenStream(
        pcId, acceptLanguageHeader(), create,
        [self, pcId, appId](const models::ScreenStreamResponseDto& resp) {
            if (self == nullptr || self->shuttingDown_) { return; }
            if (auto it = self->entries_.find(pcId); it != self->entries_.end()) {
                if (it->writesInFlight > 0) { --it->writesInFlight; }
            }
            if (resp.httpStatus == 404 || resp.httpStatus == 405 || resp.httpStatus == 501) {
                // Host declined v8 route: fall back cleanly to v6/v7 POST /api/screen.
                if (!appId.isEmpty()) {
                    self->playApp(pcId, appId);
                } else {
                    self->showHere(pcId);
                }
                return;
            }
            if (!resp.reachable || resp.httpStatus < 200 || resp.httpStatus >= 300) {
                const QString errCode = resp.code.value_or(QString());
                const QString errMsg = resp.error.value_or(QString());
                if (dish::reducer::shouldRevokeScreenGrantForRestError(resp.httpStatus,
                                                                       errCode.toStdString())) {
                    self->clearPcLiveState(pcId, /*clearPending=*/true);
                } else if (self->playWindowPcId_ == pcId && !self->activeHasPicture_) {
                    self->playWindowOpen_ = false;
                    self->playWindowPcId_.clear();
                }
                emit self->multiStreamError(pcId, errCode, errMsg, resp.fallbackAttachDisplayId);
                emit self->changed();
                return;
            }

            // Law MS-1: HTTP 201 creates the v8 stream immediately. Open the
            // media viewer right away and record grace immunity before syncing.
            const QString createdStreamId = !resp.streamId.isEmpty()
                                                ? resp.streamId
                                                : (resp.stream.has_value() && resp.stream->id != 0U
                                                       ? QString::number(resp.stream->id)
                                                       : QString());
            const bool hasPic = resp.stream.has_value() && resp.stream->video.has_value();
            const bool hasAud = resp.stream.has_value() && resp.stream->audio.has_value();
            self->activeV8PcId_ = pcId;
            self->activeV8StreamId_ = createdStreamId;
            self->activeV8CreatedAtMs_ = self->nowMs();
            self->activeV8HasVideo_ = hasPic || !resp.stream.has_value();
            self->activeV8HasAudio_ = hasAud;
            if (hasAud) { self->activeV8AudioRoute_ = QStringLiteral("with_stream"); }

            if (auto it = self->entries_.find(pcId); it != self->entries_.end()) {
                if (!it->liveState.has_value()) { it->liveState = models::ScreenStateDto{}; }
                it->liveState->multiStream = true;
                if (!createdStreamId.isEmpty()) { it->liveState->myStreamId = createdStreamId; }
                if (resp.streamEntry.has_value() && !resp.streamEntry->role.isEmpty()) {
                    it->liveState->myRole = resp.streamEntry->role;
                }
                if (!resp.inputPolicy.isEmpty()) {
                    it->liveState->myInputPolicy = resp.inputPolicy;
                }
            }

            if (resp.stream.has_value()) {
                (void)self->openOrUpdateViewerFromOffer(pcId, *resp.stream, hasPic, hasAud,
                                                        resp.screen.has_value() ? &(*resp.screen)
                                                                                : nullptr);
            }
            if (resp.screen.has_value()) {
                self->applyScreenStateReply(pcId, *resp.screen, WritePurpose::ShowHere, QString());
            } else {
                self->requestScreenState(pcId);
                self->refreshRosterV8(pcId);
            }
            self->triggerAutoBind(pcId, /*pictureOpensHere=*/true);
            self->updateSmtcState();
            self->updateDisplayAwake(steadyNowUs());
            self->updateSoundAloneState();
            emit self->changed();
        });
    if (!sent) {
        if (entry.writesInFlight > 0) { --entry.writesInFlight; }
    }
}

void ScreenSessionCoordinator::leaveStreamV8(const QString& pcId, bool stopApp) {
    if (pcId.isEmpty() || shuttingDown_) { return; }
    const auto it = entries_.find(pcId);
    const QString myStreamId =
        (activeV8PcId_ == pcId && !activeV8StreamId_.isEmpty())
            ? activeV8StreamId_
            : ((it != entries_.end() && it->liveState.has_value()) ? it->liveState->myStreamId
                                                                   : QString());
    if (!speaksMultiStreamV8(pcId) || myStreamId.isEmpty() || wifi_ == nullptr ||
        !pcIsLiveAndGranted(pcId)) {
        closePlayWindow();
        return;
    }

    // Close Play window and stop video pipeline immediately; keep standalone
    // sound alive if audio was explicitly routed to device_only.
    const bool keepSound = activeViewerPcId_ == pcId && activeHasSound_ &&
                           ((activeV8AudioRoute_ == QLatin1String("device_only")) ||
                            (it != entries_.end() && it->liveState.has_value() &&
                             models::legacyAudioRouteToV8(it->liveState->audio.route) ==
                                 QLatin1String("device_only")));
    playWindowOpen_ = false;
    playWindowPcId_.clear();
    if (activeViewerPcId_ == pcId) {
        if (keepSound && viewer_ != nullptr) {
            viewer_->stopVideoPipelineOnly();
            activeHasPicture_ = false;
            activeV8HasVideo_ = false;
        } else {
            stopActiveViewer(/*closePlayWin=*/true);
        }
    }
    updateSmtcState();
    updateDisplayAwake(steadyNowUs());
    updateSoundAloneState();
    emit changed();

    QPointer<ScreenSessionCoordinator> self(this);
    wifi_->deleteScreenStream(
        pcId, myStreamId, acceptLanguageHeader(),
        [self, pcId](const models::ScreenStateDto& state) {
            if (self == nullptr || self->shuttingDown_) { return; }
            // Live Satellite returns compact `{ ok: true, streamId }` on DELETE;
            // refresh full state via GET /api/screen instead of wiping liveState.
            if (state.reachable && state.httpStatus >= 200 && state.httpStatus < 300 &&
                state.epoch == 0U && state.apps.isEmpty() && state.video.on.isEmpty()) {
                self->requestScreenState(pcId);
                return;
            }
            self->applyScreenStateReply(pcId, state, WritePurpose::StopPicture, QString());
        },
        stopApp);
}

void ScreenSessionCoordinator::setAudioRouteV8(const QString& pcId, const QString& v8Route,
                                               const QString& audioSource) {
    if (pcId.isEmpty() || shuttingDown_ || wifi_ == nullptr || !pcIsLiveAndGranted(pcId)) {
        return;
    }
    const auto it = entries_.constFind(pcId);
    const QString v8StreamId =
        (activeV8PcId_ == pcId && !activeV8StreamId_.isEmpty())
            ? activeV8StreamId_
            : ((it != entries_.constEnd() && it->liveState.has_value()) ? it->liveState->myStreamId
                                                                        : QString());
    if (!speaksMultiStreamV8(pcId) || v8StreamId.isEmpty()) {
        if (v8Route == QLatin1String("off") || v8Route == QLatin1String("pc_only")) {
            setSoundOff(pcId);
        } else if (v8Route == QLatin1String("device_only")) {
            setSoundHere(pcId, true);
        } else {
            setSoundWithScreen(pcId);
        }
        return;
    }

    models::ScreenStreamPatchDto patch;
    if (!v8Route.isEmpty()) {
        patch.audioRoute = v8Route;
        activeV8AudioRoute_ = v8Route;
    }
    if (!audioSource.isEmpty()) {
        patch.audioSource = audioSource;
        activeV8AudioSource_ = audioSource;
    }
    if (v8Route != QLatin1String("off") && v8Route != QLatin1String("pc_only")) {
        mutedLocally_ = false;
        userLocalSoundMuted_ = false;
        if (holdsViewerFor(pcId) && viewer_ != nullptr) { viewer_->setSound(true); }
    }

    QPointer<ScreenSessionCoordinator> self(this);
    wifi_->patchScreenStream(
        pcId, v8StreamId, acceptLanguageHeader(), patch,
        [self, pcId](const models::ScreenStreamResponseDto& resp) {
            if (self == nullptr || self->shuttingDown_) { return; }
            if (resp.httpStatus >= 200 && resp.httpStatus < 300) {
                if (resp.stream.has_value()) {
                    const bool wantsAudio = resp.stream->audio.has_value();
                    (void)self->openOrUpdateViewerFromOffer(
                        pcId, *resp.stream, self->activeHasPicture_, wantsAudio,
                        resp.screen.has_value() ? &(*resp.screen) : nullptr);
                }
                if (resp.screen.has_value()) {
                    self->applyScreenStateReply(pcId, *resp.screen, WritePurpose::SoundToggle,
                                                QString());
                } else {
                    self->requestScreenState(pcId);
                }
            }
        });
    updateSmtcState();
    updateSoundAloneState();
    emit changed();
}

void ScreenSessionCoordinator::pauseForSleep() {
    if (shuttingDown_) { return; }
    const QString pcId = !activeViewerPcId_.isEmpty()
                             ? activeViewerPcId_
                             : (playWindowOpen_ ? playWindowPcId_ : QString());
    if (pcId.isEmpty()) { return; }

    sleepResumePcId_ = pcId;
    sleepResumeHadPicture_ = activeHasPicture_ || playWindowOpen_;
    sleepResumeHadSound_ = activeHasSound_;
    bool hasLiveV8Stream = (activeV8PcId_ == pcId && !activeV8StreamId_.isEmpty());
    if (!hasLiveV8Stream) {
        if (const auto it = entries_.constFind(pcId); it != entries_.constEnd()) {
            const auto& liveState = it->liveState;
            if (liveState.has_value() && !liveState->myStreamId.isEmpty()) {
                hasLiveV8Stream = true;
            }
        }
    }
    sleepResumeWasV8_ = speaksMultiStreamV8(pcId) && hasLiveV8Stream;
    sleepResumeRequestedAtMs_ = 0;

    if (sleepResumeWasV8_) {
        leaveStreamV8(pcId, /*stopApp=*/false);
    } else if (playWindowOpen_) {
        closePlayWindow();
    } else if (activeHasSound_) {
        stopBackgroundSound();
    }
    if (activeViewerPcId_ == pcId) { stopActiveViewer(/*closePlayWin=*/true); }
}

void ScreenSessionCoordinator::resumeFromSleep() {
    if (shuttingDown_ || sleepResumePcId_.isEmpty()) { return; }
    sleepResumeRequestedAtMs_ = nowMs();
    tryResumePendingSleepSession(sleepResumePcId_);
}

void ScreenSessionCoordinator::tryResumePendingSleepSession(const QString& pcId) {
    if (shuttingDown_ || sleepResumePcId_.isEmpty() || sleepResumePcId_ != pcId ||
        sleepResumeRequestedAtMs_ <= 0) {
        return;
    }
    if ((nowMs() - sleepResumeRequestedAtMs_) > kSleepResumeWindowMs) {
        sleepResumePcId_.clear();
        sleepResumeRequestedAtMs_ = 0;
        return;
    }
    if (!pcIsLiveAndGranted(pcId)) { return; }
    const bool hadPicture = sleepResumeHadPicture_;
    const bool hadSound = sleepResumeHadSound_;
    const bool wasV8 = sleepResumeWasV8_;
    sleepResumePcId_.clear();
    sleepResumeHadPicture_ = false;
    sleepResumeHadSound_ = false;
    sleepResumeWasV8_ = false;
    sleepResumeRequestedAtMs_ = 0;

    if (hadPicture) {
        if (wasV8 && speaksMultiStreamV8(pcId)) {
            createStreamV8(pcId, QStringLiteral("join"), QString(), QString());
        } else {
            showHere(pcId);
        }
    } else if (hadSound) {
        setSoundHere(pcId, true);
    }
}

void ScreenSessionCoordinator::setStreamInputPolicyV8(const QString& pcId, const QString& streamId,
                                                      const QString& inputPolicy) {
    if (pcId.isEmpty() || streamId.isEmpty() || inputPolicy.isEmpty() || shuttingDown_ ||
        wifi_ == nullptr || !pcIsLiveAndGranted(pcId)) {
        return;
    }
    QPointer<ScreenSessionCoordinator> self(this);
    wifi_->setScreenStreamInputPolicy(
        pcId, streamId, inputPolicy, acceptLanguageHeader(),
        [self, pcId](const models::ScreenStateDto& state) {
            if (self == nullptr || self->shuttingDown_) { return; }
            if (state.reachable && state.httpStatus >= 200 && state.httpStatus < 300 &&
                state.epoch == 0U && state.apps.isEmpty() && state.video.on.isEmpty()) {
                self->requestScreenState(pcId);
                return;
            }
            self->applyScreenStateReply(pcId, state, WritePurpose::Generic, QString());
        });
}

void ScreenSessionCoordinator::setRosterPanicMuteV8(const QString& pcId, bool paused) {
    if (pcId.isEmpty() || shuttingDown_ || wifi_ == nullptr || !pcIsLiveAndGranted(pcId)) {
        return;
    }
    QPointer<ScreenSessionCoordinator> self(this);
    wifi_->setScreenRosterPanicMute(
        pcId, paused, acceptLanguageHeader(), [self, pcId](const models::ScreenStateDto& state) {
            if (self == nullptr || self->shuttingDown_) { return; }
            if (state.reachable && state.httpStatus >= 200 && state.httpStatus < 300 &&
                state.epoch == 0U && state.apps.isEmpty() && state.video.on.isEmpty()) {
                self->requestScreenState(pcId);
                return;
            }
            self->applyScreenStateReply(pcId, state, WritePurpose::Generic, QString());
        });
}

void ScreenSessionCoordinator::removeViewerStreamV8(const QString& pcId, const QString& streamId) {
    if (pcId.isEmpty() || streamId.isEmpty() || shuttingDown_ || wifi_ == nullptr ||
        !pcIsLiveAndGranted(pcId)) {
        return;
    }
    QPointer<ScreenSessionCoordinator> self(this);
    wifi_->deleteScreenStream(
        pcId, streamId, acceptLanguageHeader(),
        [self, pcId](const models::ScreenStateDto& state) {
            if (self == nullptr || self->shuttingDown_) { return; }
            if (state.reachable && state.httpStatus >= 200 && state.httpStatus < 300 &&
                state.epoch == 0U && state.apps.isEmpty() && state.video.on.isEmpty()) {
                self->requestScreenState(pcId);
                return;
            }
            self->applyScreenStateReply(pcId, state, WritePurpose::Generic, QString());
        },
        /*stopApp=*/false);
}

void ScreenSessionCoordinator::setTvOverlayMode(const QString& pcId, const QString& mode) {
    if (pcId.isEmpty() || shuttingDown_ || wifi_ == nullptr || !pcIsLiveAndGranted(pcId)) {
        return;
    }
    const QString normalized = (mode == QLatin1String("off") || mode == QLatin1String("pinned"))
                                   ? mode
                                   : QStringLiteral("intro");
    auto& entry = entries_[pcId];
    entry.tvOverlayMode = normalized;
    if (entry.liveState.has_value()) { entry.liveState->overlayMode = normalized; }
    emit changed();

    models::ScreenOverlayPostDto dto;
    dto.mode = normalized;
    if (entry.liveState.has_value() && entry.liveState->video.on == QLatin1String("cast") &&
        !entry.liveState->video.target.isEmpty()) {
        dto.target = entry.liveState->video.target;
    }
    wifi_->postScreenOverlay(pcId, dto, [](int, bool, const QString&) {});
}

void ScreenSessionCoordinator::shutdownForQuit(std::function<void()> onDone) {
    if (shuttingDown_) {
        if (onDone) { onDone(); }
        return;
    }
    shuttingDown_ = true;
    viewerPollTimer_->stop();
    castPollTimer_->stop();
    transientTimer_->stop();
    clearAwaitingRestart();

    const QString targetPcId = !activeViewerPcId_.isEmpty()
                                   ? activeViewerPcId_
                                   : (playWindowOpen_ ? playWindowPcId_ : QString());
    QString quitV8StreamId;
    if (!targetPcId.isEmpty() && speaksMultiStreamV8(targetPcId)) {
        if (activeV8PcId_ == targetPcId && !activeV8StreamId_.isEmpty()) {
            quitV8StreamId = activeV8StreamId_;
        } else if (const auto it = entries_.constFind(targetPcId); it != entries_.constEnd()) {
            const auto& liveState = it->liveState;
            if (liveState.has_value()) { quitV8StreamId = liveState->myStreamId; }
        }
    }
    dish::screen::ScreenDeltaWrite stopDelta;
    if (wifi_ != nullptr && !targetPcId.isEmpty() && pcIsLiveAndGranted(targetPcId)) {
        auto ctx = writeContextFor(targetPcId);
        if ((activeViewerPcId_ == targetPcId && activeHasPicture_) ||
            (playWindowOpen_ && playWindowPcId_ == targetPcId)) {
            ctx.videoOn = dish::screen::PlaceKind::Self;
        }
        if (activeViewerPcId_ == targetPcId && activeHasSound_ && !activeHasPicture_) {
            ctx.audioOn = dish::screen::PlaceKind::Self;
            ctx.audioRoute = dish::screen::AudioRoute::Device;
        }
        stopDelta = dish::screen::writeForUserAct(dish::screen::UserAct::AnotherPcTookMedia, ctx);
    }

    if (viewer_) { viewer_->close(); }
    activeViewerPcId_.clear();
    activeStreamId_ = 0U;
    activeHasPicture_ = false;
    activeHasSound_ = false;
    activeV8PcId_.clear();
    activeV8StreamId_.clear();
    activeV8CreatedAtMs_ = 0;
    activeV8HasVideo_ = false;
    activeV8HasAudio_ = false;
    activeV8AudioRoute_.clear();
    activeV8AudioSource_.clear();
    playWindowOpen_ = false;
    playWindowPcId_.clear();
    smtcPausedPcId_.clear();
    smtc_.detach();

    if (displayAwakeHeld_) {
        displayAwakeHeld_ = false;
        if (displayAwakeCb_) { displayAwakeCb_(false); }
    }

    if (wifi_ != nullptr && !targetPcId.isEmpty() && !quitV8StreamId.isEmpty() &&
        pcIsLiveAndGranted(targetPcId)) {
        if (onDone) {
            struct QuitFlushState {
                bool completed = false;
                std::function<void()> cb;
            };
            auto state = std::make_shared<QuitFlushState>();
            state->cb = std::move(onDone);
            const auto finish = [state]() {
                if (state->completed) { return; }
                state->completed = true;
                auto cb = std::move(state->cb);
                if (cb) { cb(); }
            };
            const bool sent = wifi_->deleteScreenStream(
                targetPcId, quitV8StreamId, acceptLanguageHeader(),
                [finish](const models::ScreenStateDto&) { finish(); }, /*stopApp=*/false);
            if (!sent) {
                finish();
                return;
            }
            QTimer::singleShot(kQuitFlushTimeoutMs, this, [finish]() { finish(); });
            return;
        }
        wifi_->deleteScreenStream(targetPcId, quitV8StreamId, acceptLanguageHeader(), {},
                                  /*stopApp=*/false);
        return;
    }

    if (wifi_ != nullptr && !targetPcId.isEmpty() && !stopDelta.empty()) {
        models::ScreenPostDto write;
        if (stopDelta.video.has_value()) { write.video = QString::fromStdString(*stopDelta.video); }
        if (stopDelta.audio.has_value()) { write.audio = QString::fromStdString(*stopDelta.audio); }
        if (onDone) {
            struct QuitFlushState {
                bool completed = false;
                std::function<void()> cb;
            };
            auto state = std::make_shared<QuitFlushState>();
            state->cb = std::move(onDone);
            const auto finish = [state]() {
                if (state->completed) { return; }
                state->completed = true;
                auto cb = std::move(state->cb);
                if (cb) { cb(); }
            };
            const bool sent =
                wifi_->postScreenAction(targetPcId, acceptLanguageHeader(), write,
                                        [finish](const models::ScreenStateDto&) { finish(); });
            if (!sent) {
                finish();
                return;
            }
            QTimer::singleShot(kQuitFlushTimeoutMs, this, [finish]() { finish(); });
            return;
        }
        wifi_->postScreenAction(targetPcId, acceptLanguageHeader(), write, {});
        return;
    }

    if (onDone) { onDone(); }
}

void ScreenSessionCoordinator::triggerAutoBind(const QString& pcId, bool pictureOpensHere) {
    if (!autoBindCb_) { return; }
    const AutoBindResult bound = autoBindCb_(pcId);
    if (!bound.slotIds.isEmpty()) {
        emit autoBindCompleted(pcId, pcLabelFor(pcId), bound.slotIds, bound.slotNames,
                               pictureOpensHere);
    }
}

void ScreenSessionCoordinator::onAudioSystemStopped(const QString& pcId, std::uint32_t streamId,
                                                    ScreenAudioOutput::StopCause cause) {
    if (shuttingDown_ || activeViewerPcId_ != pcId || activeStreamId_ != streamId ||
        !activeHasSound_) {
        return;
    }
    const std::int64_t curMs = nowMs();
    const bool wasSoundAlone = !activeHasPicture_;
    activeHasSound_ = false;
    if (viewer_) { viewer_->setSound(false); }
    if (cause == ScreenAudioOutput::StopCause::OpenFailed) {
        if (wasSoundAlone) {
            smtcPausedPcId_.clear();
            stopActiveViewer(/*closePlayWin=*/false);
            emitOrDeferSoundNotice(pcId, dish::screen::SoundEndingNotice::CouldNotPlaySound);
        } else if (playWindowOpen_ && playWindowPcId_ == pcId) {
            armTransient(soundFailedUntilMs_, curMs);
        } else {
            emitOrDeferSoundNotice(pcId, dish::screen::SoundEndingNotice::CouldNotPlaySound);
        }
    } else if (wasSoundAlone) {
        smtcPausedPcId_ = pcId;
        stopActiveViewer(/*closePlayWin=*/false);
    } else if (playWindowOpen_ && playWindowPcId_ == pcId) {
        armTransient(soundOffUntilMs_, curMs);
    }

    const auto delta = dish::screen::writeForUserAct(dish::screen::UserAct::SystemStoppedSound,
                                                     writeContextFor(pcId));
    if (!delta.empty() && pcIsLiveAndGranted(pcId)) {
        sendDeltaWrite(pcId, delta, WritePurpose::SoundToggle);
    }
    updateSmtcState();
    updateSoundAloneState();
    emit changed();
}

void ScreenSessionCoordinator::onSmtcPlayPressed() {
    if (shuttingDown_) { return; }
    const QString pcId = !smtcPausedPcId_.isEmpty() ? smtcPausedPcId_ : soundAlonePcId();
    if (pcId.isEmpty() || !pcIsLiveAndGranted(pcId)) {
        smtcPausedPcId_.clear();
        updateSmtcState();
        return;
    }
    smtcPausedPcId_.clear();
    setSoundHere(pcId, true);
}

void ScreenSessionCoordinator::onSmtcPausePressed() {
    if (shuttingDown_) { return; }
    const QString pcId = soundAlonePcId();
    if (pcId.isEmpty()) { return; }
    smtcPausedPcId_ = pcId;
    const auto delta = dish::screen::writeForUserAct(dish::screen::UserAct::SystemStoppedSound,
                                                     writeContextFor(pcId));
    stopActiveViewer(/*closePlayWin=*/false);
    if (!delta.empty() && pcIsLiveAndGranted(pcId)) {
        sendDeltaWrite(pcId, delta, WritePurpose::SoundToggle);
    }
    updateSmtcState();
    updateSoundAloneState();
    emit changed();
}

void ScreenSessionCoordinator::onViewerPollTick() {
    if (shuttingDown_ || !viewer_ || activeStreamId_ == 0U || activeViewerPcId_.isEmpty()) {
        viewerPollTimer_->stop();
        return;
    }

    const std::uint64_t nowUs = steadyNowUs();
    const std::int64_t curMs = nowMs();
    const ViewerReading reading = viewer_->read();
    const QString pcId = activeViewerPcId_;
    bool stateMoved = false;
    bool telemetryMoved = false;

    if (reading.framesShown > 0U && !hasFirstFrame_) {
        hasFirstFrame_ = true;
        applyingSettingsUntilMs_ = 0;
        switchingSettingsUntilMs_ = 0;
        reconfigureNotice_.clear();
        reconfigureNoticeUntilMs_ = 0;
        stateMoved = true;
    }
    if (reading.lastFrameUs != 0ULL && reading.lastFrameUs != lastSinkFrameUs_) {
        lastSinkFrameUs_ = reading.lastFrameUs;
        lastFrameShownUs_ = nowUs;
    }
    if (reading.videoWidth > 0U && reading.videoHeight > 0U) {
        const int w = static_cast<int>(reading.videoWidth);
        const int h = static_cast<int>(reading.videoHeight);
        if (videoWidth_ != w || videoHeight_ != h) {
            videoWidth_ = w;
            videoHeight_ = h;
            stateMoved = true;
        }
    }
    if (reading.shownPerSecond > 0U) {
        const int fps = static_cast<int>(reading.shownPerSecond);
        if (videoFps_ != fps) {
            videoFps_ = fps;
            telemetryMoved = true;
        }
    }
    if (!reading.codec.empty()) {
        const QString nextCodec = QString::fromStdString(reading.codec);
        if (videoCodec_ != nextCodec) {
            videoCodec_ = nextCodec;
            telemetryMoved = true;
        }
    }
    if (!reading.captureStrategy.empty()) {
        const QString nextStrategy = QString::fromStdString(reading.captureStrategy);
        if (captureStrategy_ != nextStrategy) {
            captureStrategy_ = nextStrategy;
            telemetryMoved = true;
        }
    }
    if (latencyUs_ != reading.latencyUs) {
        latencyUs_ = reading.latencyUs;
        telemetryMoved = true;
    }
    if (roundTripUs_ != reading.roundTripUs) {
        roundTripUs_ = reading.roundTripUs;
        telemetryMoved = true;
    }
    if (decodeUs_ != reading.decodeUs) {
        decodeUs_ = reading.decodeUs;
        telemetryMoved = true;
    }
    if (bitsPerSecond_ != reading.bitsPerSecond) {
        bitsPerSecond_ = reading.bitsPerSecond;
        telemetryMoved = true;
    }
    const int sCh = static_cast<int>(reading.soundChannels);
    const int sWait = static_cast<int>(reading.soundWaitingFrames);
    const int sWant = static_cast<int>(reading.soundWantedFrames);
    const int sPer = static_cast<int>(reading.soundEnginePeriodFrames);
    const int sDry = static_cast<int>(reading.soundUnderruns);
    if (soundPlaying_ != reading.soundPlaying || soundChannels_ != sCh ||
        soundWaitingFrames_ != sWait || soundWantedFrames_ != sWant ||
        soundEnginePeriodFrames_ != sPer ||
        soundUsedAudioClient3_ != reading.soundUsedAudioClient3 || soundUnderruns_ != sDry) {
        soundPlaying_ = reading.soundPlaying;
        soundChannels_ = sCh;
        soundWaitingFrames_ = sWait;
        soundWantedFrames_ = sWant;
        soundEnginePeriodFrames_ = sPer;
        soundUsedAudioClient3_ = reading.soundUsedAudioClient3;
        soundUnderruns_ = sDry;
        telemetryMoved = true;
    }

    // Rolling 2 s frame-loss window for D-96 telemetry HUD.
    lossHistory_.push_back(LossSample{curMs, reading.framesShown, reading.framesLost});
    while (lossHistory_.size() > 1U && (curMs - lossHistory_.front().atMs) > kLossWindowMs) {
        lossHistory_.pop_front();
    }
    if (lossHistory_.size() >= 2U) {
        const auto& oldest = lossHistory_.front();
        const auto& newest = lossHistory_.back();
        const std::uint64_t deltaShown =
            newest.shown >= oldest.shown ? (newest.shown - oldest.shown) : 0U;
        const std::uint64_t deltaLost =
            newest.lost >= oldest.lost ? (newest.lost - oldest.lost) : 0U;
        const std::uint64_t total = deltaShown + deltaLost;
        if (total > 0U) {
            const double nextLoss =
                (100.0 * static_cast<double>(deltaLost)) / static_cast<double>(total);
            if (!hasLossSample_ || std::abs(lossPercent_ - nextLoss) >= 0.05) {
                hasLossSample_ = true;
                lossPercent_ = nextLoss;
                telemetryMoved = true;
            }
        }
    }
    if (hdrActive_ != reading.hdr10Active && reading.framesShown > 0U) {
        hdrActive_ = reading.hdr10Active;
        stateMoved = true;
    }

    const bool stalled =
        reading.phase == ViewerPhase::Stalled || reading.phase == ViewerPhase::Silent;
    if (viewerStalled_ != stalled) {
        viewerStalled_ = stalled;
        stateMoved = true;
    }
    if (cannotCapture_ != reading.cannotCapture) {
        cannotCapture_ = reading.cannotCapture;
        stateMoved = true;
    }

    // Check fatal decoder exhaustion.
    if (activeHasPicture_ && reading.decoderSpent) {
        if (auto it = entries_.find(pcId); it != entries_.end()) {
            setLocalPictureEnding(it.value(), dish::screen::EndReason::ViewerFailed, curMs);
        }
        stopActiveViewer(/*closePlayWin=*/true);
        if (pcIsLiveAndGranted(pcId)) {
            dish::screen::ScreenDeltaWrite stopWrite;
            stopWrite.video = "none";
            sendDeltaWrite(pcId, stopWrite, WritePurpose::StopPicture);
        }
        updateSmtcState();
        updateDisplayAwake(nowUs);
        updateSoundAloneState();
        emit changed();
        return;
    }

    // Check media-lane END packet.
    if (reading.phase == ViewerPhase::Ended) {
        const auto reason =
            dish::screen::endReasonFromWireByte(static_cast<std::uint8_t>(reading.endReason));
        if (reason == dish::screen::EndReason::Restarted) {
            // Stream replaced by host (e.g. resolution/codec reset): stop the
            // ended stream and clear activeStreamId_ while keeping Play window
            // open, then fetch the replacement once with bounded retry backoff.
            const std::uint32_t endedStreamId = activeStreamId_;
            stopActiveViewer(/*closePlayWin=*/false);
            awaitingRestartPcId_ = pcId;
            awaitingRestartOldStreamId_ = endedStreamId;
            restartRetryCount_ = 0;
            nextRestartRetryMs_ = curMs + kRestartBackoffMs[0];
            scheduleNextTransient(curMs);
            requestScreenState(pcId);
        } else if (reason == dish::screen::EndReason::AdminStopped) {
            // Wire EndReason::AdminStopped = 14 (ERR-WIRE-13): terminal StayDown
            // with calm stopped notice and zero auto-rejoin.
            clearAwaitingRestart();
            if (auto it = entries_.find(pcId); it != entries_.end()) {
                setLocalPictureEnding(it.value(), dish::screen::EndReason::AdminStopped, curMs);
            }
            stopActiveViewer(/*closePlayWin=*/true);
            requestScreenState(pcId);
        } else {
            clearAwaitingRestart();
            stopActiveViewer(/*closePlayWin=*/activeHasPicture_);
            requestScreenState(pcId);
        }
        updateSmtcState();
        updateDisplayAwake(nowUs);
        updateSoundAloneState();
        emit changed();
        return;
    }

    // Check 5-second silence: nudge authoritative GET /api/screen.
    if (reading.phase == ViewerPhase::Silent &&
        (lastSilentRegetMs_ == 0 || (curMs - lastSilentRegetMs_) >= kSilentRegetCooldownMs)) {
        lastSilentRegetMs_ = curMs;
        requestScreenState(pcId);
    }

    updateDisplayAwake(nowUs);
    const bool telemetryDue =
        telemetryMoved &&
        (lastTelemetryEmitMs_ == 0 || (curMs - lastTelemetryEmitMs_) >= kTelemetryEmitIntervalMs);
    if (stateMoved) { emit changed(); }
    if (telemetryDue) {
        lastTelemetryEmitMs_ = curMs;
        emit statsChanged();
    }
}

void ScreenSessionCoordinator::onCastPollTick() {
    if (shuttingDown_ || wifi_ == nullptr || targetPickerPcId_.isEmpty() ||
        !pcIsLiveAndGranted(targetPickerPcId_)) {
        castPollTimer_->stop();
        return;
    }
    const QString pcId = targetPickerPcId_;
    QPointer<ScreenSessionCoordinator> self(this);
    wifi_->fetchScreenTargets(pcId, [self, pcId](const models::CastTargetsDto& dto) {
        if (self == nullptr || self->shuttingDown_) { return; }
        if (!dto.reachable || dto.httpStatus != 200) { return; }
        auto it = self->entries_.find(pcId);
        if (it == self->entries_.end()) { return; }
        if (it->castTargets != dto.targets || it->castTargetsSearching != dto.searching) {
            it->castTargets = dto.targets;
            it->castTargetsSearching = dto.searching;
            emit self->changed();
        }
    });
}

void ScreenSessionCoordinator::onTransientTimerTimeout() {
    if (shuttingDown_) { return; }
    const std::int64_t curMs = nowMs();
    bool anyChanged = false;

    if (stillRunningUntilMs_ > 0 && curMs >= stillRunningUntilMs_) {
        stillRunningUntilMs_ = 0;
        anyChanged = true;
    }
    if (soundFailedUntilMs_ > 0 && curMs >= soundFailedUntilMs_) {
        soundFailedUntilMs_ = 0;
        anyChanged = true;
    }
    if (soundOffUntilMs_ > 0 && curMs >= soundOffUntilMs_) {
        soundOffUntilMs_ = 0;
        anyChanged = true;
    }
    if (applyingSettingsUntilMs_ > 0 && curMs >= applyingSettingsUntilMs_) {
        applyingSettingsUntilMs_ = 0;
        anyChanged = true;
    }
    if (switchingSettingsUntilMs_ > 0 && curMs >= switchingSettingsUntilMs_) {
        switchingSettingsUntilMs_ = 0;
        anyChanged = true;
    }
    if (reconfigureNoticeUntilMs_ > 0 && curMs >= reconfigureNoticeUntilMs_) {
        reconfigureNoticeUntilMs_ = 0;
        reconfigureNotice_.clear();
        anyChanged = true;
    }

    // Check 8-second Close-app timeout across all PCs (including Cast / other
    // devices where viewerPollTimer_ is not running). When exceeded, surface
    // the persistent "{App} is still running." banner + Force close escalation
    // until dismissed, forced, or the app exits.
    for (PcEntry& entry : entries_) {
        if (entry.closingApp &&
            (curMs - entry.closingStartedMs) >= dish::screen::kCloseAppStillRunningTimeoutMs) {
            const QString timedOutAppId = entry.closingAppId;
            const QList<models::ScreenAppDto> liveApps =
                entry.liveState.has_value() ? entry.liveState->apps : QList<models::ScreenAppDto>{};
            const QString appName =
                appDisplayNameFor(liveApps, entry.rememberedApps, timedOutAppId);
            entry.closingApp = false;
            entry.closingAppId.clear();
            entry.closingStartedMs = 0;
            entry.stillRunningAppId = timedOutAppId;
            entry.stillRunningAppName = appName;
            anyChanged = true;
        }
    }

    if (expireLocalEndings(curMs)) { anyChanged = true; }

    if (!awaitingRestartPcId_.isEmpty() && nextRestartRetryMs_ > 0 &&
        curMs >= nextRestartRetryMs_) {
        handleRestartRetryTimeout(curMs);
        anyChanged = true;
    }

    scheduleNextTransient(curMs);
    if (anyChanged) { emit changed(); }
}

void ScreenSessionCoordinator::armTransient(std::int64_t& slotUntilMs, std::int64_t curMs) {
    slotUntilMs = curMs + dish::screen::kPlayPillTransientMs;
    scheduleNextTransient(curMs);
}

void ScreenSessionCoordinator::setLocalPictureEnding(PcEntry& entry, dish::screen::EndReason reason,
                                                     std::int64_t curMs) {
    entry.localPictureEnding = reason;
    entry.localEndingSetMs = curMs;
    scheduleNextTransient(curMs);
}

void ScreenSessionCoordinator::scheduleNextTransient(std::int64_t curMs) {
    if (shuttingDown_) { return; }
    std::int64_t nextRemaining = 0;
    const auto consider = [&](std::int64_t deadlineMs) {
        if (deadlineMs <= 0) { return; }
        const std::int64_t rem = std::max<std::int64_t>(1, deadlineMs - curMs);
        nextRemaining = nextRemaining == 0 ? rem : std::min(nextRemaining, rem);
    };

    for (const std::int64_t until :
         {stillRunningUntilMs_, soundFailedUntilMs_, soundOffUntilMs_, applyingSettingsUntilMs_,
          switchingSettingsUntilMs_, reconfigureNoticeUntilMs_}) {
        if (until > curMs) { consider(until); }
    }
    if (!awaitingRestartPcId_.isEmpty() && nextRestartRetryMs_ > 0) {
        consider(nextRestartRetryMs_);
    }
    for (const auto& entry : entries_) {
        if (entry.closingApp) {
            consider(entry.closingStartedMs + dish::screen::kCloseAppStillRunningTimeoutMs);
        }
        if (entry.localPictureEnding.has_value()) {
            consider(entry.localEndingSetMs + kEndingExpiryMs);
        }
    }

    if (nextRemaining > 0) {
        const auto clamped = static_cast<int>(
            std::min<std::int64_t>(nextRemaining, std::numeric_limits<int>::max()));
        transientTimer_->start(clamped);
    } else {
        transientTimer_->stop();
    }
}

void ScreenSessionCoordinator::clearAwaitingRestart() {
    awaitingRestartPcId_.clear();
    awaitingRestartOldStreamId_ = 0U;
    restartRetryCount_ = 0;
    nextRestartRetryMs_ = 0;
}

void ScreenSessionCoordinator::handleRestartRetryTimeout(std::int64_t curMs) {
    const QString target = awaitingRestartPcId_;
    if (target.isEmpty() || !pcIsLiveAndGranted(target)) {
        clearAwaitingRestart();
        return;
    }
    if (restartRetryCount_ < static_cast<int>(kRestartBackoffMs.size())) {
        ++restartRetryCount_;
        const std::size_t nextIdx = std::min<std::size_t>(
            static_cast<std::size_t>(restartRetryCount_), kRestartBackoffMs.size() - 1U);
        nextRestartRetryMs_ = curMs + kRestartBackoffMs[nextIdx];
        requestScreenState(target);
        return;
    }
    clearAwaitingRestart();
    if (playWindowPcId_ == target && !activeHasPicture_) {
        playWindowOpen_ = false;
        playWindowPcId_.clear();
    }
    if (auto it = entries_.find(target); it != entries_.end()) {
        setLocalPictureEnding(it.value(), dish::screen::EndReason::ViewerLost, curMs);
    }
}

void ScreenSessionCoordinator::updateSmtcState() {
    const bool playingAlone = !activeHasPicture_ && activeHasSound_ && !activeViewerPcId_.isEmpty();
    const bool pausedAlone = !playingAlone && !playWindowOpen_ && !smtcPausedPcId_.isEmpty() &&
                             pcIsLiveAndGranted(smtcPausedPcId_);
    if (!playingAlone && !pausedAlone) { smtcPausedPcId_.clear(); }
    smtc_.setState(playingAlone || pausedAlone, playingAlone, smtcTitle_.toStdWString());
}

void ScreenSessionCoordinator::updateDisplayAwake(std::uint64_t nowUs) {
    const bool wantAwake =
        playWindowOpen_ && playWindowVisible_ && !playWindowMinimized_ &&
        dish::screen::shouldHoldDisplayAwakeForScreen(activeHasPicture_, lastFrameShownUs_, nowUs);
    if (wantAwake == displayAwakeHeld_) { return; }
    displayAwakeHeld_ = wantAwake;
    if (displayAwakeCb_) { displayAwakeCb_(wantAwake); }
}

void ScreenSessionCoordinator::updateSoundAloneState() {
    const QString pcId = soundAlonePcId();
    const QString pcName = pcId.isEmpty() ? QString() : pcLabelFor(pcId);
    if (pcId == lastSoundAlonePcId_ && pcName == lastSoundAlonePcName_) { return; }
    lastSoundAlonePcId_ = pcId;
    lastSoundAlonePcName_ = pcName;
    emit soundAloneChanged();
}

void ScreenSessionCoordinator::emitOrDeferSoundNotice(const QString& pcId,
                                                      dish::screen::SoundEndingNotice notice) {
    if (notice == dish::screen::SoundEndingNotice::None) { return; }
    if (mainWindowVisible_) {
        emit soundEndingNotice(pcId, pcLabelFor(pcId), static_cast<int>(notice));
    } else {
        deferredSoundNotice_ = DeferredSoundNotice{pcId, notice, nowMs()};
    }
}

bool ScreenSessionCoordinator::expireLocalEndings(std::int64_t curMs) {
    bool expired = false;
    for (auto& entry : entries_) {
        if (entry.localPictureEnding.has_value() &&
            (curMs - entry.localEndingSetMs) >= kEndingExpiryMs) {
            entry.localPictureEnding.reset();
            entry.localEndingSetMs = 0;
            expired = true;
        }
    }
    return expired;
}

void ScreenSessionCoordinator::publishViewerMetadata(const QString& pcId,
                                                     const models::ScreenStateDto& state) {
    if (!viewer_) { return; }
    StreamDescriptorMetadata meta{};
    const auto* conn = wifi_ != nullptr ? wifi_->get(pcId) : nullptr;
    if (conn != nullptr) {
        const auto& scr = conn->hostScreenCapabilities();
        const auto& snd = conn->hostSoundCapabilities();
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
    viewer_->setStreamMetadata(meta);
}

} // namespace dish::source::screen
