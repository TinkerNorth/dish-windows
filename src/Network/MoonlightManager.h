// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The Moonlight (GameStream) subsystem's command surface, the sibling of
// WifiConnectionManager on the Satellite path. It owns the persistent identity,
// the remembered + discovered host list, and the live MoonlightSession per host,
// and it exposes the user commands (discover, add manual host, pair, connect,
// disconnect, forget). It also owns the per-slot input routing into a live
// session, which is a PARALLEL seam to the Satellite path's routing tables in
// AppModel rather than a change to them, so that path is never perturbed.

#pragma once

#include "Models/MoonlightHost.h"
#include "Network/MoonlightHttpClient.h"
#include "core/model/UserNotice.h"
#include "core/moonlight/MoonlightControl.h"
#include "core/moonlight/MoonlightIdentity.h"
#include "core/moonlight/MoonlightPadSlots.h"
#include "core/moonlight/MoonlightSessionMachine.h"
#include "core/moonlight/MoonlightSessionUi.h"
#include "core/moonlight/MoonlightTelemetry.h"
#include "core/moonlight/MoonlightTouchDiffer.h"
#include "core/thread/GraceEpoch.h"
#include "source/net/HostLookup.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

class QSettings;

namespace dish::repository {
class InstallIdentity;
class MoonlightHostRepository;
} // namespace dish::repository

namespace dish::source::screen {
class ScreenVideoSink;
}

namespace dish::net {

class MoonlightControlChannel;
class MoonlightSession;
struct MoonlightStreamOptions;

// Lock-free per-pad hot route shared between MoonlightManager (GUI mutations) and SlotRouter
// (SdlInput / UsbReader hot reads). Holds shared_ptrs to the control channel, motion gate, and
// streaming flag so hot threads never dereference MoonlightSession* and take zero locks or heap
// allocations.
struct MoonlightHotRoute {
    std::shared_ptr<MoonlightControlChannel> control;
    std::shared_ptr<moonlight::MoonlightMotionGate> motionGate;
    std::shared_ptr<std::atomic<bool>> streaming;
    std::uint8_t controllerNumber = 0;

    std::atomic<std::uint16_t> activeGamepadMask{0};
    std::atomic<bool> userMotionOn{true};
    std::atomic<bool> touchReaches{true};
    std::atomic<bool> active{true};
    std::atomic<std::uint64_t> touchResetEpoch{0};

    // Single-writer hot-thread state (owned by the slot's single SdlInput or UsbReader thread).
    std::uint64_t seenTouchResetEpoch = 0;
    moonlight::MoonlightTouchDiffer touchDiffer;
    bool clickHeld = false;
    moonlight::ControllerState lastFrame;

    void forwardReport(std::uint16_t buttons, std::uint8_t lt, std::uint8_t rt, std::int16_t lx,
                       std::int16_t ly, std::int16_t rx, std::int16_t ry) noexcept;
    void forwardMotion(std::int16_t gyroX, std::int16_t gyroY, std::int16_t gyroZ,
                       std::int16_t accelX, std::int16_t accelY, std::int16_t accelZ) noexcept;
    void forwardBattery(std::uint8_t level, std::uint8_t satelliteStatus) noexcept;
    void forwardTouch(bool finger0Active, std::uint8_t finger0Id, std::int16_t finger0X,
                      std::int16_t finger0Y, bool finger1Active, std::uint8_t finger1Id,
                      std::int16_t finger1X, std::int16_t finger1Y, bool buttonPressed) noexcept;
};

// The flat row the host-list UI renders: identity crossed with live phase, as
// tokens the QML localizes (never sentences), matching the Satellite path's
// render-key discipline.
struct MoonlightHostRow {
    QString id;
    QString name;
    QString ip;
    bool paired = false;
    bool discovered = false;
    bool probeAnswered = false;
    // "idle" | "pairing" | "paired" | "launching" | "connecting" | "streaming" |
    // "faltering" | "closed" | "failed".
    QString phaseToken;
    // The remembered app pick and emulated-device pick, so the row can render
    // both without a second lookup.
    QString appName;
    int deviceType = models::kMoonlightDeviceAuto;
    QString vendorToken;
    QString macAddress;
    int maxControllers = 4;
    bool supportsOtpPairing = false;
    bool viewOnlyPermission = false;

