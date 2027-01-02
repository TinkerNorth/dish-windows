// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The Moonlight session coordinator: the sibling of WifiConnectionManager on the
// Satellite path. It turns world signals into MoonlightSessionMachine events,
// runs the reducer, and executes the resulting effects against the HTTP, RTSP
// and ENet layers. One instance drives one host.
//
// Flow: pair() runs the five HTTP phases; launch() runs /serverinfo -> /launch
// (or /resume) -> the RTSP handshake -> the ENet control connect, then the
// stream is live and sendControllerState() forwards input on the hot path.
// Inbound rumble / trigger / LED / motion-request events are surfaced as Qt
// signals so AppModel can route them through the same plumbing the Satellite
// path uses.
//
// The blocking RTSP + ENet-connect work runs on a worker thread; results are
// marshalled back to this object's thread with a queued signal.

#pragma once

#include "Network/MoonlightControlChannel.h"
#include "Models/MoonlightHost.h"
#include "Network/MoonlightHttpClient.h"
#include "Network/MoonlightMediaReceiver.h"
#include "Network/MoonlightRtspClient.h"
#include "core/moonlight/HostVendor.h"
#include "core/moonlight/MoonlightControl.h"
#include "core/moonlight/MoonlightIdentity.h"
#include "core/moonlight/MoonlightPadSlots.h"
#include "core/moonlight/MoonlightRtsp.h"
#include "core/moonlight/MoonlightSessionMachine.h"
#include "core/moonlight/MoonlightTelemetry.h"
#include "core/moonlight/MoonlightTouchDiffer.h"
#include "core/moonlight/MoonlightTriggerRumble.h"
#include "core/thread/LatestValue.h"
#include "core/thread/TrackedMutex.h"

#include <QObject>
#include <QPointer>
#include <QString>

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>

namespace dish::repository {
class MoonlightHostRepository;
}

class QTimer;
class QUdpSocket;

namespace dish::net {

// Moonlight's well-known RTSP port, used when the host names none.
constexpr int kDefaultRtspPort = 48010;

// Where the RTSP handshake goes, from the host we asked and the `sessionUrl0` it answered with.
// The HOST'S OWN ADDRESS WINS: sessionUrl0 routinely carries the host's idea of itself, which on a
// machine with more than one interface is not the address that reached it. Only the port is taken.
// A url that cannot be read is not a reason to abandon a session the host accepted, so it falls
// back to kDefaultRtspPort rather than failing.
int rtspPortFromSessionUrl(const QString& sessionUrl);
QString rtspTargetFor(const QString& hostIp, const QString& sessionUrl);

struct MoonlightStreamOptions {
    bool decodeMedia = false; // true for first-class Play Window streaming; false for pad-only
    int width = 1920;
    int height = 1080;
    int fps = 60;
    int refreshRateX100 = 0; // exact fractional refresh Hz * 100 when > 0
    int bitrateKbps = 20000;
    int audioChannels = 2; // 2, 6, or 8
    bool hdr10 = false;
    bool chroma444 = false;
    bool virtualDisplay = true;
    bool doubleRefresh = false;
    int scaleFactor = 100;
    std::string preferredCodec = "auto";
    source::screen::ScreenVideoSink* externalVideoSink = nullptr;
};

class MoonlightSession : public QObject {
    Q_OBJECT
  public:
    MoonlightSession(models::MoonlightHost host, moonlight::Identity identity,
                     repository::MoonlightHostRepository* repo, QObject* parent = nullptr);
    ~MoonlightSession() override;

    const models::MoonlightHost& host() const { return host_; }
    moonlight::SessionPhase phase() const { return state_.phase; }
    moonlight::SessionFailure failure() const { return state_.failure; }
    // The host's own words for the last refusal (`status_message`), empty when
    // the failure did not come from the host's body.
    const QString& failureMessage() const { return failureMessage_; }
    // Whether the last refusal said the running session can be joined instead.
    bool resumeAvailable() const { return resumeAvailable_; }

