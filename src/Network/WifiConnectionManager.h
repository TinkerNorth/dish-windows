// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include "core/model/UserNotice.h"
#include "core/reducer/Reconcile.h"
#include "core/reducer/RestOutcome.h"
#include "core/reducer/ReversePairing.h"
#include "core/reducer/SatelliteLinkState.h"
#include "Network/ClientReaper.h"
#include "ConnectionStore.h"
#include "HTTPClient.h"
#include "Models/Models.h"
#include "PairingOutcome.h"
#include "WifiConnection.h"
#include "WifiManagerEffects.h"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

class QTimer;

namespace dish::net {

// quint8 rather than std::uint8_t on the enums here: lupdate before 6.9 loses this file's
// namespace after the "::" and re-files every tr() string in the class under a bare name.
enum class ConnectionEventKind : quint8 { PairingRequired, Error };

// Reverse (host-initiated) pairing: the dish shows a clientPin, the operator
// types it on the satellite, and the poll loop resolves. The terminal arms are
// sticky until the next request or cancel clears them. IdentityChanged and
// VersionMismatch end an attempt no new code can rescue, so each keeps its own
// arm rather than reading as the operator's decline.
enum class ReversePairingPhase : quint8 {
    Idle,
    AwaitingApproval,
    Approved,
    Declined,
    TimedOut,
    WindowClosed,
    RateLimited,
    IdentityChanged,
    VersionMismatch
};

struct ConnectionEvent {
    ConnectionEventKind kind;
    models::DiscoveredServer server; // only meaningful for PairingRequired
    models::UserNotice error;        // only meaningful for Error
};

// Only UserInitiated may toast on failure, or pair. The two background intents must
// fail silently, with the row chip's Connecting → Offline flip as the only cue.
enum class ConnectIntent : quint8 { UserInitiated, AutoReconnect, RetryAfterDeath };

// Owns the pool of live and remembered WiFi sessions and drives the REST control
// plane for each: session PUT on connect, per-controller PUT/DELETE for slot
// changes, the GET-then-rePUT reconcile, terminal-401 handling, close-notify
// teardown, and the reconnect backoff. UDP carries streams only.
class WifiConnectionManager : public QObject {
    Q_OBJECT
  public:
    explicit WifiConnectionManager(ConnectionStore* store, QObject* parent = nullptr);
    // Takes ownership of `http`. A test hands in an in-process REST API and its own effects, so
    // the manager runs on virtual time with no network.
    WifiConnectionManager(ConnectionStore* store, HTTPClient* http, WifiManagerEffects effects,
                          QObject* parent);
    ~WifiConnectionManager() override;

    bool isScanning() const { return scanning_; }
    QString deviceId() const { return deviceId_; }
    QString deviceName() const { return deviceName_; }
    void setDeviceName(const QString& name) {
        const QString trimmed = name.trimmed();
        if (!trimmed.isEmpty()) { deviceName_ = trimmed; }
    }
    QList<models::DiscoveredServer> discoveredServers() const { return discovered_; }
    const QHash<QString, WifiConnection*>& connections() const { return connections_; }
    WifiConnection* get(const QString& id) const { return connections_.value(id, nullptr); }

    // Main thread only.
    bool isPairingInFlight(const QString& id) const { return pairingInFlight_.contains(id); }

    void startDiscovery();
    void cancelDiscovery();

    // Resolves a server across live discovery, in-memory connections, remembered
    // hosts, and the last-seen cache so an already-open PairingDialog never
    // silently drops an action during transient discovery misses.
    std::optional<models::DiscoveredServer> resolveServerTarget(const QString& id) const;

    struct CustomSatelliteResult {
        bool ok = false;
        bool needsPairing = false;
        QString serverId;
        QString serverLabel;
        models::UserNotice error;
    };
    using CustomConnectCb = std::function<void(const CustomSatelliteResult&)>;
    // Parses `host[:port]`, resolves hostnames asynchronously off the GUI thread,
    // enforces private/CGNAT IPv4 validation post-resolution, and probes reachability
    // before keeping an unremembered entry or closing the caller's dialog.
    void connectCustomAddress(const QString& address, const QString& name, CustomConnectCb cb,
                              int udpPort = models::kDefaultUdpPort, int timeoutMs = 0);
    void cancelCustomConnect();