    bool operator==(const MoonlightHostRow& o) const {
        return id == o.id && name == o.name && ip == o.ip && paired == o.paired &&
               discovered == o.discovered && probeAnswered == o.probeAnswered &&
               phaseToken == o.phaseToken && appName == o.appName && deviceType == o.deviceType &&
               vendorToken == o.vendorToken && macAddress == o.macAddress &&
               maxControllers == o.maxControllers && supportsOtpPairing == o.supportsOtpPairing &&
               viewOnlyPermission == o.viewOnlyPermission;
    }
};

// The lowercase phase token for a session state, for the row above.
QString moonlightPhaseToken(moonlight::SessionPhase phase);

// A fresh four-digit pairing code. Here rather than in QML because a PIN is
// security-relevant and JavaScript's Math.random() is not a suitable source.
QString generateMoonlightPin();

// Pure merge of the remembered list with a discovery sweep and the live session
// phases into the flat row list. Remembered rows come first; a discovered host
// already remembered is folded (not duplicated). Exposed for unit testing.
QList<MoonlightHostRow> mergeMoonlightRows(const QList<models::MoonlightHost>& remembered,
                                           const QList<models::MoonlightHost>& discovered,
                                           const QHash<QString, QString>& phaseTokensById);

// What the discovered list becomes after a sweep. A sweep that found something
// replaces the previous one; a sweep that found NOTHING keeps it. An empty result
// is not evidence that every host went away: a blocked multicast, a Wi-Fi roam
// and a timeout all produce exactly the same empty list, and a host that vanishes
// from this list is a host no binding can name any more. Exposed for unit
// testing.
QList<models::MoonlightHost> mergeDiscoverySweep(const QList<models::MoonlightHost>& previous,
                                                 const QList<models::MoonlightHost>& found);

class MoonlightManager : public QObject {
    Q_OBJECT
  public:
    // One sweep of the LAN for hosts. Runs on a pool thread, blocks for its whole window and
    // returns early once `cancelled` is set.
    using ScanFn = std::function<QList<models::MoonlightHost>(const std::atomic<bool>* cancelled)>;
    // The running app's sweep: _nvstream._tcp and _punktfunk._udp over mDNS.
    static QList<models::MoonlightHost> scanLan(const std::atomic<bool>* cancelled);

    explicit MoonlightManager(std::shared_ptr<QSettings> settings = nullptr,
                              QObject* parent = nullptr);
    // A test hands in its own sweep, so a manager that scans asks nobody on the network.
    MoonlightManager(std::shared_ptr<QSettings> settings, ScanFn scan, QObject* parent = nullptr);
    MoonlightManager(std::shared_ptr<QSettings> settings, ScanFn scan,
                     std::shared_ptr<repository::InstallIdentity> identity,
                     QObject* parent = nullptr);
    ~MoonlightManager() override;

    // The merged host rows for the UI.
    QList<MoonlightHostRow> hostRows() const;

    bool isScanning() const { return scanning_; }
    bool hasActiveSession() const;

    // Kick a background _nvstream._tcp sweep; results merge into the host list.
    void startDiscovery();
    // Abort any in-flight discovery sweep promptly so pause/sleep/quit never waits
    // out the full mDNS receive timeout.
    void cancelDiscovery();

    // Close active sessions, cancel in-flight discovery/probes/edits, and clear
    // live routes before OS suspend while keeping standing bindings intact (WIN-36).
    void prepareForSleep();
    void resumeFromSleep();

