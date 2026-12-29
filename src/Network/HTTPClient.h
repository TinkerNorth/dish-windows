// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include "Models/Models.h"
#include "core/reducer/RestOutcome.h"

#include <QByteArray>
#include <QObject>
#include <QString>

#include <functional>

namespace dish::http {
class HttpTransport;
struct HttpResult;
} // namespace dish::http

namespace dish::net {

// Async gateway to the satellite's REST API (HTTPS :9443). The caller computes
// the `hmacProof` argument via core/wire/SessionCrypto. Callbacks fire from the
// event loop of the thread the client lives on, which is the Qt main thread.
//
// The satellite's cert is self-signed, so there is no CA chain and peer
// verification stays VerifyNone; trust comes entirely from the TOFU pin verifier
// below. Without a verifier installed the connection is unauthenticated.
class HTTPClient : public QObject {
    Q_OBJECT
  public:
    explicit HTTPClient(QObject* parent = nullptr);
    // Takes ownership of `transport`: the seam a test answers the satellite's routes through.
    HTTPClient(http::HttpTransport* transport, QObject* parent);
    ~HTTPClient() override;

    // Returning false aborts the request. Pins on first contact and rejects a
    // later cert whose fingerprint differs. See source/http/SatelliteTlsVerifier.
    // `pinMismatch` is set only for that CHANGED-cert case, never for a missing
    // cert, so the caller can tell an identity change from a dead link.
    using PinVerifier =
        std::function<bool(const QString& host, const QByteArray& certDer, bool& pinMismatch)>;
    void setPinVerifier(PinVerifier verifier) { pinVerifier_ = std::move(verifier); }

    // The mismatch rides beside the DTO because an aborted handshake leaves no
    // body to carry it.
    using SessionCb = std::function<void(const models::SessionResponse&, bool pinMismatch)>;
    using ControllerCb = std::function<void(const models::ControllerPutResponse&)>;
    using ViewCb = std::function<void(const models::SessionViewDto&)>;
    using CapabilitiesCb = std::function<void(const models::CapabilitiesDto&)>;
    using CatalogCb = std::function<void(const models::CatalogDto&)>;
    using ScreenStateCb = std::function<void(const models::ScreenStateDto&)>;
    using ScreenDisplaysCb = std::function<void(const models::ScreenDisplaysDto&)>;
    using ScreenStreamCb = std::function<void(const models::ScreenStreamResponseDto&)>;
    using ScreenTargetsCb = std::function<void(const models::CastTargetsDto&)>;
    using ScreenLibraryCb = std::function<void(const models::ScreenLibraryDto&)>;
    using ScreenStreamsCb = std::function<void(const models::ScreenStreamsListDto&)>;
    using ArtReplyCb = std::function<void(int httpStatus, bool timedOut, const QByteArray& body,
                                          const QString& etag)>;
    using ArtMetaReplyCb = std::function<void(int httpStatus, bool timedOut, const QByteArray& body,
                                              const QString& etag, const QString& artVariant,
                                              const QString& artAspect)>;
    // For routes the caller does not decode; `reachable` distinguishes a real
    // 401 from a dead transport.
    using AckCb = std::function<void(int httpStatus, bool reachable, const QString& code)>;
    // A pairing reply, with the mismatch beside it for the same reason as SessionCb's.
    using PairCb = std::function<void(const models::PairResponse&, bool pinMismatch)>;
    // A body handed over undecoded: the status (0 when nothing answered), whether the request's
    // own deadline passed first, and the bytes.
    using RawCb = std::function<void(int httpStatus, bool timedOut, const QByteArray& body)>;

    // Declarative upsert: `controllers` must be the WHOLE desired set, not a
    // delta. `mouseControl` is always false today (no touchpad-mouse UI) but the
    // grant is still parsed back.
    //
    // `protocolVersion` is the version to OFFER. Normally proto::kProtocolVersion;
    // a satellite that answered 409 with a lower ceiling gets re-offered that
    // ceiling instead of the same rejected number (see ProtocolNegotiation.h).
    void putSession(const QString& ip, int port, const QString& deviceId, const QString& deviceName,
                    const QString& hmacProof,
                    const QList<models::ControllerDescriptor>& controllers, bool mouseControl,
                    int protocolVersion, SessionCb cb);
    void putSession(const QString& ip, int port, const QString& deviceId, const QString& deviceName,
                    const QString& hmacProof,
                    const QList<models::ControllerDescriptor>& controllers, bool mouseControl,
                    bool requestScreen, int protocolVersion, SessionCb cb);