    struct EditAddressResult {
        bool ok = false;
        QString newId;
        QString errorToken;
    };
    // Updates the address / hostname / ports of a remembered satellite via
    // ConnectionStore::repointRememberedAddress, preserving TLS pin safety
    // and migrating legacy keys/ids when required.
    EditAddressResult editRememberedAddress(const QString& id, const QString& rawAddress,
                                            int udpPort = 0);

    void connectTo(const models::DiscoveredServer& server,
                   ConnectIntent intent = ConnectIntent::UserInitiated);
    // Reconnects a remembered satellite, asynchronously re-resolving its stored
    // hostname (if any) without overlapping lookups and falling back to last known IP.
    void reconnectRemembered(const models::RememberedWifi& row,
                             ConnectIntent intent = ConnectIntent::AutoReconnect);
    // Clears the session-scoped user-disconnect hold for `id` so silent wake polling
    // (ConnectIntent::AutoReconnect) can reach a previously-disconnected PC without
    // emitting UserInitiated error toasts while the PC is still booting (D-116).
    void clearUserDisconnectHold(const QString& id) { userDisconnected_.remove(id); }
    void pairWithPin(const models::DiscoveredServer& server, const QString& pin);

    // Posts a generated clientPin, then polls /api/pair/status until the operator
    // approves. On approval it adopts the key and opens the session exactly like
    // a forward pair. A second request while one is live cancels the first.
    // The decision core it leans on, reducer::nextReversePairingAction, is tested
    // on its own.
    void requestReversePairing(const models::DiscoveredServer& server);

    // Path B's steps: draw the PIN, arm the attempt, then classify whatever the POST comes back
    // with against the attempt that is still on screen.
    static QString drawReversePin(const QString& avoid = QString());
    void armReverseAttempt(const models::DiscoveredServer& server,
                           const QString& avoidPin = QString());
    bool reverseAttemptIsCurrent(const models::DiscoveredServer& server, const QString& pin) const;
    void startReversePoll();
    void applyReverseOutcome(const models::DiscoveredServer& server, int offered,
                             const models::PairResponse& pair, bool pinMismatch);
    // `sentOn` is the connection the POST went out on.
    void onReversePairReply(const QString& id, const QPointer<WifiConnection>& sentOn,
                            const models::DiscoveredServer& server, const QString& pin, int offered,
                            const models::PairResponse& pair, bool pinMismatch);
    void cancelReversePairing();
    // Abandons an uncompleted pairing attempt for `id`: stops any matching reverse
    // pairing poll and drops a transient unremembered connection created solely for
    // a custom probe, without touching remembered or discovered hosts.
    void abandonPairing(const QString& id);

    ReversePairingPhase reversePairingPhase() const { return reversePhase_; }
    QString reversePairingPin() const { return reversePin_; }
    QString reversePairingServerName() const { return reverseServerName_; }
    QString reversePairingServerId() const;
    int reversePairingRemainingSec() const;
    int reversePairingRetryAfterSec() const { return reverseRetryAfterSec_; }
    // Whether this device holds the satellite's key, and whether it was refused.
    reducer::SatelliteTrust trust(const QString& id) const;

    // The user's Disconnect: the session closes, and no background intent reconnects this
    // satellite until the user connects it again (or forgets it). Session-scoped, not persisted.
    void disconnect(const QString& id);
    void forget(const QString& id);
    void autoReconnectAll();
    // Suspend/resume. Tearing down first matters: a session the machine slept
    // through comes back Faltering, which slips past both autoReconnectAll's
    // "not Live" guard and the heartbeat-death reconnect, so nothing would ever
    // reopen it. Closing every session on the way down and reopening from the
    // remembered list on the way back is the only path that always converges.
    void prepareForSleep();
    void resumeFromSleep();
    // Whether a satellite is still being told that its session is over. goodbyesSaid: none is.
    bool isSayingGoodbye() const { return goodbyesOut_ > 0; }
    // Ends every session on this side only, joining its heartbeat and receive threads, and tells
    // no one. An owner's teardown calls it before anything a session's handlers reach goes.
    void stopEverySession();