    // One sweep's result, applied on the main thread. Its own method rather than
    // a lambda body inside startDiscovery so the merge rule can be exercised
    // through the manager and not only against the pure function.
    void applyDiscoverySweep(const QList<models::MoonlightHost>& found);

    // Record that this host proved it still trusts us. CONFIRMING TRUST IS A
    // PAIRING OUTCOME: it must leave the client exactly where a five-phase
    // pairing would, or a host the client has forgotten but the host still
    // trusts can never be written down again. Called on every mutual-TLS reply a
    // host answers, which is the only proof this client can actually obtain.
    void rememberProvenTrust(const QString& id);

    // Add a host the user typed by hand (discovery fallback). Supports host[:port].
    bool addManualHost(const QString& ip, const QString& name);

    struct EditAddressResult {
        bool ok = false;
        bool pending = false;
        QString newId;
        QString errorToken;
    };
    using EditAddressCb = std::function<void(const EditAddressResult&)>;
    // Updates the IP / HTTP port of a remembered Moonlight host, safely migrating
    // its pinned server certificate and standing bindings without overwriting a
    // conflicting pin or colliding with another remembered host. When `rawAddress`
    // is a hostname rather than an IP literal, resolves it off the GUI thread via
    // `lookUpHost_` and delivers the final result to `cb` (returning `pending=true`).
    EditAddressResult editHostAddress(const QString& id, const QString& rawAddress,
                                      EditAddressCb cb = nullptr);
    void cancelEditHostAddress();
    std::optional<models::MoonlightHost> rememberedHostInfo(const QString& id) const;

    struct CustomMoonlightResult {
        bool ok = false;
        bool needsPairing = false;
        QString hostId;
        QString hostLabel;
        models::UserNotice error;
    };
    using CustomProbeCb = std::function<void(const CustomMoonlightResult&)>;
    using PlainServerInfoProbeFn =
        std::function<void(const QString& ip, int httpPort, QObject* context,
                           std::function<void(const MoonlightXmlResponse&)> done)>;

    // Parses `host[:port]`, resolves hostnames asynchronously off the GUI thread,
    // probes HTTP /serverinfo BEFORE persisting to the repository within `timeoutMs`,
    // and reports reachability / pairing readiness to `cb`.
    void probeCustomHost(const QString& address, const QString& name, CustomProbeCb cb,
                         int timeoutMs = MoonlightHttpClient::kPlainDeadlineMs);
    void cancelCustomProbe();
    int lastCustomProbeTimeoutMs() const noexcept { return lastCustomProbeTimeoutMs_; }
    void setCustomProbeEffectsForTest(HostLookup lookup, PlainServerInfoProbeFn probeFn);

    // Run PIN pairing against the host; pairingFinished(id, ok) reports the end.
    void pairHost(const QString& id, const QString& pin);
    // Run Apollo OTP pairing against the host.
    void pairHostWithOtp(const QString& id, const QString& otp, const QString& passphrase);

    // Abandon a pairing the user backed out of. Phase 1 parks on the host until a
    // human types the PIN, so without this a cancelled dialog leaves a request
    // running for up to the read timeout and the section stuck showing a PIN
    // nobody is going to type.
    void cancelPairing(const QString& id);

    // Launch (or resume) an app and bring the control stream up. Empty appId
    // launches the host's remembered pick, then the first app the host listed,
    // then the host's default.
    void connectHost(const QString& id, const QString& appId);
    // Launch (or resume) an app with explicit Play Window stream options
    // (`decodeMedia = true`, resolution/FPS/bitrate/codec/HDR/surround).
    void connectHostWithOptions(const QString& id, const QString& appId,
                                const MoonlightStreamOptions& options);
    // Live mid-stream quality/HDR/refresh reconfigure via /resume + RTSP ANNOUNCE.
    void reconfigureActiveMedia(const QString& id, const QString& appId,
                                const MoonlightStreamOptions& options);
    // Fetches box-art bytes for `appId` from a paired host's /appasset endpoint.
    void fetchAppArtwork(const QString& id, const QString& appId,
                         std::function<void(const QByteArray& imageBytes, bool ok)> cb);
    QList<MoonlightApp> cachedAppsForHost(const QString& id) const {
        return cachedAppsByHost_.value(id);
    }