    // GET /api/connections/{id} — the reconcile endpoint (applied state + epoch).
    void getSession(const QString& ip, int port, const QString& connectionId,
                    const QString& deviceId, const QString& hmacProof, ViewCb cb);

    // DELETE /api/connections/{id} — graceful close (no notify).
    void deleteSession(const QString& ip, int port, const QString& connectionId,
                       const QString& deviceId, const QString& hmacProof, AckCb cb);

    // PUT /api/connections/{id}/controllers/{idx} — single-descriptor upsert that
    // converges without rotating the session token. The path idx wins over the
    // descriptor's.
    void putController(const QString& ip, int port, const QString& connectionId,
                       const QString& deviceId, const QString& hmacProof,
                       const models::ControllerDescriptor& descriptor, ControllerCb cb);

    // DELETE /api/connections/{id}/controllers/{idx} — removes the SLOT only.
    void deleteController(const QString& ip, int port, const QString& connectionId, int ctrlIdx,
                          const QString& deviceId, const QString& hmacProof, ControllerCb cb);

    // POST /api/pair. Path A (operator `pin`) and Path B (client-shown `clientPin`,
    // which answers Pending and is then polled). Both fields always ride in the
    // body, empty when unused; the server tries a valid `pin` first. It passes the
    // same pin gate as every other call here: the first pair pins the certificate,
    // and every later call must present it. `protocolVersion` is the version to
    // OFFER, as on putSession.
    void pair(const QString& ip, int port, const QString& deviceId, const QString& deviceName,
              const QString& pin, const QString& clientPin, int protocolVersion, PairCb cb);

    // GET /api/pair/status?deviceId=, the Path B approval poll.
    void pairStatus(const QString& ip, int port, const QString& deviceId, PairCb cb);

    // DELETE /api/pair — client self-unpair (X-Device-Id + X-Hmac-Proof).
    void unpair(const QString& ip, int port, const QString& deviceId, const QString& hmacProof,
                AckCb cb);

    // GET /api/connections/{id}/diagnostics — the session's own snapshot for the support report
    // (Satellite 2.3.0 and later; an older one answers 404), within `timeoutMs` rather than the
    // control plane's five seconds, over the same pin gate and proof headers as the session
    // routes.
    void getConnectionDiagnostics(const QString& ip, int port, const QString& connectionId,
                                  const QString& deviceId, const QString& hmacProof, int timeoutMs,
                                  RawCb cb);

    // GET /api/server/capabilities — unauthenticated backend health.
    void getCapabilities(const QString& ip, int port, CapabilitiesCb cb);

    // GET /api/catalog — unauthenticated, localized by `acceptLanguage`. A
    // non-empty `etag` rides If-None-Match, so a 304 means serve the cache.
    void getCatalog(const QString& ip, int port, const QString& acceptLanguage, const QString& etag,
                    CatalogCb cb);

    // ── Protocol 6: Screen, sound, and apps REST control plane ──────────────
    // All four require a live session holding the `screen` grant; without it
    // Satellite answers 403 {error:"forbidden", code:"SCREEN_NOT_GRANTED"}.
    void getScreen(const QString& ip, int port, const QString& deviceId, const QString& hmacProof,
                   const QString& acceptLanguage, ScreenStateCb cb);
    void postScreen(const QString& ip, int port, const QString& deviceId, const QString& hmacProof,
                    const QString& acceptLanguage, const models::ScreenPostDto& write,
                    ScreenStateCb cb);
    void deleteScreenApp(const QString& ip, int port, const QString& appId, const QString& deviceId,
                         const QString& hmacProof, const QString& acceptLanguage, ScreenStateCb cb,
                         bool force = false);
    void getScreenTargets(const QString& ip, int port, const QString& deviceId,
                          const QString& hmacProof, ScreenTargetsCb cb);