    QList<models::RememberedWifi> remembered() const { return store_->remembered(); }
    // Auto-learned primary LAN NIC MAC address for Wake-on-LAN (WIN-25, D-101).
    QString macAddressFor(const QString& id) const;
    void rememberMacAddress(const QString& id, const QString& macAddress);

    // The support report's GET of one live session's own snapshot, through the same pin gate and
    // proof as every session route, within `timeoutMs`. False, and no request, when the link is not
    // live or holds no key: the caller then has nothing to wait for.
    bool fetchConnectionDiagnostics(const QString& id, int timeoutMs, HTTPClient::RawCb cb);

    // ── Protocol 6: Screen, sound, and apps REST routes ──────────────────────
    // All four require a live connection with credentials on file; return false
    // without issuing a request otherwise.
    bool fetchScreenState(const QString& id, const QString& acceptLanguage,
                          HTTPClient::ScreenStateCb cb);
    bool postScreenAction(const QString& id, const QString& acceptLanguage,
                          const models::ScreenPostDto& write, HTTPClient::ScreenStateCb cb);
    bool closeScreenApp(const QString& id, const QString& appId, const QString& acceptLanguage,
                        HTTPClient::ScreenStateCb cb, bool force = false);
    bool fetchScreenTargets(const QString& id, HTTPClient::ScreenTargetsCb cb);
    bool fetchScreenLibrary(const QString& id, const QString& acceptLanguage,
                            const QString& ifNoneMatch, HTTPClient::ScreenLibraryCb cb);
    bool fetchScreenAppArt(const QString& id, const QString& appId, const QString& variant,
                           const QString& ifNoneMatch, HTTPClient::ArtReplyCb cb);
    bool fetchScreenAppArtWithMeta(const QString& id, const QString& appId, const QString& variant,
                                   const QString& ifNoneMatch, HTTPClient::ArtMetaReplyCb cb);
    bool requestHostSleep(const QString& id, HTTPClient::AckCb cb);
    // ── Protocol 8: Multi-Stream, Displays, Roster & TV Overlay routes ───────
    bool fetchScreenDisplays(const QString& id, HTTPClient::ScreenDisplaysCb cb);
    bool fetchScreenStreams(const QString& id, HTTPClient::ScreenStreamsCb cb);
    bool createScreenStream(const QString& id, const QString& acceptLanguage,
                            const models::ScreenStreamCreateDto& create,
                            HTTPClient::ScreenStreamCb cb);
    bool patchScreenStream(const QString& id, const QString& streamId,
                           const QString& acceptLanguage, const models::ScreenStreamPatchDto& patch,
                           HTTPClient::ScreenStreamCb cb);
    bool deleteScreenStream(const QString& id, const QString& streamId,
                            const QString& acceptLanguage, HTTPClient::ScreenStateCb cb,
                            bool stopApp = false);
    bool setScreenStreamInputPolicy(const QString& id, const QString& streamId,
                                    const QString& inputPolicy, const QString& acceptLanguage,
                                    HTTPClient::ScreenStateCb cb);
    bool setScreenRosterPanicMute(const QString& id, bool paused, const QString& acceptLanguage,
                                  HTTPClient::ScreenStateCb cb);
    bool postScreenOverlay(const QString& id, const models::ScreenOverlayPostDto& overlay,
                           HTTPClient::AckCb cb);