    // Active media Play session accessors (used by ChromeBridge / Play window /
    // DesktopInputCapture when streaming video/audio from a Moonlight host).
    QString activeMediaHostId() const { return activeMediaHostId_; }
    MoonlightSession* activeMediaSession() const;
    source::screen::ScreenVideoSink* activeMediaVideoSink() const;
    std::shared_ptr<MoonlightControlChannel> activeMediaControlChannel() const;
    void setActiveMediaSoundEnabled(bool on);

    // GET /applist on a paired host; the reply arrives as appListReady.
    void refreshApps(const QString& id);

    // Persist the user's app pick for a host. The app belongs to the SESSION, so
    // it is set by whoever creates one and inherited by everything that joins.
    void setHostApp(const QString& id, const QString& appId, const QString& appName);
    void setHostDeviceType(const QString& id, int deviceType);

    // The app the host is running for us, named for the bindings that join it.
    QString runningAppName(const QString& id) const;

    // The host's own words for its last refusal, so a message we cannot phrase
    // better is quoted rather than paraphrased. Empty when the failure did not
    // come from the host's body.
    QString refusalMessage(const QString& id) const;

    // Re-verify remembered trust: a plaintext /serverinfo for reachability and the
    // host's uniqueid, then, for a host we hold a pairing with, the mutual-TLS
    // question that says whether it still stands. Never polled; run on entering a
    // screen and before a session starts. The answer lands on hostsChanged().
    void probeHost(const QString& id);

    void disconnectHost(const QString& id);

    // Stop whatever app the host is running: our own session with it, or the bare
    // /cancel for an app another device left running, which is the answer to a
    // host that refused /launch and offered no resumable session. Then asks the
    // host again, because the reply to /cancel proves nothing.
    void cancelHostApp(const QString& id);

    void forgetHost(const QString& id);

    std::optional<moonlight::SessionPhase> sessionPhase(const QString& id) const;
    // The host's version as its last answered /serverinfo gave it; empty before one answered.
    QString serverAppVersion(const QString& id) const;

    // ── Per-slot input routing ───────────────────────────────────────────────
    // A PARALLEL seam to the Satellite path's routing tables in AppModel, which
    // this never touches: a slot bound to a Moonlight host streams here, and the
    // Satellite tables keep answering for slots bound to a satellite.
    //
    // Main thread. Returns WHY it did not take, never void: a bind that quietly
    // returns is indistinguishable from a bind that worked, which is what "I
    // pressed bind and nothing happened" is made of.
    //
    // Allocates a controller number, sends CONTROLLER_ARRIVAL with
    // THIS BINDING's emulated-device pick and the pad's real capabilities, and
    // adds the pad to the active mask. `hasRumble` and friends are the pad's
    // detected hardware. A slot already riding this host keeps its number and is
    // replugged only where the host would build another pad for it.
    //
    // THE SESSION IS REFERENCE COUNTED PER HOST, never one per binding: a host
    // carries one session for up to four controllers, so the first pad on a host
    // starts (or rejoins) it and every later pad only announces itself on the
    // stream that is already up.
    moonlight::BindOutcome bindSlot(const QString& slotId, const QString& hostId,
                                    int controllerType, bool hasRumble, bool hasMotion,
                                    bool hasTouchpad, bool hasBattery, bool hasLightbar);

    // Main thread. Drops the pad's bit from the active mask and sends one final
    // CONTROLLER_MULTI naming it with the bit already cleared, which is the
    // protocol's unplug signal. The LAST pad off a host tears its session down,
    // so no app is left stranded on it.
    void unbindSlot(const QString& slotId);