    // The host presented a server certificate that is not the pinned one, so the
    // handshake was refused. Recorded because the refusal reaches every caller as
    // an ordinary transport error, and a host whose identity changed is a trust
    // state with its own answer rather than a network to go and check.
    bool serverCertMismatch() const { return serverCertMismatch_; }

    // The host this session drives is being forgotten. Drops the repository and
    // the pin verifier, so nothing still in flight can write the pairing back
    // after the caller has removed it: the verifier runs on a TLS handshake that
    // completes on a LATER turn of the event loop, and the teardown this call
    // precedes opens exactly one such handshake to send /cancel.
    void detachFromStore();

    // Run the five-phase PIN pairing. Emits pinReady with the client PIN to show
    // (the reverse path is not used here; Moonlight pairing shows the client's
    // own PIN and the operator types it — but Sunshine shows the PIN on the host
    // and the user types it here, so the 4-digit code we pass in is what the user
    // entered). Emits pairingFinished(ok).
    void pair(const QString& pin);

    // The five /pair phases. Each request method starts a phase and each on* method consumes its
    // reply and starts the next, so the chain reads down the file instead of nesting.
    struct PairingRun;
    bool pairAbandoned(const PairingRun& run, const char* phase) const;
    void pairFailed(const char* phase, const MoonlightXmlResponse& r);
    void pairPhase1(const PairingRun& run);
    void onPairPhase1(const PairingRun& run, const MoonlightXmlResponse& r);
    void pairPhase2(const PairingRun& run);
    void onPairPhase2(const PairingRun& run, const MoonlightXmlResponse& r);
    void pairPhase3(const PairingRun& run);
    void onPairPhase3(const PairingRun& run, const MoonlightXmlResponse& r);
    void pairPhase4(const PairingRun& run);
    void onPairPhase4(const PairingRun& run, const MoonlightXmlResponse& r);
    void pairPhase5(const PairingRun& run);
    // The host certificate phases 1 to 4 proved, as DER: what phase 5 trusts and a pairing pins.
    static QByteArray provenCertificateOf(const PairingRun& run);
    void onPairPhase5(const PairingRun& run, const MoonlightXmlResponse& r);

    // Abandon a pairing in flight. The five phases chain through callbacks and
    // phase 1 PARKS ON THE HOST until a human types the PIN, so there is nothing
    // here that can be aborted from this side within the user's patience. What
    // this does instead is make the chain inert: the next callback to land sees a
    // generation that has moved on and stops, without reporting a refusal the
    // host never made.
    void cancelPairing();

    // Forget the pin mismatch recorded above. The caller has decided to trust
    // what the host presents next, which is what pairing again means.
    void clearServerCertMismatch() { serverCertMismatch_ = false; }

    // Launch (or resume) an app and bring the control + media streams up.
    void launch(const QString& appId);
    void launchWithOptions(const QString& appId, const MoonlightStreamOptions& options);
    // Live mid-stream quality/HDR/refresh reconfigure via graceful /resume +
    // RTSP ANNOUNCE (keeps the game running on host and Play window mounted).
    void reconfigureStream(const QString& appId, const MoonlightStreamOptions& options);
    const QList<MoonlightApp>& cachedApps() const { return cachedApps_; }

    // Apollo OTP pairing (/pair?phrase=otppair&otp=<otp>&passphrase=<hash>).
    void pairWithOtp(const QString& otp, const QString& passphrase);

    // Fetches box-art image bytes for `appId` from /appasset.
    using ArtworkCallback = std::function<void(const QByteArray& imageBytes, bool ok)>;
    void fetchAppArtwork(const QString& appId, ArtworkCallback cb);