  signals:
    void goodbyesSaid();
    void poolChanged();
    // Kept separate from poolChanged so the hub and AppModel rebuild cascade never
    // runs for a cosmetic 1 Hz figure.
    void poolTelemetryChanged();
    void discoveredChanged();
    void scanningChanged();
    void pairingInFlightChanged();
    void reversePairingChanged();
    // A connection's host grant for controller audio moved: a probe said something new, or its
    // session ended and reset it. The descriptor's audio caps are folded from the grant, so
    // AppModel re-folds the slots bound there. Relayed per connection, as changed() is to
    // poolChanged().
    void hostControllerAudioChanged(const QString& id);
    void screenGrantChanged(const QString& id);
    void screenStateEpochChanged(const QString& id, std::uint32_t epoch);
    // Not named `event`, which would shadow QObject::event.
    void connectionEvent(const dish::net::ConnectionEvent& evt);
    // Lets the hub roll a binding back when the server rejects a descriptor.
    void slotRegistrationFailed(const QString& slotId);
    // Raised on authenticated CLOSE_REASON_KICKED (DESK-EDGE-07, PAD-3):
    // pairing keys are preserved, local slot bindings for `connectionId` are
    // cleared, and no automatic reconnect loop is scheduled.
    void sessionKicked(const QString& connectionId, const QString& serverName);
    // A rejected FORWARD pair, with `reasonToken` one of "wrongPin" |
    // "versionMismatch" | "unreachable" | "pending". Separate from the toast so
    // the pairing sheet can stay open and mark the field inline. Deliberately not
    // raised from pairAndConnect: a connect must never pop an error into a sheet
    // the user did not open.
    void pairingFailed(const QString& connectionId, const QString& reasonToken);

  private:
    bool refusesHost(const models::DiscoveredServer& server, ConnectIntent intent);
    bool isHeld(const QString& id, ConnectIntent intent);
    // Whether a key is on file for a satellite at `host`: what a pin there stands in front of.
    // Checks both live connections and persisted remembered rows so an un-instantiated
    // remembered satellite's pin cannot be overwritten on a cold start.
    bool pinGuardsAPairingAt(const QString& host) const;
    bool otherHostUsesIp(const QString& ip, const QString& excludeId) const;
    bool hasConflictingPinForRememberedRow(const QString& id, const QString& targetIp) const;
    // Closes the local side and releases the session, without the user's hold.
    void closeSession(const QString& id);
    void onVersionRejected(WifiConnection* conn, const models::DiscoveredServer& server,
                           ConnectIntent intent, int offered, const models::SessionResponse& resp);
    // True when a 409's range is strictly lower than `offered` (the version THIS request sent)
    // and the caller may send again; false when the attempt is over and a user's attempt has
    // been told which end must update.
    bool lowerOfferOrFail(WifiConnection* conn, ConnectIntent intent, int offered, int supported,
                          int supportedMin);
    void onDiscoveryFinished(const QList<models::DiscoveredServer>& found);
    WifiConnection* ensureConnection(const models::DiscoveredServer& server);
    void wireSlotSync(WifiConnection* conn);
    void pairAndConnect(WifiConnection* conn, const models::DiscoveredServer& server);
    // The PIN and approval POSTs, at the connection's current offer.
    void sendPinPair(WifiConnection* conn, const models::DiscoveredServer& server,
                     const QString& pin);
    void sendReversePair(WifiConnection* conn, const models::DiscoveredServer& server,
                         const QString& pin);
    // The forward pairs' replies: a connect's PIN-less one, and the operator's PIN from the sheet.
    // `sentOn` is the connection the request went out on.
    void onConnectPairReply(const QString& id, const QPointer<WifiConnection>& sentOn,
                            const models::DiscoveredServer& server, int offered,
                            const PairingOutcome::Arm& outcome);
    void onPinPairReply(const QString& id, const QPointer<WifiConnection>& sentOn,
                        const models::DiscoveredServer& server, const QString& pin, int offered,
                        const PairingOutcome::Arm& outcome);
    // What a reply for `id` may act on: the connection its request went out on, while that is still
    // the one filed under the id. A Forget in between leaves none, and a Forget and a fresh pair
    // leave a newer one, which an older reply must not reach. Null for either.
    WifiConnection* replyTarget(const QString& id, const QPointer<WifiConnection>& sentOn) const;
    // A pairing reply ends its own request, unless a Forget and a fresh pair have since filed a
    // newer connection under the id, whose own request the flag now stands for.
    void endPairingRequest(const QString& id, const QPointer<WifiConnection>& sentOn);
    void adoptReverseGrant(const models::DiscoveredServer& server, const QString& sharedKeyHex);