    QString boundHostFor(const QString& slotId) const;

    // How many controllers this host currently carries, for the four-pad ceiling
    // and for the host row's "in use by" chip.
    int boundSlotCount(const QString& hostId) const;

    // ── Standing bindings ────────────────────────────────────────────────────
    // A binding outlives the session: it is an intent, and pairing is remembered
    // trust verified lazily, so nothing here is gated on the host answering.
    QList<models::MoonlightBinding> bindings() const;
    std::optional<models::MoonlightBinding> binding(const QString& slotId) const;
    void rememberBinding(const models::MoonlightBinding& binding);
    void forgetBinding(const QString& slotId);

    // Everything the session section renders from, for one host as seen by one
    // binding. Pure inputs; MoonlightSessionUi turns them into the one state that
    // renders. `slotId` may be empty: a binding that has not been applied yet is
    // not on the stream, which is what separates joining a session from riding
    // one.
    moonlight::SessionUiInputs sessionUiInputs(const QString& hostId, const QString& slotId) const;

    // The reverse of the routing table: which local slot a host's inbound
    // rumble / LED event (addressed by controller number) belongs to. Empty when
    // nothing matches, so a stale event is dropped rather than misrouted.
    QString slotForController(const QString& hostId, int controllerNumber) const;

    // Hot path, called from the SDL input thread. Returns immediately when no
    // slot is bound to a Moonlight host: the atomic guard means an install with
    // no Moonlight host pays one relaxed load per report and never takes a lock.
    void forwardReport(const std::string& slotId, std::uint16_t buttons, std::uint8_t lt,
                       std::uint8_t rt, std::int16_t lx, std::int16_t ly, std::int16_t rx,
                       std::int16_t ry);
    void forwardMotion(const std::string& slotId, std::int16_t gyroX, std::int16_t gyroY,
                       std::int16_t gyroZ, std::int16_t accelX, std::int16_t accelY,
                       std::int16_t accelZ);
    void forwardBattery(const std::string& slotId, std::uint8_t level,
                        std::uint8_t satelliteStatus);
    // The pad's full-state touch frame, in satellite wire units. Diffed into
    // CONTROLLER_TOUCH events here, because the host wants transitions and the
    // difference between the two shapes is this class's to own. The click has no
    // packet of its own: it is BTN_TOUCHPAD in the pad frame, so a click edge
    // replays the pad's last frame with the bit flipped, ahead of the fingers.
    void forwardTouch(const std::string& slotId, bool finger0Active, std::uint8_t finger0Id,
                      std::int16_t finger0X, std::int16_t finger0Y, bool finger1Active,
                      std::uint8_t finger1Id, std::int16_t finger1X, std::int16_t finger1Y,
                      bool buttonPressed);

    // True while at least one slot is bound to a Moonlight host.
    bool hasBoundSlots() const { return anyBound_.load(std::memory_order_relaxed); }

    // GUI thread: lock-free hot route handle for SlotRouter's RCU RouteTable.
    std::shared_ptr<MoonlightHotRoute> hotRouteFor(const QString& slotId) const;

    // GUI thread: snapshot of active (hostId, controllerNumber, slotId) bindings so SlotRouter can
    // route inbound Moonlight rumble/LED directly on MoonlightRx with zero GUI-thread hop.
    struct ActiveBinding {
        std::string hostId;
        int controllerNumber = 0;
        QString slotId;
        bool live = false;
    };
    std::vector<ActiveBinding> activeBindings() const;

