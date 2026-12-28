// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Network/MoonlightSession.h"

#include "core/Bits.h"
#include "core/moonlight/HostVendor.h"
#include "core/moonlight/MoonlightCrypto.h"
#include "core/moonlight/MoonlightPairing.h"
#include "core/moonlight/MoonlightRtsp.h"
#include "repository/MoonlightHostRepository.h"
#include "source/screen/ScreenVideoDecoder.h"

#include <QHostAddress>
#include <QLoggingCategory>
#include <QNetworkDatagram>
#include <QSslCertificate>
#include <QStringView>
#include <QTimer>
#include <QUdpSocket>
#include <QUrl>

#include <array>
#include <cstdint>
#include <utility>

namespace dish::net {

Q_LOGGING_CATEGORY(lcMoonlightSession, "dish.moonlight.session")

namespace {

// Only for a session detached from any store, which no live caller builds: a
// host keys pending pairings and session ownership on the uniqueid, so the
// Moonlight-conventional constant collides the moment two installs pair with
// one host. The real id is minted per install by the repository.
constexpr QStringView kFallbackUniqueId = u"0123456789ABCDEF";

std::array<std::uint8_t, 16> toKey16(const moonlight::crypto::Bytes& b) {
    std::array<std::uint8_t, 16> k{};
    for (std::size_t i = 0; i < 16 && i < b.size(); ++i) { k[i] = b[i]; }
    return k;
}

struct DisplayMode {
    int width = 1280;
    int height = 720;
    int fps = 30;
};

// The mode to ask the host for: the smallest a host will take, and the same
// numbers on all three Dish clients. Dish decodes nothing, so every pixel the
// host encodes for this stream is GPU time taken from the game the user is
// playing on that same machine; asking for this client's own screen put a 4K
// request in front of a live Sunshine host and encoder timeouts in its log.
// `sops=0` is what keeps the host from changing the user's display to match,
// so the size asked for here never reaches their desktop.
DisplayMode requestedDisplayMode() { return DisplayMode{}; }

constexpr std::uint32_t kSpeakerFrontLeft = 0x1;
constexpr std::uint32_t kSpeakerFrontRight = 0x2;
constexpr std::uint32_t kStereoChannelCount = 2;

constexpr std::uint32_t surroundAudioInfo(std::uint32_t channelMask, std::uint32_t channelCount) {
    return (channelMask << 16U) | channelCount;
}

constexpr std::uint32_t kStereoAudio =
    surroundAudioInfo(kSpeakerFrontLeft | kSpeakerFrontRight, kStereoChannelCount);

} // namespace

int rtspPortFromSessionUrl(const QString& sessionUrl) {
    const QUrl url(sessionUrl);
    return url.port() > 0 ? url.port() : kDefaultRtspPort;
}

QString rtspTargetFor(const QString& hostIp, const QString& sessionUrl) {
    return QStringLiteral("%1:%2").arg(hostIp).arg(rtspPortFromSessionUrl(sessionUrl));
}

MoonlightSession::MoonlightSession(models::MoonlightHost host, moonlight::Identity identity,
                                   repository::MoonlightHostRepository* repo, QObject* parent)
    : QObject(parent), host_(std::move(host)), identity_(std::move(identity)), repo_(repo),
      http_(new MoonlightHttpClient(this)) {
    uniqueId_ = repo_ != nullptr ? repo_->getOrCreateUniqueId() : kFallbackUniqueId.toString();
    http_->setClientIdentity(identity_);
    // TOFU pin: accept-and-remember the server cert first seen, reject a change.
    http_->setPinVerifier([this](const QString&, const QByteArray& der) {
        if (der.isEmpty() || repo_ == nullptr) { return true; }
        const QString id = host_.id();
        const QString presented = QString::fromUtf8(der.toHex());
        const auto stored = repo_->serverCert(id);
        if (!stored.has_value()) {
            qCInfo(lcMoonlightSession)
                << host_.ip << "pinning its server certificate on first sight";
            repo_->setServerCert(id, presented);
            serverCertMismatch_ = false;
            return true;
        }
        if (*stored == presented) {
            serverCertMismatch_ = false;
            return true;
        }
        // Refusing here aborts the reply, and an aborted reply is indistinguishable
        // from an unplugged cable everywhere downstream. Recording it is what lets
        // the section say "this host was reset" instead of "check your network".
        serverCertMismatch_ = true;
        qCWarning(lcMoonlightSession)
            << host_.ip << "presented a server certificate that is not the pinned one;"
            << "refusing the connection. The host was reset, or something is in the middle.";
        return false;
    });
    wireControlHandlers();
}

void MoonlightSession::detachFromStore() {
    repo_ = nullptr;
    // Without this the verifier above would re-pin the certificate of a host the
    // caller is in the middle of forgetting, because /cancel goes out over TLS.
    http_->setPinVerifier(nullptr);
    qCInfo(lcMoonlightSession) << host_.ip << "detached from the store; nothing more is persisted";
}

MoonlightSession::~MoonlightSession() {
    // The worker first: it may be inside the ENet handshake on control_, which
    // the teardown below cuts. Then the wire, and only the wire. No /cancel from
    // a destructor: the client it would go out on is a child of this object and
    // dies in the same breath, so it never left; and closing Dish is not an
    // unbind, so the app the host is running is left for the next session to
    // resume, which is what the other two clients leave it for.
    if (worker_.joinable()) { worker_.join(); }
    if (pingTimer_ != nullptr) { pingTimer_->stop(); }
    streaming_->store(false, std::memory_order_release);
    // Disconnect ENet control (joining MoonlightRx) strictly BEFORE tearing down
    // mediaReceiver_ so onHdrModeEvent() can never race mediaReceiver_ teardown.
    control_->disconnect();
    closeMediaSockets();
}

void MoonlightSession::setDirectRumbleHandler(DirectRumbleHandler h) {
    const std::lock_guard<thread::TrackedMutex> lock(directHandlersMtx_);
    directHandlersDraft_.rumble = std::move(h);
    directHandlersBox_.publish(std::make_unique<const DirectHandlers>(directHandlersDraft_));
}

void MoonlightSession::setDirectRgbLedHandler(DirectRgbLedHandler h) {
    const std::lock_guard<thread::TrackedMutex> lock(directHandlersMtx_);
    directHandlersDraft_.rgbLed = std::move(h);
    directHandlersBox_.publish(std::make_unique<const DirectHandlers>(directHandlersDraft_));
}

void MoonlightSession::setDirectAdaptiveTriggersHandler(DirectAdaptiveTriggersHandler h) {
    const std::lock_guard<thread::TrackedMutex> lock(directHandlersMtx_);
    directHandlersDraft_.adaptiveTriggers = std::move(h);
    directHandlersBox_.publish(std::make_unique<const DirectHandlers>(directHandlersDraft_));
}

void MoonlightSession::setDirectPlayerLedsHandler(DirectPlayerLedsHandler h) {
    const std::lock_guard<thread::TrackedMutex> lock(directHandlersMtx_);
    directHandlersDraft_.playerLeds = std::move(h);
    directHandlersBox_.publish(std::make_unique<const DirectHandlers>(directHandlersDraft_));
}

const MoonlightSession::DirectHandlers* MoonlightSession::currentDirectHandlers() noexcept {
    if (auto next = directHandlersBox_.take()) { activeDirectHandlers_ = std::move(next); }
    return activeDirectHandlers_.get();
}

// Mixed on THIS thread, where both rumble streams land, so the two can never interleave into a
// torn mix. When a direct lock-free handler (SlotRouter) is installed, dispatches straight to the
// pad mailbox on MoonlightRx with zero GUI-thread hop.
void MoonlightSession::publishRumbleMix(std::uint16_t controllerNumber,
                                        const moonlight::BodyRumble& mixed) {
    if (const DirectHandlers* h = currentDirectHandlers(); h != nullptr && h->rumble) {
        h->rumble(static_cast<int>(controllerNumber), mixed.strong, mixed.weak);
        return;
    }
    QMetaObject::invokeMethod(
        this,
        [this, n = static_cast<int>(controllerNumber), mixed] {
            emit rumbleReceived(n, mixed.strong, mixed.weak);
        },
        Qt::QueuedConnection);
}

void MoonlightSession::onRumbleEvent(const moonlight::RumbleEvent& e) {
    const auto mixed = updateRumbleMix(e.controllerNumber, [&e](moonlight::RumbleMix mix) {
        return moonlight::withBodyRumble(mix, e.lowFreq, e.highFreq);
    });
    publishRumbleMix(e.controllerNumber, mixed);
}

// No pad this client can claim has trigger motors, so the host's trigger stream folds onto the
// body motors instead of being dropped. The fold and the reason live in
// core/moonlight/MoonlightTriggerRumble.h.
void MoonlightSession::onRumbleTriggerEvent(const moonlight::RumbleTriggerEvent& e) {
    const auto mixed = updateRumbleMix(e.controllerNumber, [&e](moonlight::RumbleMix mix) {
        return moonlight::withTriggerRumble(mix, e.left, e.right);
    });
    publishRumbleMix(e.controllerNumber, mixed);
}

void MoonlightSession::onRgbLedEvent(const moonlight::RgbLedEvent& e) {
    if (const DirectHandlers* h = currentDirectHandlers(); h != nullptr && h->rgbLed) {
        h->rgbLed(static_cast<int>(e.controllerNumber), e.r, e.g, e.b);
        return;
    }
    QMetaObject::invokeMethod(
        this, [this, e] { emit rgbLedReceived(e.controllerNumber, e.r, e.g, e.b); },
        Qt::QueuedConnection);
}

void MoonlightSession::onAdaptiveTriggersEvent(const moonlight::AdaptiveTriggersEvent& e) {
    if (const DirectHandlers* h = currentDirectHandlers(); h != nullptr && h->adaptiveTriggers) {
        h->adaptiveTriggers(static_cast<int>(e.controllerNumber), e.left, e.right);
        return;
    }
    QByteArray left(reinterpret_cast<const char*>(e.left.data()),
                    static_cast<qsizetype>(e.left.size()));
    QByteArray right(reinterpret_cast<const char*>(e.right.data()),
                     static_cast<qsizetype>(e.right.size()));
    QMetaObject::invokeMethod(
        this,
        [this, ctrl = static_cast<int>(e.controllerNumber), left, right] {
            emit adaptiveTriggersReceived(ctrl, left, right);
        },
        Qt::QueuedConnection);
}

void MoonlightSession::onPlayerLedsEvent(const moonlight::PlayerLedsEvent& e) {
    if (const DirectHandlers* h = currentDirectHandlers(); h != nullptr && h->playerLeds) {
        h->playerLeds(static_cast<int>(e.controllerNumber), e.ledMask);
        return;
    }
    QMetaObject::invokeMethod(
        this,
        [this, ctrl = static_cast<int>(e.controllerNumber), mask = static_cast<int>(e.ledMask)] {
            emit playerLedsReceived(ctrl, mask);
        },
        Qt::QueuedConnection);
}

void MoonlightSession::onHdrModeEvent(const moonlight::HdrModeEvent& e) {
    if (mediaReceiver_ != nullptr) {
        screen::Hdr10MasteringMetadata meta{};
        if (e.enabled && e.hasMetadata) {
            meta.valid = true;
            meta.redPrimaryX = e.metadata.displayPrimaries[0];
            meta.redPrimaryY = e.metadata.displayPrimaries[1];
            meta.greenPrimaryX = e.metadata.displayPrimaries[2];
            meta.greenPrimaryY = e.metadata.displayPrimaries[3];
            meta.bluePrimaryX = e.metadata.displayPrimaries[4];
            meta.bluePrimaryY = e.metadata.displayPrimaries[5];
            meta.whitePointX = e.metadata.whitePointX;
            meta.whitePointY = e.metadata.whitePointY;
            meta.maxDisplayLuminance = e.metadata.maxDisplayLuminance;
            meta.minDisplayLuminance = e.metadata.minDisplayLuminance;
            meta.maxContentLightLevel = e.metadata.maxContentLightLevel;
            meta.maxFrameAverageLightLevel = e.metadata.maxFrameAverageLightLevel;
        }
        mediaReceiver_->setHdrMode(e.enabled, meta);
    }
    QMetaObject::invokeMethod(
        this, [this, enabled = e.enabled] { emit hdrModeChanged(enabled); }, Qt::QueuedConnection);
}

// The gate is applied on this thread, not the marshalled one: it is what stops motion going out,
// and a queued hop would leave a window where an unsubscribe has arrived but samples still stream.
void MoonlightSession::onMotionRequestEvent(const moonlight::MotionRequestEvent& e) {
    motionGate_->onMotionRequest(e.controllerNumber, e.reportRateHz, e.motionType);
    QMetaObject::invokeMethod(
        this, [this, e] { emit motionRequested(e.controllerNumber, e.reportRateHz, e.motionType); },
        Qt::QueuedConnection);
}

// A host that said it was ending and a link that simply went are two events, because only one of
// them means the app on the other side is gone.
void MoonlightSession::onControlDisconnect(bool terminated) {
    QMetaObject::invokeMethod(
        this,
        [this, terminated] {
            dispatch(terminated ? moonlight::SessionEvent::ServerTerminated
                                : moonlight::SessionEvent::ControlDropped);
        },
        Qt::QueuedConnection);
}

void MoonlightSession::wireControlHandlers() {
    control_->setRumbleHandler([this](const moonlight::RumbleEvent& e) { onRumbleEvent(e); });
    control_->setRumbleTriggerHandler(
        [this](const moonlight::RumbleTriggerEvent& e) { onRumbleTriggerEvent(e); });
    control_->setRgbLedHandler([this](const moonlight::RgbLedEvent& e) { onRgbLedEvent(e); });
    control_->setAdaptiveTriggersHandler(
        [this](const moonlight::AdaptiveTriggersEvent& e) { onAdaptiveTriggersEvent(e); });
    control_->setPlayerLedsHandler(
        [this](const moonlight::PlayerLedsEvent& e) { onPlayerLedsEvent(e); });
    control_->setHdrModeHandler([this](const moonlight::HdrModeEvent& e) { onHdrModeEvent(e); });
    control_->setMotionRequestHandler(
        [this](const moonlight::MotionRequestEvent& e) { onMotionRequestEvent(e); });
    control_->setDisconnectHandler([this](bool terminated) { onControlDisconnect(terminated); });
}

void MoonlightSession::dispatch(moonlight::SessionEvent event) {
    const auto r = moonlight::reduceSession(state_, event);
    if (r.next.has_value()) {
        qCInfo(lcMoonlightSession)
            << host_.ip << "phase" << static_cast<int>(state_.phase) << "->"
            << static_cast<int>(r.next->phase) << "on event" << static_cast<int>(event) << "failure"
            << static_cast<int>(r.next->failure);
        state_ = *r.next;
        syncStreamingFlag();
        emit phaseChanged();
    }
    runEffects(r.effects);
}

bool MoonlightSession::streaming() const { return streaming_->load(std::memory_order_acquire); }

void MoonlightSession::syncStreamingFlag() {
    const bool live = state_.phase == moonlight::SessionPhase::Streaming ||
                      state_.phase == moonlight::SessionPhase::Faltering;
    streaming_->store(live, std::memory_order_release);
}

void MoonlightSession::runEffects(const std::vector<moonlight::SessionEffect>& effects) {
    for (auto e : effects) {
        switch (e) {
        case moonlight::SessionEffect::BeginLaunch:
            beginLaunch();
            break;
        case moonlight::SessionEffect::BeginRtsp:
            beginRtspAndControl();
            break;
        case moonlight::SessionEffect::StartPinging:
            // Skip GUI QUdpSocket ping fallback whenever native mediaReceiver_
            // owns the media UDP sockets so GUI sockets never hijack NAT routing.
            if (mediaReceiver_ == nullptr || !mediaReceiver_->isRunning()) { startPinging(); }
            break;
        case moonlight::SessionEffect::StopPinging:
            if (pingTimer_ != nullptr) { pingTimer_->stop(); }
            break;
        case moonlight::SessionEffect::SendArrival:
            sendPendingArrivals();
            break;
        case moonlight::SessionEffect::Teardown:
            if (pingTimer_ != nullptr) { pingTimer_->stop(); }
            streaming_->store(false, std::memory_order_release);
            // Join MoonlightRx strictly BEFORE stopping mediaReceiver_.
            control_->disconnect();
            closeMediaSockets();
            qCInfo(lcMoonlightSession) << host_.ip << "tearing our end of the session down";
            break;
        case moonlight::SessionEffect::CancelOnHost:
            qCInfo(lcMoonlightSession) << host_.ip << "asking the host to close the app we started";
            cancelHostApp();
            break;
        case moonlight::SessionEffect::BeginPairing:
        case moonlight::SessionEffect::ConnectControl:
        case moonlight::SessionEffect::NotifyFailure:
            // BeginPairing/ConnectControl are driven inline by pair() and the
            // RTSP worker; failure is surfaced through phaseChanged(),
            // failure() and failureMessage().
            break;
        }
    }
}

void MoonlightSession::startPinging() {
    if (mediaReceiver_ != nullptr && mediaReceiver_->isRunning()) { return; }
    if (pingTimer_ == nullptr) {
        pingTimer_ = new QTimer(this);
        pingTimer_->setInterval(500);
        QObject::connect(pingTimer_, &QTimer::timeout, this, &MoonlightSession::onPingTick);
    }
    // The FIRST RTP ping goes out now, not a tick from now: a host that gates
    // media startup on media-port liveness would otherwise sit for a whole tick
    // before seeing the client's address.
    onPingTick();
    if (!pingTimer_->isActive()) { pingTimer_->start(); }
}

void MoonlightSession::onRtspNamedPorts(const RtspHandshakeResult& rtsp) {
    // Only while the handshake that named them is still the current one: a quit
    // that landed in between has torn the media sockets down already.
    if (state_.phase != moonlight::SessionPhase::RtspHandshake) { return; }
    rtsp_ = rtsp;
    rtpPingSeq_ = 0;

    // Launch zero-lock native UDP video/audio media receiver (sends 500 ms
    // X-SS-Ping-Payload pings and feeds ScreenVideoDecoder / ScreenAudioOutput
    // when decodeMedia is active, replacing GUI-thread QUdpSocket polling).
    if (!mediaReceiver_) { mediaReceiver_ = std::make_unique<MoonlightMediaReceiver>(); }
    MoonlightMediaConfig mediaCfg{};
    mediaCfg.hostIp = host_.ip.toStdString();
    mediaCfg.videoPort = rtsp_.videoPort;
    mediaCfg.audioPort = rtsp_.audioPort;
    mediaCfg.videoPingPayload = rtsp_.videoPingPayload;
    mediaCfg.audioPingPayload = rtsp_.audioPingPayload;
    mediaCfg.videoCodec = activeVideoCodec_;
    mediaCfg.hdr10 = activeAnnounce_.hdr10;
    mediaCfg.audioChannels = static_cast<std::uint8_t>(activeAnnounce_.audioChannels);
    mediaCfg.encryptVideo = (activeAnnounce_.encryptionFlags & moonlight::kEncVideo) != 0U;
    mediaCfg.encryptAudio = (activeAnnounce_.encryptionFlags & moonlight::kEncAudio) != 0U;
    mediaCfg.rikey = rikey_;
    mediaCfg.rikeyId = rikeyId_;
    mediaCfg.decodeMedia = streamOptions_.decodeMedia;
    if (!mediaReceiver_->start(mediaCfg, control_, streamOptions_.externalVideoSink)) {
        startPinging();
    } else if (streamOptions_.decodeMedia) {
        emit mediaReceiverChanged();
    }
}

void MoonlightSession::closeMediaSockets() {
    const bool hadMedia = mediaReceiver_ != nullptr && mediaReceiver_->isRunning();
    if (mediaReceiver_ != nullptr) { mediaReceiver_->stop(); }
    if (hadMedia) { emit mediaReceiverChanged(); }
    for (QUdpSocket** socket : {&videoPingSocket_, &audioPingSocket_}) {
        if (*socket == nullptr) { continue; }
        (*socket)->close();
        (*socket)->deleteLater();
        *socket = nullptr;
    }
}

source::screen::ScreenVideoSink* MoonlightSession::mediaVideoSink() noexcept {
    return mediaReceiver_ != nullptr ? mediaReceiver_->videoSink() : nullptr;
}

void MoonlightSession::setMediaSoundEnabled(bool on) noexcept {
    if (mediaReceiver_ != nullptr) { mediaReceiver_->setSoundEnabled(on); }
}

void MoonlightSession::cancelHostApp() {
    ++cancelsInFlight_;
    http_->getHttps(host_.ip, host_.httpsPort, QStringLiteral("/cancel"),
                    {{QStringLiteral("uniqueid"), uniqueId_}}, MoonlightHttpClient::kTlsDeadlineMs,
                    [this](const MoonlightXmlResponse& r) {
                        qCInfo(lcMoonlightSession) << host_.ip << "/cancel reachable" << r.reachable
                                                   << "status" << r.statusCode << r.statusMessage;
                        if (--cancelsInFlight_ == 0) { emit cancelSettled(); }
                    });
}

// What every phase of a run needs: the client whose state the phases build up, the host's two
// ports, and the generation the run started in.
struct MoonlightSession::PairingRun {
    std::shared_ptr<moonlight::PairingClient> pc;
    unsigned generation = 0;
    QString ip;
    int httpPort = 0;
    int httpsPort = 0;
};

// True when a cancel landed between two phases. Without this the chain would report a refusal the
// host never made, because the reply to the phase already in flight still arrives.
bool MoonlightSession::pairAbandoned(const PairingRun& run, const char* phase) const {
    if (pairGeneration_ == run.generation) { return false; }
    qCInfo(lcMoonlightSession) << host_.ip << "pairing was cancelled; dropping the reply to"
                               << phase;
    return true;
}

// A /pair phase refuses the same way /launch does, with HTTP 200 and a status_code of its own, so
// the body is what names the reason.
void MoonlightSession::pairFailed(const char* phase, const MoonlightXmlResponse& r) {
    failureMessage_ = r.statusMessage;
    qCWarning(lcMoonlightSession) << host_.ip << "pairing gave up at" << phase << ": reachable"
                                  << r.reachable << "status" << r.statusCode << r.statusMessage;
    dispatch(moonlight::SessionEvent::PairFailed);
    emit pairingFinished(false);
}

// `phrase=getservercert` is what marks this AS phase 1: a host that does not see it looks the
// uniqueid up in its pending-pairing table instead, finds nothing, and answers `400 Invalid
// uniqueid` in the body, which is what a live Sunshine host did to every attempt without it.
void MoonlightSession::pairPhase1(const PairingRun& run) {
    http_->getHttp(
        run.ip, run.httpPort, QStringLiteral("/pair"),
        {{QStringLiteral("uniqueid"), uniqueId_},
         {QStringLiteral("devicename"), QStringLiteral("Dish")},
         {QStringLiteral("updateState"), QStringLiteral("1")},
         {QStringLiteral("phrase"), QStringLiteral("getservercert")},
         {QStringLiteral("salt"), QString::fromStdString(run.pc->saltHex())},
         {QStringLiteral("clientcert"), QString::fromStdString(run.pc->clientCertHex())}},
        MoonlightHttpClient::kPinEntryDeadlineMs,
        [this, run](const MoonlightXmlResponse& r) { onPairPhase1(run, r); });
}

void MoonlightSession::onPairPhase1(const PairingRun& run, const MoonlightXmlResponse& r) {
    if (pairAbandoned(run, "phase 1")) { return; }
    const std::string plaincert = r.value(QStringLiteral("plaincert")).toStdString();
    if (!r.reachable || !r.ok() || plaincert.empty() || !run.pc->consumeServerCert(plaincert)) {
        pairFailed("phase 1 (salt + clientcert)", r);
        return;
    }
    pairPhase2(run);
}

void MoonlightSession::pairPhase2(const PairingRun& run) {
    http_->getHttp(
        run.ip, run.httpPort, QStringLiteral("/pair"),
        {{QStringLiteral("uniqueid"), uniqueId_},
         {QStringLiteral("clientchallenge"), QString::fromStdString(run.pc->clientChallengeHex())}},
        MoonlightHttpClient::kPlainDeadlineMs,
        [this, run](const MoonlightXmlResponse& r) { onPairPhase2(run, r); });
}

void MoonlightSession::onPairPhase2(const PairingRun& run, const MoonlightXmlResponse& r) {
    if (pairAbandoned(run, "phase 2")) { return; }
    const std::string cr = r.value(QStringLiteral("challengeresponse")).toStdString();
    if (!r.reachable || !r.ok() || cr.empty() || !run.pc->consumeChallengeResponse(cr)) {
        pairFailed("phase 2 (clientchallenge)", r);
        return;
    }
    pairPhase3(run);
}

void MoonlightSession::pairPhase3(const PairingRun& run) {
    http_->getHttp(run.ip, run.httpPort, QStringLiteral("/pair"),
                   {{QStringLiteral("uniqueid"), uniqueId_},
                    {QStringLiteral("serverchallengeresp"),
                     QString::fromStdString(run.pc->serverChallengeRespHex())}},
                   MoonlightHttpClient::kPlainDeadlineMs,
                   [this, run](const MoonlightXmlResponse& r) { onPairPhase3(run, r); });
}

void MoonlightSession::onPairPhase3(const PairingRun& run, const MoonlightXmlResponse& r) {
    if (pairAbandoned(run, "phase 3")) { return; }
    const std::string ps = r.value(QStringLiteral("pairingsecret")).toStdString();
    if (!r.reachable || !r.ok() || ps.empty() || !run.pc->consumePairingSecret(ps)) {
        // A host that answered well can still be refused here: its phase-2 hash did not reproduce
        // from the secret, which is a PIN typed differently on the two ends.
        if (run.pc->error() == moonlight::PairError::PinMismatch) {
            qCWarning(lcMoonlightSession) << host_.ip << "pairing: the host's PIN was not ours";
        }
        pairFailed("phase 3 (serverchallengeresp)", r);
        return;
    }
    pairPhase4(run);
}

void MoonlightSession::pairPhase4(const PairingRun& run) {
    http_->getHttp(run.ip, run.httpPort, QStringLiteral("/pair"),
                   {{QStringLiteral("uniqueid"), uniqueId_},
                    {QStringLiteral("clientpairingsecret"),
                     QString::fromStdString(run.pc->clientPairingSecretHex())}},
                   MoonlightHttpClient::kPlainDeadlineMs,
                   [this, run](const MoonlightXmlResponse& r) { onPairPhase4(run, r); });
}

void MoonlightSession::onPairPhase4(const PairingRun& run, const MoonlightXmlResponse& r) {
    if (pairAbandoned(run, "phase 4")) { return; }
    if (!r.reachable || !r.ok() || !r.paired()) {
        pairFailed("phase 4 (clientpairingsecret)", r);
        return;
    }
    pairPhase5(run);
}

// Over TLS, presenting the client certificate: this is the phase that proves the key the first
// four phases agreed on is the one the host will accept. Those phases proved the peer holds the
// PIN-derived key and signed with the certificate it handed out in phase 1, so this one trusts
// that certificate and no other, whatever is pinned: the pin of a host since rebuilt would refuse
// it, and any other certificate is not the host that paired.
void MoonlightSession::pairPhase5(const PairingRun& run) {
    http_->getHttpsTrusting(run.ip, run.httpsPort, QStringLiteral("/pair"),
                            {{QStringLiteral("uniqueid"), uniqueId_},
                             {QStringLiteral("phrase"), QStringLiteral("pairchallenge")}},
                            provenCertificateOf(run), MoonlightHttpClient::kTlsDeadlineMs,
                            [this, run](const MoonlightXmlResponse& r) { onPairPhase5(run, r); });
}

QByteArray MoonlightSession::provenCertificateOf(const PairingRun& run) {
    return QSslCertificate(QByteArray::fromStdString(run.pc->serverCertPem()), QSsl::Pem).toDer();
}

void MoonlightSession::onPairPhase5(const PairingRun& run, const MoonlightXmlResponse& r) {
    if (pairAbandoned(run, "phase 5")) { return; }
    if (!r.reachable || !r.ok() || !r.paired()) {
        pairFailed("phase 5 (pairchallenge over TLS)", r);
        return;
    }
    host_.paired = true;
    if (repo_ != nullptr) {
        // The pairing proved this certificate, which outranks a pin written on first sight for a
        // host since rebuilt.
        repo_->setServerCert(host_.id(), QString::fromUtf8(provenCertificateOf(run).toHex()));
        serverCertMismatch_ = false;
        repo_->rememberHost(host_);
    }
    qCInfo(lcMoonlightSession) << host_.ip << "paired";
    dispatch(moonlight::SessionEvent::PairSucceeded);
    emit pairingFinished(true);
}

void MoonlightSession::pair(const QString& pin) {
    if (repo_ == nullptr) {
        emit pairingFinished(false);
        return;
    }
    dispatch(moonlight::SessionEvent::StartPairing);

    PairingRun run;
    run.pc = std::make_shared<moonlight::PairingClient>(
        identity_, pin.toStdString(), moonlight::crypto::randomBytes(16),
        moonlight::crypto::randomBytes(16), moonlight::crypto::randomBytes(16));
    if (!run.pc->valid()) {
        dispatch(moonlight::SessionEvent::PairFailed);
        emit pairingFinished(false);
        return;
    }
    run.generation = pairGeneration_;
    run.ip = host_.ip;
    run.httpPort = host_.httpPort;
    run.httpsPort = host_.httpsPort;
    pairPhase1(run);
}

void MoonlightSession::cancelPairing() {
    if (state_.phase != moonlight::SessionPhase::Pairing) { return; }
    ++pairGeneration_;
    qCInfo(lcMoonlightSession) << host_.ip << "pairing cancelled by the user";
    // The phase machine has one way out of Pairing that is not success, and the
    // caller clears the refusal flag the section renders from, so this leaves the
    // wire lifecycle consistent without telling the user the host said no.
    dispatch(moonlight::SessionEvent::PairFailed);
}

void MoonlightSession::launch(const QString& appId) {
    streamOptions_ = MoonlightStreamOptions{};
    streamOptions_.decodeMedia = false;
    pendingAppId_ = appId;
    dispatch(moonlight::SessionEvent::StartLaunch);
}

void MoonlightSession::launchWithOptions(const QString& appId,
                                         const MoonlightStreamOptions& options) {
    streamOptions_ = options;
    pendingAppId_ = appId;
    dispatch(moonlight::SessionEvent::StartLaunch);
}

void MoonlightSession::reconfigureStream(const QString& appId,
                                         const MoonlightStreamOptions& options) {
    streamOptions_ = options;
    if (!appId.isEmpty()) { pendingAppId_ = appId; }

    // If not currently streaming, perform a normal launch.
    if (state_.phase != moonlight::SessionPhase::Streaming &&
        state_.phase != moonlight::SessionPhase::Faltering) {
        dispatch(moonlight::SessionEvent::StartLaunch);
        return;
    }

    // Graceful mid-stream reconfigure (D-103 §4.4): tear down ONLY local media
    // and control transport (no /cancel, so the running game stays intact),
    // rotate rikey, and call /resume -> RTSP ANNOUNCE with updated options.
    // Match ~MoonlightSession() / Teardown ordering strictly: stop worker,
    // mark not streaming, and disconnect ENet control (joining MoonlightRx)
    // BEFORE closing mediaReceiver_ so onHdrModeEvent() can never race teardown.
    if (worker_.joinable()) { worker_.join(); }
    if (pingTimer_ != nullptr) { pingTimer_->stop(); }
    streaming_->store(false, std::memory_order_release);
    control_->disconnect();
    closeMediaSockets();

    const auto rikeyBytes = moonlight::crypto::randomBytes(16);
    rikey_ = toKey16(rikeyBytes);
    const auto idBytes = moonlight::crypto::randomBytes(4);
    rikeyId_ = bits::loadLe32(idBytes.data());

    state_.phase = moonlight::SessionPhase::Launching;
    state_.failure = moonlight::SessionFailure::None;
    syncStreamingFlag();
    emit phaseChanged();
    requestResume();
}

void MoonlightSession::pairWithOtp(const QString& otp, const QString& passphrase) {
    ++pairGeneration_;
    dispatch(moonlight::SessionEvent::StartPairing);
    const unsigned gen = pairGeneration_;
    const auto passHash = moonlight::crypto::sha256(
        reinterpret_cast<const std::uint8_t*>(passphrase.toUtf8().constData()),
        static_cast<std::size_t>(passphrase.toUtf8().size()));
    const QString hashHex =
        QString::fromStdString(moonlight::crypto::hexEncode(passHash.data(), passHash.size()));
    http_->getHttp(host_.ip, host_.httpPort, QStringLiteral("/pair"),
                   {{QStringLiteral("uniqueid"), uniqueId_},
                    {QStringLiteral("devicename"), QStringLiteral("Dish")},
                    {QStringLiteral("updateState"), QStringLiteral("1")},
                    {QStringLiteral("phrase"), QStringLiteral("otppair")},
                    {QStringLiteral("otp"), otp},
                    {QStringLiteral("passphrase"), hashHex}},
                   MoonlightHttpClient::kPlainDeadlineMs,
                   [this, gen](const MoonlightXmlResponse& r) {
                       if (pairGeneration_ != gen) { return; }
                       const bool ok = r.reachable && r.ok() && r.paired();
                       dispatch(ok ? moonlight::SessionEvent::PairSucceeded
                                   : moonlight::SessionEvent::PairFailed);
                       emit pairingFinished(ok);
                   });
}

void MoonlightSession::fetchAppArtwork(const QString& appId, ArtworkCallback cb) {
    if (!cb || appId.isEmpty()) { return; }
    http_->getHttps(host_.ip, host_.httpsPort, QStringLiteral("/appasset"),
                    {{QStringLiteral("uniqueid"), uniqueId_},
                     {QStringLiteral("appid"), appId},
                     {QStringLiteral("AssetType"), QStringLiteral("2")},
                     {QStringLiteral("AssetIdx"), QStringLiteral("0")}},
                    MoonlightHttpClient::kTlsDeadlineMs,
                    [cb = std::move(cb)](const MoonlightXmlResponse& r) {
                        const bool ok = r.reachable && r.httpStatus == 200 && !r.rawBody.isEmpty();
                        cb(ok ? r.rawBody : QByteArray{}, ok);
                    });
}

// The /launch request with every parameter beside the reason it is sent. Long because the
// parameter list IS the contract with the host, read against the other two clients' launches.
void MoonlightSession::beginLaunch() {
    failureMessage_.clear();
    resumeAvailable_ = false;

    // Fresh control-stream key material for this session.
    const auto rikeyBytes = moonlight::crypto::randomBytes(16);
    rikey_ = toKey16(rikeyBytes);
    const auto idBytes = moonlight::crypto::randomBytes(4);
    rikeyId_ = bits::loadLe32(idBytes.data());

    const DisplayMode fallbackMode = requestedDisplayMode();
    const int reqW =
        streamOptions_.decodeMedia ? std::max(streamOptions_.width, 640) : fallbackMode.width;
    const int reqH =
        streamOptions_.decodeMedia ? std::max(streamOptions_.height, 360) : fallbackMode.height;
    const int reqFps =
        streamOptions_.decodeMedia ? std::clamp(streamOptions_.fps, 30, 240) : fallbackMode.fps;
    const int audioCh = streamOptions_.decodeMedia ? streamOptions_.audioChannels : 2;
    const std::uint32_t surroundInfo = moonlight::surroundAudioInfoFor(audioCh);

    const QString modeString = QStringLiteral("%1x%2x%3").arg(reqW).arg(reqH).arg(reqFps);
    qCInfo(lcMoonlightSession) << host_.ip << "launching app"
                               << (pendingAppId_.isEmpty() ? QStringLiteral("<default>")
                                                           : pendingAppId_)
                               << "at" << modeString
                               << (streamOptions_.decodeMedia ? "(full media)" : "(pad-only)");

    std::map<QString, QString> query{
        {QStringLiteral("uniqueid"), uniqueId_},
        {QStringLiteral("appid"), pendingAppId_.isEmpty() ? QStringLiteral("1") : pendingAppId_},
        {QStringLiteral("mode"), modeString},
        {QStringLiteral("additionalStates"), QStringLiteral("1")},
        {QStringLiteral("sops"), QStringLiteral("0")},
        {QStringLiteral("rikey"), QString::fromStdString(moonlight::crypto::hexEncode(rikeyBytes))},
        {QStringLiteral("rikeyid"), QString::number(rikeyId_)},
        {QStringLiteral("localAudioPlayMode"),
         streamOptions_.decodeMedia ? QStringLiteral("0") : QStringLiteral("1")},
        {QStringLiteral("surroundAudioInfo"), QString::number(surroundInfo)},
    };
    // Apollo / Vibepollo virtual display, scale factor, and double-refresh parameters.
    if (streamOptions_.decodeMedia && host_.supportsVirtualDisplay) {
        query[QStringLiteral("virtualDisplay")] =
            streamOptions_.virtualDisplay ? QStringLiteral("1") : QStringLiteral("0");
        if (streamOptions_.virtualDisplay && streamOptions_.scaleFactor > 0) {
            query[QStringLiteral("scaleFactor")] = QString::number(streamOptions_.scaleFactor);
        }
    }
    if (streamOptions_.decodeMedia && streamOptions_.hdr10) {
        query[QStringLiteral("hdrMode")] = QStringLiteral("1");
    }
    if (streamOptions_.decodeMedia && host_.supportsDoubleRefresh && streamOptions_.doubleRefresh) {
        query[QStringLiteral("double_refresh")] = QStringLiteral("1");
    }
    requestSession(QStringLiteral("/launch"), query);
}

void MoonlightSession::requestSession(const QString& path,
                                      const std::map<QString, QString>& query) {
    const bool resuming = path == QLatin1String("/resume");
    http_->getHttps(
        host_.ip, host_.httpsPort, path, query, MoonlightHttpClient::kTlsDeadlineMs,
        [this, resuming](const MoonlightXmlResponse& r) { onLaunchReply(r, resuming); });
}

// A refusal arrives as HTTP 200 carrying a status_code of its own, so this runs on a reply the
// transport called a success. `resumeAvailable` is kept because the UI states it separately from
// the failure: a busy host that will hand the session back reads differently from one that will
// not.
void MoonlightSession::onSessionRefused(const MoonlightXmlResponse& r, bool resuming) {
    failureMessage_ = r.statusMessage;
    resumeAvailable_ = r.resumeAvailable;
    qCWarning(lcMoonlightSession) << host_.ip << "refused the session:" << r.statusCode
                                  << r.statusMessage << "resume" << r.resumeAvailable;
    if (resuming) {
        // The host named this session ours to take back and then would not hand it over. There is
        // nothing left to try but closing it.
        qCWarning(lcMoonlightSession) << host_.ip << "refused the resume it offered";
        dispatch(moonlight::SessionEvent::ResumeRefused);
        return;
    }
    if (r.appAlreadyRunning() && r.resumeAvailable) {
        qCInfo(lcMoonlightSession) << host_.ip << "app already running and resumable, resuming";
        requestResume();
        return;
    }
    dispatch(r.appAlreadyRunning() ? moonlight::SessionEvent::LaunchRefusedBusy
                                   : moonlight::SessionEvent::LaunchFailed);
}

// The host answers a launch and a resume the same way, so this is the one reply reader for both.
void MoonlightSession::requestResume() {
    const int audioCh = streamOptions_.decodeMedia ? streamOptions_.audioChannels : 2;
    const std::uint32_t surroundInfo =
        streamOptions_.decodeMedia ? moonlight::surroundAudioInfoFor(audioCh) : kStereoAudio;
    std::map<QString, QString> query{
        {QStringLiteral("uniqueid"), uniqueId_},
        {QStringLiteral("rikey"),
         QString::fromStdString(moonlight::crypto::hexEncode(rikey_.data(), rikey_.size()))},
        {QStringLiteral("rikeyid"), QString::number(rikeyId_)},
        {QStringLiteral("surroundAudioInfo"), QString::number(surroundInfo)},
    };
    if (streamOptions_.decodeMedia) {
        const int reqW = std::max(streamOptions_.width, 640);
        const int reqH = std::max(streamOptions_.height, 360);
        const int reqFps = std::clamp(streamOptions_.fps, 30, 240);
        query[QStringLiteral("mode")] = QStringLiteral("%1x%2x%3").arg(reqW).arg(reqH).arg(reqFps);
        query[QStringLiteral("localAudioPlayMode")] = QStringLiteral("0");
        if (streamOptions_.hdr10) { query[QStringLiteral("hdrMode")] = QStringLiteral("1"); }
        if (host_.supportsVirtualDisplay) {
            query[QStringLiteral("virtualDisplay")] =
                streamOptions_.virtualDisplay ? QStringLiteral("1") : QStringLiteral("0");
        }
    }
    requestSession(QStringLiteral("/resume"), query);
}

// A 200 that is ok() is still not a session: a host that neither started one nor handed one back
// says so in the body, and treating that as live would leave the client talking RTSP to nothing.
void MoonlightSession::onSessionAccepted(const MoonlightXmlResponse& r) {
    rtspTarget_ = rtspTargetFor(host_.ip, r.value(QStringLiteral("sessionUrl0")));
    qCInfo(lcMoonlightSession) << host_.ip << "session accepted, RTSP at" << rtspTarget_
                               << "gamesession" << r.value(QStringLiteral("gamesession"))
                               << "resume" << r.value(QStringLiteral("resume"));

    if (r.value(QStringLiteral("gamesession")) == QLatin1String("1") ||
        r.value(QStringLiteral("resume")) == QLatin1String("1")) {
        dispatch(moonlight::SessionEvent::LaunchSucceeded);
        return;
    }
    failureMessage_ = r.statusMessage;
    qCWarning(lcMoonlightSession) << host_.ip
                                  << "session reply named neither a gamesession nor a resume";
    dispatch(moonlight::SessionEvent::LaunchFailed);
}

void MoonlightSession::onLaunchReply(const MoonlightXmlResponse& r, bool resuming) {
    if (!r.reachable) {
        qCWarning(lcMoonlightSession) << host_.ip << "session request did not reach the host";
        dispatch(moonlight::SessionEvent::Unreachable);
        return;
    }
    // THE HOST SAYS NO IN THE BODY, so the transport status proves nothing.
    if (!r.ok()) {
        onSessionRefused(r, resuming);
        return;
    }
    onSessionAccepted(r);
}

// The worker thread's whole life in one closure, on purpose: what it captures, the handshake it
// runs and the three results it hands back to the Qt thread are one sequence, and a function per
// step would hide which thread each line runs on.
void MoonlightSession::beginRtspAndControl() {
    if (worker_.joinable()) { worker_.join(); }
    // Captured from non-const locals, so the closure's members are non-const
    // and std::thread moves it into place: a const std::string member would
    // have to be copied instead, and a copy can throw where a move cannot.
    QString target = rtspTarget_;
    std::string ip = host_.ip.toStdString();
    std::array<std::uint8_t, 16> rikey = rikey_;
    const bool decodeMedia = streamOptions_.decodeMedia;
    DisplayMode fallbackMode = requestedDisplayMode();

    moonlight::AnnounceConfig announce{};
    if (decodeMedia) {
        const auto negotiated = moonlight::selectBestCodecMode(
            host_.codecModeSupport, source::screen::ScreenVideoDecoder::supportsAv1(),
            source::screen::ScreenVideoDecoder::supportsAv1Main10(),
            source::screen::ScreenVideoDecoder::supportsHevc(),
            source::screen::ScreenVideoDecoder::supportsHevcMain10(),
            source::screen::ScreenVideoDecoder::supportsYuv444(), streamOptions_.hdr10,
            streamOptions_.chroma444, streamOptions_.preferredCodec);
        announce.width = std::max(streamOptions_.width, 640);
        announce.height = std::max(streamOptions_.height, 360);
        announce.fps = std::clamp(streamOptions_.fps, 30, 240);
        announce.clientRefreshRateX100 = streamOptions_.refreshRateX100 >= 3000
                                             ? streamOptions_.refreshRateX100
                                             : (announce.fps * 100);
        announce.bitrateKbps = streamOptions_.bitrateKbps > 0 ? streamOptions_.bitrateKbps : 25000;
        announce.packetSize = 1392;
        announce.bitStreamFormat = negotiated.bitStreamFormat;
        announce.hdr10 = negotiated.hdr10;
        announce.chroma444 = negotiated.chroma444;
        announce.audioChannels = streamOptions_.audioChannels;
        announce.doubleRefresh = host_.supportsDoubleRefresh && streamOptions_.doubleRefresh;
        announce.encryptionFlags = moonlight::kEncControlV2;
        activeVideoCodec_ = negotiated.codecName;
    } else {
        announce.width = fallbackMode.width;
        announce.height = fallbackMode.height;
        announce.fps = fallbackMode.fps;
        activeVideoCodec_ = "h264";
    }
    activeAnnounce_ = announce;

    worker_ = std::thread([this, target = std::move(target), ip = std::move(ip), rikey, decodeMedia,
                           fallbackMode, announce] {
        // target is "ip:port".
        std::uint16_t rtspPort = 48010;
        const int colon = target.lastIndexOf(QLatin1Char(':'));
        if (colon >= 0) { rtspPort = static_cast<std::uint16_t>(target.mid(colon + 1).toUShort()); }

        MoonlightRtspClient rtsp(ip, rtspPort);
        const auto result =
            decodeMedia ? rtsp.handshake(announce)
                        : rtsp.handshake(fallbackMode.width, fallbackMode.height, fallbackMode.fps);
        if (!result.has_value() || result->controlPort == 0) {
            const QString stage = QString::fromStdString(rtsp.lastStage());
            QMetaObject::invokeMethod(
                this,
                [this, stage] {
                    failureMessage_ = stage;
                    onRtspFinished(false, false, RtspHandshakeResult{});
                },
                Qt::QueuedConnection);
            return;
        }
        // The media ports are pinged from this moment, not from when the ENet
        // handshake below has finished: the host counts its initial-ping
        // deadline from its own session start. Each closure owns a non-const
        // copy of the result, for the same reason as the thread's own captures.
        QMetaObject::invokeMethod(
            this, [this, handshake = *result] { onRtspNamedPorts(handshake); },
            Qt::QueuedConnection);
        const bool ok = control_->connect(ip, result->controlPort, rikey, result->connectData);
        QMetaObject::invokeMethod(
            this, [this, ok, handshake = *result] { onRtspFinished(true, ok, handshake); },
            Qt::QueuedConnection);
    });
}

void MoonlightSession::onRtspFinished(bool rtspOk, bool controlOk,
                                      const RtspHandshakeResult& rtsp) {
    // Held for onPingTick: the media ports and their SETUP ping payloads.
    rtsp_ = rtsp;
    rtpPingSeq_ = 0;
    if (!rtspOk) {
        qCWarning(lcMoonlightSession) << host_.ip << "RTSP handshake gave up at" << failureMessage_;
        dispatch(moonlight::SessionEvent::RtspFailed);
        return;
    }
    dispatch(moonlight::SessionEvent::RtspSucceeded);
    if (!controlOk) {
        qCWarning(lcMoonlightSession)
            << host_.ip << "ENet control connect to port" << rtsp.controlPort << "failed";
    }
    dispatch(controlOk ? moonlight::SessionEvent::ControlConnected
                       : moonlight::SessionEvent::ControlConnectFailed);
}

void MoonlightSession::onPingTick() {
    // Never steal NAT routing or discard media packets while native
    // MoonlightMediaReceiver is running its own zero-lock UDP media loops.
    if (mediaReceiver_ != nullptr && mediaReceiver_->isRunning()) {
        if (pingTimer_ != nullptr) { pingTimer_->stop(); }
        return;
    }
    if (rtsp_.videoPort == 0 && rtsp_.audioPort == 0) { return; }

    const QHostAddress dest(host_.ip);
    auto ping = [&](QUdpSocket*& socket, std::uint16_t port, const std::string& payload) {
        if (port == 0) { return; }
        if (socket == nullptr) {
            socket = new QUdpSocket(this);
            // Any local port: the SS_PING form is matched by its payload, not by
            // where it came from, and the host answers whatever it observes.
            if (!socket->bind(QHostAddress::AnyIPv4, 0)) {
                socket->deleteLater();
                socket = nullptr;
                return;
            }
            qCDebug(lcMoonlightSession) << host_.ip << "media ping socket for port" << port
                                        << "bound to local port" << socket->localPort();
        }
        const auto datagram = moonlight::encodeRtpPing(payload, rtpPingSeq_);
        socket->writeDatagram(reinterpret_cast<const char*>(datagram.data()),
                              static_cast<qint64>(datagram.size()), dest, port);
        constexpr int kMaxDrainPerTick = 64;
        std::array<char, 64> discard{};
        for (int drained = 0; drained < kMaxDrainPerTick && socket->hasPendingDatagrams();
             ++drained) {
            socket->readDatagram(discard.data(), static_cast<qint64>(discard.size()));
        }
    };
    ping(videoPingSocket_, rtsp_.videoPort, rtsp_.videoPingPayload);
    ping(audioPingSocket_, rtsp_.audioPort, rtsp_.audioPingPayload);
    if (rtpPingSeq_ == 0) {
        qCInfo(lcMoonlightSession) << host_.ip << "media pings started: video" << rtsp_.videoPort
                                   << "audio" << rtsp_.audioPort << "payload"
                                   << static_cast<int>(rtsp_.videoPingPayload.size()) << "chars";
    }
    ++rtpPingSeq_;
}

void MoonlightSession::refreshApps() {
    http_->getHttps(host_.ip, host_.httpsPort, QStringLiteral("/applist"),
                    {{QStringLiteral("uniqueid"), uniqueId_}}, MoonlightHttpClient::kTlsDeadlineMs,
                    [this](const MoonlightXmlResponse& r) {
                        // /applist refuses in the body too: an unpaired client
                        // gets HTTP 200 with a status_code of its own.
                        if (!r.reachable || !r.ok()) {
                            qCWarning(lcMoonlightSession)
                                << host_.ip << "/applist gave nothing back: reachable"
                                << r.reachable << "status" << r.statusCode << r.statusMessage;
                            emit appsDetailReady({}, false, r.unauthorized());
                            emit appListReady({}, {}, false, r.unauthorized());
                            return;
                        }
                        const QList<MoonlightApp> parsed = parseMoonlightAppList(r.rawBody);
                        cachedApps_ = parsed;
                        QStringList ids;
                        QStringList titles;
                        for (const auto& app : parsed) {
                            ids.append(app.id);
                            titles.append(app.title);
                        }
                        emit appsDetailReady(parsed, true, false);
                        emit appListReady(ids, titles, true, false);
                    });
}

void MoonlightSession::probe() {
    http_->getHttp(
        host_.ip, host_.httpPort, QStringLiteral("/serverinfo"),
        {{QStringLiteral("uniqueid"), uniqueId_}}, MoonlightHttpClient::kPlainDeadlineMs,
        [this](const MoonlightXmlResponse& r) {
            const QString uniqueId = r.value(QStringLiteral("uniqueid"));
            // The PairStatus is logged and goes no further. It is a diagnostic
            // about the host, never an answer about this client's trust.
            qCInfo(lcMoonlightSession)
                << host_.ip << "/serverinfo reachable" << r.reachable << "PairStatus"
                << r.value(QStringLiteral("PairStatus")) << "uniqueid" << uniqueId;
            // An error from whatever holds the port is not the host answering.
            const bool hostAnswered = r.reachable && r.ok();
            if (hostAnswered) {
                serverAppVersion_ = r.value(QStringLiteral("appversion"));
                const std::string_view xmlView(r.rawBody.constData(),
                                               static_cast<std::size_t>(r.rawBody.size()));
                const auto meta = moonlight::parseServerInfoXml(xmlView);
                const bool fromPunktfunk = host_.vendorToken == QLatin1String("punktfunk");
                const auto vendor = moonlight::detectHostVendor(meta, fromPunktfunk);
                if (!meta.macAddress.empty()) {
                    host_.macAddress = QString::fromStdString(meta.macAddress);
                }
                host_.vendorToken = QString::fromLatin1(
                    moonlight::vendorWireToken(vendor.vendor).data(),
                    static_cast<qsizetype>(moonlight::vendorWireToken(vendor.vendor).size()));
                host_.codecModeSupport = meta.codecModeSupport;
                host_.maxControllers = vendor.maxControllers;
                host_.supportsOtpPairing = vendor.supportsOtpPairing;
                host_.supportsVirtualDisplay = vendor.supportsVirtualDisplay;
                host_.supportsDoubleRefresh = vendor.supportsDoubleRefresh;
                host_.supportsClipboard = vendor.supportsClipboard;
                host_.viewOnlyPermission = vendor.viewOnlyPermission;
                emit serverInfoUpdated(host_);
            }
            emit probeFinished(hostAnswered, uniqueId);
        });
}

void MoonlightSession::sendControllerState(const moonlight::ControllerState& state) {
    if (!streaming()) { return; }
    control_->sendControllerState(state);
}

void MoonlightSession::sendControllerArrival(std::uint8_t number, std::uint8_t type,
                                             std::uint8_t caps, std::uint32_t supportedButtons) {
    arrivals_[number] = PadArrival{type, caps, supportedButtons};
    if (!streaming()) {
        qCInfo(lcMoonlightSession)
            << host_.ip << "pad" << number << "announced before the stream is live; held";
        return;
    }
    qCInfo(lcMoonlightSession) << host_.ip << "CONTROLLER_ARRIVAL pad" << number << "type" << type
                               << "caps" << caps << "buttons" << supportedButtons;
    control_->sendControllerArrival(number, type, caps, supportedButtons);
    sendInitialState(number);
}

std::uint16_t MoonlightSession::presentMask() const {
    std::uint16_t mask = 0;
    for (const auto& [number, pad] : arrivals_) {
        mask = static_cast<std::uint16_t>(mask | (1U << number));
    }
    return mask;
}

void MoonlightSession::sendInitialState(std::uint8_t number) {
    moonlight::ControllerState state;
    state.controllerNumber = number;
    state.activeGamepadMask = presentMask();
    control_->sendControllerState(state);
}

void MoonlightSession::forgetControllerArrival(std::uint8_t number) { arrivals_.erase(number); }

std::optional<moonlight::AnnouncedPad> MoonlightSession::announcedPad(std::uint8_t number) const {
    const auto it = arrivals_.find(number);
    if (it == arrivals_.end()) { return std::nullopt; }
    return moonlight::AnnouncedPad{it->second.type, it->second.capabilities};
}

// The pad the host builds next starts from nothing, so it has to ask for motion again before any
// goes out: a subscription the old pad made is not one the new pad made.
void MoonlightSession::sendControllerReplug(std::uint8_t number, std::uint8_t type,
                                            std::uint8_t caps, std::uint32_t supportedButtons) {
    arrivals_[number] = PadArrival{type, caps, supportedButtons};
    forgetMotionSubscriptions(number);
    if (!streaming()) {
        qCInfo(lcMoonlightSession)
            << host_.ip << "pad" << number << "announced again before the stream is live; held";
        return;
    }
    qCInfo(lcMoonlightSession) << host_.ip << "replugging pad" << number << "as type" << type
                               << "caps" << caps;
    const auto otherPads = static_cast<std::uint16_t>(presentMask() & ~(1U << number));
    control_->sendControllerReplug(number, otherPads, type, caps, supportedButtons);
    sendInitialState(number);
}

void MoonlightSession::sendPendingArrivals() {
    for (const auto& [number, pad] : arrivals_) {
        qCInfo(lcMoonlightSession)
            << host_.ip << "CONTROLLER_ARRIVAL pad" << number << "type" << pad.type << "caps"
            << pad.capabilities << "buttons" << pad.supportedButtons;
        control_->sendControllerArrival(number, pad.type, pad.capabilities, pad.supportedButtons);
        sendInitialState(number);
    }
}

moonlight::BodyRumble MoonlightSession::updateRumbleMix(
    int controllerNumber, const std::function<moonlight::RumbleMix(moonlight::RumbleMix)>& apply) {
    if (controllerNumber < 0 || static_cast<std::size_t>(controllerNumber) >= rumbleMix_.size()) {
        return moonlight::mixRumble(apply(moonlight::RumbleMix{}));
    }
    auto& mix = rumbleMix_[static_cast<std::size_t>(controllerNumber)];
    mix = apply(mix);
    return moonlight::mixRumble(mix);
}

bool MoonlightSession::sendControllerMotion(std::uint8_t number, std::uint8_t motionType, float x,
                                            float y, float z) {
    if (!streaming()) { return false; }
    // Steady clock, not wall clock: a system time change must not open the gate
    // for a second or wedge it shut for an hour.
    const auto nowUs = std::chrono::duration_cast<std::chrono::microseconds>(
                           std::chrono::steady_clock::now().time_since_epoch())
                           .count();
    if (!motionGate_->shouldSend(number, motionType, nowUs)) { return false; }
    control_->sendControllerMotion(number, motionType, x, y, z);
    return true;
}

void MoonlightSession::sendControllerTouch(std::uint8_t number,
                                           const moonlight::TouchEvent& event) {
    if (!streaming()) { return; }
    control_->sendControllerTouch(number, event.eventType, event.pointerId, event.x, event.y,
                                  event.pressure);
}

void MoonlightSession::sendControllerBattery(std::uint8_t number, std::uint8_t batteryState,
                                             std::uint8_t percentage) {
    if (!streaming()) { return; }
    control_->sendControllerBattery(number, batteryState, percentage);
}

void MoonlightSession::quit() {
    if (state_.phase == moonlight::SessionPhase::Idle ||
        state_.phase == moonlight::SessionPhase::Closed) {
        return;
    }
    dispatch(moonlight::SessionEvent::UserQuit);
}

} // namespace dish::net