    // nullopt when the stored key is absent or undecodable, both of which mean
    // re-pair.
    struct Credentials {
        std::array<std::uint8_t, 32> pairingKey{};
        QString proof;
    };
    std::optional<Credentials> credentialsFor(const QString& id) const;

    // A remembered connection can reconnect on the same QObject, and an
    // in-place renewal can reuse both its client and its server-assigned id.
    struct SessionRequest {
        explicit SessionRequest(WifiConnection* conn)
            : id(conn->id()), connection(conn), session(conn->sessionRevision()),
              bindings(conn->slotRevision()) {}
        QString id;
        QPointer<WifiConnection> connection;
        std::uint64_t session;
        std::uint64_t bindings;
    };
    WifiConnection* sessionTarget(const SessionRequest& request) const;

    // One PUT /api/connections carrying identity, the key proof and the FULL
    // topology, which is what drives the session live.
    void openSession(WifiConnection* conn, const models::DiscoveredServer& server,
                     ConnectIntent intent);
    // What a granted PUT carries to key the session with: the token the satellite assigned, and
    // the per-session key derived from it, the salt and the pairing key. The pairing key itself
    // never reaches the UDP path; only this derived key does. Null when the token or the salt is
    // missing or malformed. The connect and the rekey read it the same way.
    struct SessionMaterial {
        std::array<std::uint8_t, 4> token{};
        std::array<std::uint8_t, 32> sessionKey{};
    };
    static std::optional<SessionMaterial>
    sessionMaterialFrom(const models::SessionResponse& resp,
                        const std::array<std::uint8_t, 32>& pairingKey);
    // The connect PUT's reply, in steps: a refusal settles itself, a grant this end cannot carry is
    // handed back, and a usable one starts the session and then converges the slot changes that
    // raced the round trip. `sent` is what the PUT was sent with.
    bool shouldRequestScreen(const WifiConnection* conn, int offered) const;
    void applyScreenGrant(WifiConnection* conn, bool asked, const models::HostFeatureGrant& grant,
                          bool grantPresent);
    void recordScreenStateSuccess(const QString& id, const models::ScreenStateDto& state);
    void onSessionReply(const SessionRequest& request, const models::DiscoveredServer& server,
                        ConnectIntent intent, int offered, bool requestedScreen,
                        const Credentials& sent,
                        const std::vector<reducer::DesiredSlot>& sentDescriptors,
                        const models::SessionResponse& resp, bool pinMismatch);
    // The attempt a PUT answers already ended here, by a user's Disconnect or a sleep. A session
    // the satellite granted meanwhile is handed straight back rather than left holding a slot until
    // its own timeout; any other answer has nobody left to tell.
    void handBackLateGrant(const models::DiscoveredServer& server,
                           const models::SessionResponse& resp, const QString& proof);
    void onSessionRefused(WifiConnection* conn, const models::DiscoveredServer& server,
                          ConnectIntent intent, int offered, reducer::RestVerdict verdict,
                          const models::SessionResponse& resp);
    // `connectionId` rides beside `resp` because onSessionReply is where its presence is checked.
    void startSession(WifiConnection* conn, const models::DiscoveredServer& server,
                      const std::shared_ptr<SatelliteClient>& client, const QString& connectionId,
                      bool requestedScreen, const models::SessionResponse& resp,
                      const SessionMaterial& material);
    void applySessionControllers(WifiConnection* conn, const SessionRequest& request,
                                 const std::vector<reducer::DesiredSlot>& sent,
                                 const QList<models::ControllerApplyDto>& results);
    // GET-then-maybe-rePUT, fired when the enriched ack drifts.
    void reconcile(WifiConnection* conn, const models::DiscoveredServer& server);
    void onReconcileReply(const SessionRequest& request, const models::DiscoveredServer& server,
                          const models::SessionViewDto& view);
    // Re-PUT for a fresh token/salt/key on the SAME socket, so there is no state
    // blip visible to the UI.
    void rekey(WifiConnection* conn, const models::DiscoveredServer& server);