    static constexpr std::size_t kMaxFeedbackParticipants = 32;
    using DirectRumbleHandler =
        std::function<void(std::size_t participant, const std::string& hostId, int controllerNumber,
                           std::uint16_t strong, std::uint16_t weak)>;
    using DirectRgbLedHandler =
        std::function<void(std::size_t participant, const std::string& hostId, int controllerNumber,
                           std::uint8_t r, std::uint8_t g, std::uint8_t b)>;
    using DirectAdaptiveTriggersHandler = std::function<void(
        std::size_t participant, const std::string& hostId, int controllerNumber,
        const std::array<std::uint8_t, 11>& left, const std::array<std::uint8_t, 11>& right)>;
    using DirectPlayerLedsHandler =
        std::function<void(std::size_t participant, const std::string& hostId, int controllerNumber,
                           std::uint8_t mask)>;
    // GUI thread: installs direct MoonlightRx feedback handlers (SlotRouter).
    void setDirectRumbleHandler(DirectRumbleHandler handler);
    void setDirectRgbLedHandler(DirectRgbLedHandler handler);
    void setDirectAdaptiveTriggersHandler(DirectAdaptiveTriggersHandler handler);
    void setDirectPlayerLedsHandler(DirectPlayerLedsHandler handler);

    // The pad's Motion switch: whether the user lets a slot's motion reach its host. Asked on the
    // main thread when the slot is bound and again by refreshMotionSwitches, and kept with the
    // slot's route, so the input thread never reads the store behind it. The arrival still
    // declares the pad's sensors, as dish-android's does: the switch stops the samples, and
    // turning it back on costs the pad no replug. With no switch set, motion goes out.
    using MotionSwitch = std::function<bool(const QString& slotId)>;
    void setMotionSwitch(MotionSwitch motionSwitch);
    // Main thread. Asks the switch again for every bound slot, after the user turned one.
    void refreshMotionSwitches();

    // A host's touchpad pick as the store holds it, empty for a host never picked for. Read on the
    // main thread when a slot binds, which Apply does after writing the pick, and kept with the
    // slot's route: forwardTouch sends a pad's touches only where the pick lets them reach the
    // host, and lifts the contact the host holds when they stop. With no pick to read, every host
    // reads as never picked for.
    using TouchpadPick = std::function<std::optional<std::string>(const QString& hostId)>;
    void setTouchpadPick(TouchpadPick touchpadPick);

  signals:
    void hostsChanged();
    void routesChanged();
    void scanningChanged();
    void pairingFinished(const QString& id, bool ok);
    void sessionPhaseChanged(const QString& id);
    // Parallel id/title lists from /applist for the host's app picker.
    void appListReady(const QString& id, const QStringList& appIds, const QStringList& appTitles);
    // Host -> client, forwarded for a future binding to route to a local pad.
    void rumbleReceived(const QString& id, int controllerNumber, int lowFreq, int highFreq);
    void rgbLedReceived(const QString& id, int controllerNumber, int r, int g, int b);
    void adaptiveTriggersReceived(const QString& id, int controllerNumber,
                                  const QByteArray& leftBlock, const QByteArray& rightBlock);
    void playerLedsReceived(const QString& id, int controllerNumber, int ledMask);
    void hdrModeChanged(const QString& id, bool enabled);
    void mediaSinkChanged();
    void editHostAddressCancelled();

  private:
    // forgetHost in order. Each step is what makes the next one safe, so they are named rather than
    // run as one block: see the comment on each.
    // What a fresh pairing has to undo first: an attempt parked on the host, and a pinned
    // certificate that belongs to a host this one has replaced. Answers whether the identity moved.
    bool clearForNewPairing(const QString& id, MoonlightSession* session);

    MoonlightSession* detachSessionFromStore(const QString& id);
    void releaseRoutesAt(const QString& id);
    void forgetLearnedState(const QString& id);
    void retireSession(MoonlightSession* session);

    // Ensures a session exists for `host`, wiring its signals through. Lazily
    // loads the client identity on first use (RSA keygen is not paid at startup).
    MoonlightSession* ensureSession(const models::MoonlightHost& host);