    // Returns the active media receiver's video sink when streaming media.
    source::screen::ScreenVideoSink* mediaVideoSink() noexcept;
    const screen::ViewerCounters* mediaCounters() const noexcept {
        return mediaReceiver_ != nullptr ? &mediaReceiver_->counters() : nullptr;
    }
    const moonlight::AnnounceConfig& activeAnnounce() const noexcept { return activeAnnounce_; }
    const std::string& activeVideoCodec() const noexcept { return activeVideoCodec_; }
    void setMediaSoundEnabled(bool on) noexcept;

    // Graceful teardown: TERMINATION + ENet disconnect + /cancel.
    void quit();

    // Local teardown for OS sleep (PBT_APMSUSPEND): cancels pairing/handshake,
    // disconnects ENet, and closes media sockets without sending GET /cancel.
    void prepareForSleep();

    // GET /cancel on its own, with no live session of ours to tear down. This is
    // the answer to a host that refused /launch because an app is already
    // running and offered no <resume>: nothing local is streaming, so quit() has
    // nothing to do, and the app on the host has to be stopped before the next
    // /launch can succeed.
    void cancelHostApp();

    // GET /applist (HTTPS, needs pairing) and emit appListReady.
    void refreshApps();

    // A /cancel has gone out and nothing has come back for it yet.
    bool cancelInFlight() const { return cancelsInFlight_ > 0; }

    // GET /serverinfo over PLAINTEXT and emit probeFinished. It answers TWO
    // questions and no others: is the host there, and is it still the host we
    // paired with. It cannot answer the third: a plaintext probe reports the host
    // free whatever it is running, because currentgame and state describe the
    // asking client's own session, and its PairStatus is 0 for every caller. The
    // pairing question is asked by a mutual-TLS call and by nothing else.
    void probe();

    // The host's own version as the last answered /serverinfo gave it ("7.1.431.-1"), for the
    // support report; empty before one answered. Its state and PairStatus are not kept: over
    // plaintext they describe an unpaired asker, not this client.
    QString serverAppVersion() const { return serverAppVersion_; }

    // Hot path: forward one controller's state. No-op unless streaming.
    void sendControllerState(const moonlight::ControllerState& state);

    // Announce a virtual pad (its emulated type + caps). The announcement is
    // REMEMBERED as well as sent: a pad can be bound before the stream is live,
    // and the host only materialises a controller it has heard arrive, so every
    // remembered pad is re-announced the moment the control stream comes up.
    void sendControllerArrival(std::uint8_t number, std::uint8_t type, std::uint8_t caps,
                               std::uint32_t supportedButtons);

    // Drop a pad from the remembered set, so a later reconnect does not announce
    // a controller nobody is bound to any more.
    void forgetControllerArrival(std::uint8_t number);

    // What the host has been told, or will be told when the stream comes up, about the pad under
    // `number`. Empty when no pad is announced there.
    std::optional<moonlight::AnnouncedPad> announcedPad(std::uint8_t number) const;

    // Announce the pad under `number` again as another pad. A host keeps a number it holds and
    // skips a second arrival for it, so on a live stream this unplugs the number and plugs the new
    // pad in; before one, only the remembered arrival changes.
    void sendControllerReplug(std::uint8_t number, std::uint8_t type, std::uint8_t caps,
                              std::uint32_t supportedButtons);

    // Forward a motion sample / battery report for a bound pad. No-ops unless
    // streaming, like sendControllerState.
    //
    // Motion is subscription-gated: nothing goes out until the host asks with a
    // MOTION_EVENT, and a sample arriving faster than the requested rate is
    // dropped rather than queued. Returns whether the sample went out, so a
    // caller can skip converting the other axis set when the host is not
    // listening.
    bool sendControllerMotion(std::uint8_t number, std::uint8_t motionType, float x, float y,
                              float z);
    void sendControllerBattery(std::uint8_t number, std::uint8_t batteryState,
                               std::uint8_t percentage);
    // One diffed touch event. Unlike motion this is never rate-gated: the events
    // are transitions, and dropping one strands a contact on the host.
    void sendControllerTouch(std::uint8_t number, const moonlight::TouchEvent& event);