    // The satellite granted a session the link here cannot use (unusable material, or a socket
    // that will not open). It is handed back rather than left holding a slot until the
    // satellite's own timeout, a user's connect is told, and nothing retries: the same grant
    // would fail the same way.
    void releaseUnusableGrant(WifiConnection* conn, const models::DiscoveredServer& server,
                              const QString& connectionId, const QString& proof,
                              ConnectIntent intent);
    // DELETE /api/connections/{id}, best-effort: the local side already treats it as gone.
    void releaseSession(const models::DiscoveredServer& server, const QString& connectionId,
                        const QString& proof);

    // The rekey PUT's reply, in three steps: is this still the session that asked, does the reply
    // carry material, and adopt it. Hands back any grant that lands after the session closed.
    void onRekeyReply(const SessionRequest& request, const models::DiscoveredServer& server,
                      bool requestedScreen,
                      const std::vector<reducer::DesiredSlot>& sentDescriptors,
                      const Credentials& sent, const models::SessionResponse& resp,
                      bool pinMismatch);
    void adoptRekey(WifiConnection* c, const std::shared_ptr<SatelliteClient>& client,
                    bool requestedScreen, const models::SessionResponse& resp,
                    const SessionMaterial& material);
    // Reads GET /api/server/capabilities for the host's controller-audio
    // verdict and folds it into the connection (reducer/HostAudioVerdict.h).
    // Fired after EVERY successful session PUT — connect, reconnect-after-death
    // and the proactive re-key alike — because the verdict is live host state
    // and a fresh session is exactly when it may have moved. Probing only from
    // a UI surface was dish-android's mistake: an auto-reconnected session then
    // streams with the verdict stuck at the conservative default until the user
    // happens to open that screen.
    void probeHostAudio(const QString& id, const models::DiscoveredServer& server);
    void onCapabilitiesReply(const SessionRequest& request, const models::CapabilitiesDto& caps);
    void syncSlot(const QString& id, const QString& slotId);
    void syncSlotsBatch(const QString& id);
    void onSlotReply(const SessionRequest& request, int ctrlIdx,
                     const models::ControllerPutResponse& resp);
    void deleteSlot(const QString& id, int ctrlIdx);
    void onDeleteReply(const SessionRequest& request, const models::ControllerPutResponse& resp);
    void handleServerClose(WifiConnection* conn, const models::DiscoveredServer& server,
                           std::uint8_t reason);
    // Never runs for UserInitiated; a user tap resets the curve.
    void scheduleRetry(const models::DiscoveredServer& server, ConnectIntent intent,
                       reducer::TransportFailure failure = reducer::TransportFailure::None);
    void logRetryCause(const QString& id, reducer::TransportFailure failure, int attempt,
                       std::int64_t delayMs);
    void resetRetry(const QString& id);
    void onRetryDue(const QString& id, const models::DiscoveredServer& server);
    QObject* retryScopeFor(const QString& id);
    void cancelPendingRetries(const QString& id);

    void emitErrorIfUserInitiated(ConnectIntent intent, const models::UserNotice& error,
                                  const QString& serverId = QString());
    bool isRemembered(const QString& id) const;
    void probeCustomResolvedSatellite(std::uint64_t gen, const QString& resolvedIp,
                                      const QString& displayHost, int port, int udpPort,
                                      const QString& trimmedName, CustomConnectCb cb,
                                      int timeoutMs = 0);
    int customProbeTimeoutMsFor(const QString& id) const;
    bool settleCustomSuccess(const QString& id, bool needsPairing);
    bool consumeCustomError(const QString& id, const models::UserNotice& error);
    void dropTemporaryCustomConnection(const QString& id);
    void retireReplacedConnectionId(const QString& id);
    void stopReversePairingState();

    // One pairStatus round-trip, fed with the elapsed clock through
    // reducer::nextReversePairingAction to decide re-arm / open / abort.
    void pollReverseStatus();