    // The session's six signals, each with a name. The record* pair hold their reference into
    // probes_ and emit nothing, so the emitting half cannot leave it dangling.
    // The client identity, loaded or created on first use; nullptr when neither worked.
    const moonlight::Identity* ensureIdentity();
    void wireSession(const QString& id, MoonlightSession* session);
    void installDirectHandlersOn(const QString& id, MoonlightSession* session);
    void onSessionPhaseChanged(const QString& id, MoonlightSession* session);
    void onSessionPairingFinished(const QString& id, bool ok);
    void recordAppListProbe(const QString& id, const QStringList& ids, bool ok, bool unauthorized);
    // The remembered pick is missing from a list the host answered with; such a pick is never
    // launched.
    bool pickRemoved(const models::MoonlightHost& host) const;
    // The app a session starts: the user's pick, or with none the first app the host listed, which
    // is what the binding flow promises. Empty when neither is known.
    QString appToLaunch(const models::MoonlightHost& host) const;
    // Starts appToLaunch, unless the host dropped the pick: then nothing starts until another is
    // picked.
    void launchPick(MoonlightSession* session, const models::MoonlightHost& host);
    void probeCustomResolvedHost(std::uint64_t gen, const QString& resolvedIp,
                                 const QString& displayHost, int httpPort, int httpsPort,
                                 const QString& trimmedName, CustomProbeCb cb, int timeoutMs);
    EditAddressResult applyEditedHostAddress(const QString& id, const QString& resolvedIp,
                                             int httpPort, bool explicitPort);
    void onSessionAppListReady(const QString& id, const QStringList& ids, const QStringList& titles,
                               bool ok, bool unauthorized);
    bool recordProbeIdentity(const QString& id, bool answered, const QString& uniqueId);
    void onSessionProbeFinished(const QString& id, bool answered, const QString& uniqueId);
    std::optional<models::MoonlightHost> hostById(const QString& id) const;
    // Only the PERSISTED list, which is what separates a host the user keeps from
    // one that happens to be answering an mDNS sweep right now.
    std::optional<models::MoonlightHost> rememberedHost(const QString& id) const;

    // THIS CLIENT'S HALF of a pairing: a remembered record that says paired, plus
    // the server certificate that half pins against. Both, because the TOFU pin
    // is written on the FIRST TLS handshake with a host, including one the host
    // then refuses, so a stored certificate on its own proves contact and not
    // trust. One function because the trust word, the session section and the
    // decision to re-verify all have to mean the same thing by it.
    bool holdsPairing(const QString& id) const;

    // Every slot currently routed at one host, snapshotted under routeMtx_ so
    // the caller can act on it without holding the lock.
    QStringList slotsRoutedTo(const QString& hostId) const;

    // bindSlot's second flow, for a slot that already rides the session it is bound to again.
    std::optional<std::uint8_t> numberOnSession(const QString& slotId,
                                                const MoonlightSession* session) const;
    void forgetTouchFrame(const QString& slotId);
    void forgetTouchFramesOn(const MoonlightSession* session);
    void reannounceInPlace(const QString& slotId, std::uint8_t number, MoonlightSession& session,
                           const moonlight::AnnouncedPad& wanted);

    // What the Motion switch answers for a slot: yes with no switch set.
    bool motionSwitchAllows(const QString& slotId) const;
    // Main thread. Keeps the switch's answer with the slot's route, where forwardMotion reads it.
    void readMotionSwitch(const QString& slotId);
    std::optional<std::string> touchpadPickFor(const QString& hostId) const;
    // Main thread. Keeps whether the slot's touches reach its host with its route.
    void keepTouchReach(const QString& slotId, bool touchReaches);

    // GUI-thread-only route bookkeeping; hot reads use publishedRoutes_ (or SlotRouter's table).
    struct Route {
        MoonlightSession* session = nullptr;
        std::uint8_t controllerNumber = 0;
        QString hostId;
        std::shared_ptr<MoonlightHotRoute> hot;
    };