    // Whether the host has asked for this pad's motion at all. The capability
    // pills read it, and forwardMotion skips the unit conversion when false.
    bool motionWanted(std::uint8_t number, std::uint8_t motionType) const {
        return motionGate_->wanted(number, motionType);
    }

    // Forget a pad's motion subscriptions when it unbinds. A returning pad waits
    // to be asked again rather than resuming a stream the host forgot.
    void forgetMotionSubscriptions(std::uint8_t number) { motionGate_->clear(number); }

    // Hot-path lock-free handles shared with MoonlightHotRoute / SlotRouter. Outlive this session
    // safely via shared_ptr so input threads never dereference MoonlightSession*.
    std::shared_ptr<MoonlightControlChannel> controlChannel() const { return control_; }
    std::shared_ptr<moonlight::MoonlightMotionGate> motionGate() const { return motionGate_; }
    std::shared_ptr<std::atomic<bool>> streamingFlag() const { return streaming_; }

    // Direct lock-free feedback sinks invoked straight on MoonlightRx (zero GUI-thread hop).
    // When installed, rumble, RGB LED, adaptive triggers, and player LEDs bypass
    // QMetaObject::invokeMethod and QByteArray allocations entirely.
    using DirectRumbleHandler =
        std::function<void(int controllerNumber, std::uint16_t strong, std::uint16_t weak)>;
    using DirectRgbLedHandler =
        std::function<void(int controllerNumber, std::uint8_t r, std::uint8_t g, std::uint8_t b)>;
    using DirectAdaptiveTriggersHandler =
        std::function<void(int controllerNumber, const std::array<std::uint8_t, 11>& left,
                           const std::array<std::uint8_t, 11>& right)>;
    using DirectPlayerLedsHandler = std::function<void(int controllerNumber, std::uint8_t ledMask)>;
    void setDirectRumbleHandler(DirectRumbleHandler h);
    void setDirectRgbLedHandler(DirectRgbLedHandler h);
    void setDirectAdaptiveTriggersHandler(DirectAdaptiveTriggersHandler h);
    void setDirectPlayerLedsHandler(DirectPlayerLedsHandler h);

  signals:
    void phaseChanged();
    void pairingFinished(bool ok);
    // `ok` is false when the host refused the list or could not be reached, which
    // an empty list on its own cannot say. `unauthorized` narrows that to the one
    // refusal that means something else: a host that does not know this client.
    void appListReady(const QStringList& appIds, const QStringList& appTitles, bool ok,
                      bool unauthorized);
    void appsDetailReady(const QList<dish::net::MoonlightApp>& apps, bool ok, bool unauthorized);
    // `answered` false means the probe did not reach the host at all. It carries
    // NO PairStatus, deliberately: the plaintext reply reports 0 to every caller
    // on a live Sunshine host, so a parameter holding it is a parameter somebody
    // gates the pairing question on, and that gate is the one that stops a paired
    // host ever looking paired.
    void probeFinished(bool answered, const QString& uniqueId);

    // The /cancel this session last sent has been answered, or given up on. A
    // forget waits for it before letting the session go: the client it goes out
    // on is a child of this object, and a request whose client dies is aborted.
    void cancelSettled();

    // Host -> client events, forwarded for AppModel to route to the local pad.
    // Already MIXED: the host's body-rumble and trigger-rumble streams both land
    // on the pad's two motors, because no pad this client can claim has trigger
    // motors (see MoonlightTriggerRumble.h). A listener actuates what it is
    // given and does no folding of its own.
    void rumbleReceived(int controllerNumber, int lowFreq, int highFreq);
    void rgbLedReceived(int controllerNumber, int r, int g, int b);
    void adaptiveTriggersReceived(int controllerNumber, const QByteArray& leftBlock,
                                  const QByteArray& rightBlock);
    void playerLedsReceived(int controllerNumber, int ledMask);
    void hdrModeChanged(bool enabled);
    void mediaReceiverChanged();
    void motionRequested(int controllerNumber, int rateHz, int motionType);
    void serverInfoUpdated(const dish::models::MoonlightHost& updatedHost);