    // ── Protocol 7: Fast auto-probe, app library & art, and host sleep ──────
    // Unauthenticated lightweight identity probe (800 ms LAN / 2500 ms WAN).
    void getHostProbe(const QString& ip, int port, int timeoutMs, RawCb cb);
    // Authenticated full app catalog (`GET /api/screen/library`).
    void getScreenLibrary(const QString& ip, int port, const QString& deviceId,
                          const QString& hmacProof, const QString& acceptLanguage, RawCb cb);
    void getScreenLibraryDto(const QString& ip, int port, const QString& deviceId,
                             const QString& hmacProof, const QString& acceptLanguage,
                             const QString& ifNoneMatch, ScreenLibraryCb cb);
    // Authenticated app box-art image (`GET /api/screen/apps/{id}/art`).
    void getScreenAppArt(const QString& ip, int port, const QString& appId, const QString& deviceId,
                         const QString& hmacProof, const QString& ifNoneMatch, RawCb cb);
    void getScreenAppArtVariant(const QString& ip, int port, const QString& appId,
                                const QString& variant, const QString& deviceId,
                                const QString& hmacProof, const QString& ifNoneMatch,
                                ArtReplyCb cb);
    void getScreenAppArtVariantWithMeta(const QString& ip, int port, const QString& appId,
                                        const QString& variant, const QString& deviceId,
                                        const QString& hmacProof, const QString& ifNoneMatch,
                                        ArtMetaReplyCb cb);
    // Authenticated remote sleep (`POST /api/host/sleep`).
    void postHostSleep(const QString& ip, int port, const QString& deviceId,
                       const QString& hmacProof, AckCb cb);

    // ── Protocol 8: Multi-Stream, Displays, Roster & TV Overlay REST routes ─
    void getScreenDisplays(const QString& ip, int port, const QString& deviceId,
                           const QString& hmacProof, ScreenDisplaysCb cb);
    // Sole client roster endpoint (ERR-WIRE-09): GET /api/screen/streams.
    void getScreenStreams(const QString& ip, int port, const QString& deviceId,
                          const QString& hmacProof, ScreenStreamsCb cb);
    void postScreenStream(const QString& ip, int port, const QString& deviceId,
                          const QString& hmacProof, const QString& acceptLanguage,
                          const models::ScreenStreamCreateDto& create, ScreenStreamCb cb);
    void patchScreenStream(const QString& ip, int port, const QString& streamId,
                           const QString& deviceId, const QString& hmacProof,
                           const QString& acceptLanguage, const models::ScreenStreamPatchDto& patch,
                           ScreenStreamCb cb);
    void deleteScreenStream(const QString& ip, int port, const QString& streamId,
                            const QString& deviceId, const QString& hmacProof,
                            const QString& acceptLanguage, ScreenStateCb cb, bool stopApp = false);
    void postScreenStreamInputPolicy(const QString& ip, int port, const QString& streamId,
                                     const QString& inputPolicy, const QString& deviceId,
                                     const QString& hmacProof, const QString& acceptLanguage,
                                     ScreenStateCb cb);
    void postScreenRosterPanicMute(const QString& ip, int port, bool paused,
                                   const QString& deviceId, const QString& hmacProof,
                                   const QString& acceptLanguage, ScreenStateCb cb);
    void postScreenOverlay(const QString& ip, int port, const models::ScreenOverlayPostDto& overlay,
                           const QString& deviceId, const QString& hmacProof, AckCb cb);

  private:
    struct RawReply {
        int status = 0;         // 0 = the transport never produced a response
        bool reachable = false; // the server answered, even if with an error
        QByteArray body;
        QString etag;
        QString artVariant;
        QString artAspect;
        int retryAfterSec = 0;
        bool pinMismatch = false;
        // Why the transport failed, when it did. None whenever `reachable`.
        reducer::TransportFailure failure = reducer::TransportFailure::None;
    };

    static RawReply rawReplyOf(const http::HttpResult& result, bool pinMismatch);

    void perform(const QString& url, const QByteArray& method, const QByteArray& body,
                 const QString& deviceId, const QString& hmacProof, const QString& acceptLanguage,
                 const QString& ifNoneMatch, std::function<void(const RawReply&)> done,
                 int timeoutMs = kTimeoutMs);

    static constexpr int kTimeoutMs = 5000;

    http::HttpTransport* transport_;
    PinVerifier pinVerifier_;
};

} // namespace dish::net