    struct PublishedRouteEntry {
        std::string slotId;
        std::shared_ptr<MoonlightHotRoute> hot;
    };
    struct PublishedRoutes {
        std::vector<PublishedRouteEntry> entries;
    };

    void publishHotRoutes();
    void syncActiveMasksForHost(const QString& hostId);
    std::shared_ptr<MoonlightHotRoute> lookupHotRouteLockFree(const std::string& slotId) const;

    // Per host: what the last probe and the last /applist answered, so the
    // session section renders from what we asked rather than from a guess.
    struct HostProbe {
        bool inFlight = false;
        bool answered = false;
        bool timedOut = false;
        bool uniqueIdChanged = false;
        bool appsInFlight = false;
        bool appsFetched = false;
        bool appsFailed = false;
        bool unauthorized = false;
        // A mutual-TLS call the host actually answered, which is the ONLY thing
        // that can say this pairing still stands. The plaintext PairStatus is not
        // kept at all: a host with no client certificate in front of it reports 0
        // whoever is asking, so a field holding it is a field somebody will gate
        // on, and gating on it is what makes a paired host unable to look paired.
        bool mtlsVerified = false;
        // The plaintext half answered and the mutual-TLS question it asks next is
        // still out, so the probe has not answered whether the pairing stands.
        bool trustInFlight = false;
        int appCount = 0;
        // The ids of the last list the host answered with, in its order.
        QStringList appIds;
        bool pairingActive = false;
        bool pairingRefused = false;
    };

    std::unique_ptr<repository::MoonlightHostRepository> repo_;
    std::optional<moonlight::Identity> identity_;
    QList<models::MoonlightHost> discovered_;
    std::unordered_map<std::string, int> discoveredMisses_;
    // Held in memory because the slot list asks for them on every move, and the
    // store is the same shared QSettings the Satellite path writes through.
    QList<models::MoonlightBinding> bindings_;
    QHash<QString, MoonlightSession*> sessions_;
    QHash<QString, HostProbe> probes_;
    QHash<QString, QList<MoonlightApp>> cachedAppsByHost_;
    bool scanning_ = false;
    ScanFn scan_;
    std::shared_ptr<std::atomic<bool>> activeCancel_;
    std::uint64_t scanGeneration_ = 0;

    std::uint64_t customProbeGeneration_ = 0;
    int lastCustomProbeTimeoutMs_ = 0;
    std::uint64_t editAddressGeneration_ = 0;
    QString editAddressTargetId_;
    MoonlightHttpClient* customProbeHttp_ = nullptr;
    HostLookup lookUpHost_ = &net::lookUpHost;
    PlainServerInfoProbeFn customServerInfoProbe_;

    // GUI-thread-only authoritative map of active Moonlight routes. Hot threads never lock this;
    // SlotRouter reads InputRoute::moonlight directly and standalone callers read publishedTable_
    // inside routesGrace_.
    std::map<std::string, Route> routes_;
    std::unique_ptr<const PublishedRoutes> publishedOwned_;
    std::atomic<const PublishedRoutes*> publishedTable_{nullptr};
    mutable thread::GraceEpoch<64> routesGrace_;
    mutable std::atomic<std::uint64_t> readerParticipants_{0};
    // Per host: which controller numbers are in use and the active mask.
    QHash<QString, moonlight::PadSlots> padSlots_;
    std::atomic<bool> anyBound_{false};
    MotionSwitch motionSwitch_;
    TouchpadPick touchpadPick_;
    DirectRumbleHandler directRumbleHandler_;
    DirectRgbLedHandler directRgbLedHandler_;
    DirectAdaptiveTriggersHandler directAdaptiveTriggersHandler_;
    DirectPlayerLedsHandler directPlayerLedsHandler_;
    QHash<QString, std::size_t> feedbackParticipants_;
    QString activeMediaHostId_;
};

} // namespace dish::net