  private:
    // Test-only seam. It feeds the reducer the world signals a live host would
    // raise (a control stream that connected, dropped, or was terminated), so the
    // effects that follow run for real against a non-routable address rather than
    // being asserted by reading the switch statement they come out of.
    friend class MoonlightSessionTestAccess;

    void dispatch(moonlight::SessionEvent event);
    void runEffects(const std::vector<moonlight::SessionEffect>& effects);
    void beginLaunch();
    void requestSession(const QString& path, const std::map<QString, QString>& query);
    void onLaunchReply(const MoonlightXmlResponse& r, bool resuming);
    void onSessionRefused(const MoonlightXmlResponse& r, bool resuming);
    void onSessionAccepted(const MoonlightXmlResponse& r);
    void requestResume();
    void beginRtspAndControl();
    void cancelInFlightHandshake();
    void startControlConnectAsync(std::uint64_t gen, const RtspHandshakeResult& handshake);
    void onRtspFinished(bool rtspOk, bool controlOk, const RtspHandshakeResult& rtsp);
    void wireControlHandlers();

    void sendPendingArrivals();
    // The first CONTROLLER_MULTI a pad sends, right behind its arrival: zeroed,
    // carrying the active mask, so a bound pad nobody has touched yet is a pad
    // the game can see rather than a name the host is still waiting to hear
    // from.
    void sendInitialState(std::uint8_t number);
    std::uint16_t presentMask() const;
    void closeMediaSockets();
    // The media ports were just named by SETUP. Kept, and pinged from this
    // moment on: the host counts its initial-ping deadline from its own session
    // start, so waiting for the ENet handshake to finish first is already late.
    void onRtspNamedPorts(const RtspHandshakeResult& rtsp);
    void startPinging();
    bool streaming() const;
    void syncStreamingFlag();
    // One tick of the RTP client pings on the negotiated video/audio UDP ports.
    // The host gates media startup on them; their incoming payloads are read and
    // discarded (we never decode media). The control stream's PERIODIC_PING is
    // the control channel's own, on its receive thread.
    void onPingTick();

    // The parsed /launch rikey material.
    std::array<std::uint8_t, 16> rikey_{};
    std::uint32_t rikeyId_ = 0;

    models::MoonlightHost host_;
    moonlight::Identity identity_;
    // Per-install, from the repository; the fallback constant only for a
    // session built with no store, which only tests do.
    QString uniqueId_;
    QString serverAppVersion_;
    repository::MoonlightHostRepository* repo_;

    MoonlightHttpClient* http_;
    std::shared_ptr<MoonlightControlChannel> control_ = std::make_shared<MoonlightControlChannel>();
    QPointer<MoonlightRtspExchange> rtspExchange_;
    std::uint64_t handshakeGeneration_ = 0;
    std::shared_ptr<std::atomic<bool>> activeControlCancel_ =
        std::make_shared<std::atomic<bool>>(false);

    // Written from the ENet receive thread, read from input threads; lock-free atomics.
    std::shared_ptr<moonlight::MoonlightMotionGate> motionGate_ =
        std::make_shared<moonlight::MoonlightMotionGate>();
    std::shared_ptr<std::atomic<bool>> streaming_ = std::make_shared<std::atomic<bool>>(false);