    // One approval poll, in order: what the reply says, and what that answer means.
    static reducer::ApprovalReply approvalReplyOf(const models::PairResponse& status);
    void onReverseStatusReply(const models::PairResponse& status, bool pinMismatch,
                              const models::DiscoveredServer& server);
    void applyReverseAction(reducer::ReversePairingAction action,
                            const models::PairResponse& status,
                            const models::DiscoveredServer& server);
    void setReversePhase(ReversePairingPhase phase);
    void finishReverse(ReversePairingPhase terminal);

    // Drops the key, parks Stale and stops retrying. Centralised so every REST
    // path treats a terminal auth failure identically.
    void onTerminalAuthFailure(WifiConnection* conn, const QString& id, ConnectIntent intent);

    ConnectionStore* store_;
    HTTPClient* http_;
    WifiManagerEffects effects_;
    ClientReaper reaper_;
    QString deviceId_;
    QString deviceName_;

    // A reply looks its connection up here by id and acts on it only if it is still the object the
    // request went out on: forget() hands a connection to deleteLater, so a pointer held across a
    // round trip can dangle, and a Forget followed by a fresh pair files a new object under the
    // same id, which a reply from before the Forget must not reach.
    QHash<QString, WifiConnection*> connections_;
    QList<models::DiscoveredServer> discovered_;
    std::unordered_map<std::string, int> discoveredMisses_;
    QHash<QString, models::DiscoveredServer> lastSeenDiscovered_;
    bool scanning_ = false;
    std::shared_ptr<std::atomic<bool>> activeScanCancel_;
    std::uint64_t scanGeneration_ = 0;

    struct PendingCustomProbe {
        std::uint64_t generation = 0;
        models::DiscoveredServer server;
        bool wasAlreadyKnown = false;
        CustomConnectCb callback;
        int timeoutMs = 0;
    };
    std::optional<PendingCustomProbe> pendingCustomProbe_;
    std::uint64_t customProbeGen_ = 0;
    // Unremembered transient connections created solely for a custom probe that
    // reached PairingRequired; cleaned up if pairing is cancelled/abandoned.
    QSet<QString> transientCustomPairingIds_;
    struct PendingReconnectResolve {
        std::uint64_t token = 0;
        ConnectIntent intent = ConnectIntent::AutoReconnect;
    };
    // Single-flight guard for async hostname re-resolution on reconnect/retry.
    QHash<QString, PendingReconnectResolve> reconnectResolves_;
    std::uint64_t reconnectResolveSeq_ = 0;
    QSet<QString> pairingInFlight_;
    // Drives the backoff. Reset on a successful session or any user action.
    QHash<QString, int> retryAttempts_;
    // The cause last logged for each satellite's backoff, reset with it.
    QHash<QString, reducer::TransportFailure> lastFailure_;
    // Per satellite, the context every pending silent retry is armed under. Children of this
    // manager; a user's disconnect deletes one to cancel its retries.
    QHash<QString, QObject*> retryScopes_;
    // Satellites the user disconnected, which only a user connect or a forget releases.
    QSet<QString> userDisconnected_;
    bool asleep_ = false;
    int goodbyesOut_ = 0;
    // Single-flight guard: the ack ticks every second but the GET can take longer.
    QSet<QString> reconcileInFlight_;

    ReversePairingPhase reversePhase_ = ReversePairingPhase::Idle;
    QString reversePin_;
    QString reverseServerName_;
    models::DiscoveredServer reverseServer_;
    QTimer* reverseTimer_ = nullptr;
    std::int64_t reverseElapsedMs_ = 0;
    std::int64_t reverseDeadlineMs_ = 0;
    int reverseRetryAfterSec_ = 0;
    // Disambiguates a "none" reply: after a pending, it means the operator's deny
    // erased the row and is terminal; before one, it is just the POST-to-first-poll
    // race and is tolerated. Reset per attempt.
    bool reverseSawPending_ = false;
    bool reversePollInFlight_ = false;
};

} // namespace dish::net