    // Ref-counted bridge shared between MoonlightSession, MoonlightControlChannel's receive
    // callbacks, and any in-flight async ENet connect task so ~MoonlightSession() can return in
    // 0 ms without blocking the GUI thread or exposing raw `this` to background threads (WIN-26).
    struct DirectHandlers {
        DirectRumbleHandler rumble;
        DirectRgbLedHandler rgbLed;
        DirectAdaptiveTriggersHandler adaptiveTriggers;
        DirectPlayerLedsHandler playerLeds;
    };
    struct CallbackBridge {
        thread::TrackedMutex gateMtx{"moonlight.callbackGate"};
        MoonlightSession* session = nullptr;
        thread::TrackedMutex hdrMtx{"moonlight.hdrMedia"};
        MoonlightMediaReceiver* mediaReceiver = nullptr;
        // Serializes overlapping background ENet connect() calls on control_ (never locked on GUI).
        thread::TrackedMutex connectSerialMtx{"moonlight.controlConnect"};
        std::shared_ptr<moonlight::MoonlightMotionGate> motionGate;
        // Per controller number, the live mix of the host's two rumble streams. Only touched on
        // the ENet receive thread (both handlers run there), so no lock and no heap alloc.
        std::array<moonlight::RumbleMix, moonlight::kMaxPads> rumbleMix{};
        thread::TrackedMutex directHandlersMtx{"moonlight.directHandlers"};
        DirectHandlers directHandlersDraft;
        thread::LatestValue<const DirectHandlers> directHandlersBox;
        std::unique_ptr<const DirectHandlers> activeDirectHandlers;

        const DirectHandlers* currentDirectHandlers() noexcept {
            if (auto next = directHandlersBox.take()) { activeDirectHandlers = std::move(next); }
            return activeDirectHandlers.get();
        }
        moonlight::BodyRumble
        updateRumbleMix(int controllerNumber,
                        const std::function<moonlight::RumbleMix(moonlight::RumbleMix)>& apply) {
            if (controllerNumber < 0 ||
                static_cast<std::size_t>(controllerNumber) >= rumbleMix.size()) {
                return moonlight::mixRumble(apply(moonlight::RumbleMix{}));
            }
            auto& mix = rumbleMix[static_cast<std::size_t>(controllerNumber)];
            mix = apply(mix);
            return moonlight::mixRumble(mix);
        }
        template <typename Fn>
        static void invokeOnSession(const std::shared_ptr<CallbackBridge>& bridge, Fn&& fn) {
            const std::lock_guard<thread::TrackedMutex> lock(bridge->gateMtx);
            if (bridge->session == nullptr) { return; }
            QMetaObject::invokeMethod(
                bridge->session,
                [bridge, call = std::forward<Fn>(fn)]() mutable {
                    MoonlightSession* live = nullptr;
                    {
                        const std::lock_guard<thread::TrackedMutex> inner(bridge->gateMtx);
                        live = bridge->session;
                    }
                    if (live != nullptr) { call(*live); }
                },
                Qt::QueuedConnection);
        }
    };
    std::shared_ptr<CallbackBridge> bridge_ = std::make_shared<CallbackBridge>();

    moonlight::SessionState state_;
    QString pendingAppId_;
    QString rtspTarget_;
    QString failureMessage_;
    bool resumeAvailable_ = false;
    bool serverCertMismatch_ = false;
    // Bumped by cancelPairing. Every phase callback carries the value it started
    // with and returns quietly when it no longer matches.
    unsigned pairGeneration_ = 0;
    QTimer* pingTimer_ = nullptr;
    int cancelsInFlight_ = 0;

    // The pads announced so far, replayed whenever the control stream comes up.
    struct PadArrival {
        std::uint8_t type = 0;
        std::uint8_t capabilities = 0;
        std::uint32_t supportedButtons = 0;
    };
    std::map<std::uint8_t, PadArrival> arrivals_;

    // The negotiated media ports + the SETUP ping payloads, for native receiver.
    RtspHandshakeResult rtsp_;
    MoonlightStreamOptions streamOptions_{};
    moonlight::AnnounceConfig activeAnnounce_{};
    std::string activeVideoCodec_ = "h264";
    std::unique_ptr<MoonlightMediaReceiver> mediaReceiver_;
    QList<MoonlightApp> cachedApps_;
    QUdpSocket* videoPingSocket_ = nullptr;
    QUdpSocket* audioPingSocket_ = nullptr;
    std::uint32_t rtpPingSeq_ = 0;
};

} // namespace dish::net
