// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The Moonlight HTTP(S) control API client. Two transports:
//   * HTTP  :47989 (plaintext)  - /serverinfo and pairing phases 1-4
//   * HTTPS :47984 (client cert) - phase 5, /applist, /launch, /resume, /cancel
//
// The host presents a self-signed certificate, so peer verification is disabled
// and trust is Trust-On-First-Use pinning (same doctrine as the Satellite path,
// source/http/SatelliteTlsVerifier). Every HTTPS call presents the client's
// Moonlight identity certificate, which is how a paired host authorises it.
//
// NO TLS SESSION IS EVER RESUMED. A resumed session carries the peer identity
// forward instead of asking for the certificate again, so the host's verify
// callback never runs, and a Moonlight host cannot survive that: Sunshine
// answers a resumed handshake with a fatal internal_error alert (RFC 8446 alert
// 80) and logs nothing at all. Every HTTPS request therefore disables ticket
// reuse, session sharing and session persistence, and dials a connection of its
// own that is closed once the reply is in, so the host is left holding nothing
// of ours between calls.
//
// Responses are the small Moonlight XML documents; a minimal tag reader pulls
// out the fields we need rather than pulling in a full XML dependency.

#pragma once

#include "core/moonlight/HostVendor.h"
#include "core/moonlight/MoonlightIdentity.h"

#include <QByteArray>
#include <QList>
#include <QMap>
#include <QObject>
#include <QString>

#include <functional>
#include <map>
#include <optional>

namespace dish::http {
class HttpTransport;
} // namespace dish::http

namespace dish::net {

// A reply that names no status_code is a plain success, which is what a host
// that answers plainly sends.
inline constexpr int kMoonlightStatusOk = 200;

// A parsed Moonlight XML response: the flat leaf-tag -> text map plus the
// root status. `reachable` is false when the transport produced no answer.
//
// A HOST SAYS NO IN THE BODY, NOT ONLY IN THE STATUS LINE. Measured against a
// live Sunshine host: asking /launch to start a second app answers HTTP 200
// carrying `<root status_code="400" status_message="An app is already running on
// this host"><resume>0</resume></root>`. Code that reads only the HTTP status
// treats that refusal as a success and then fails further downstream on the
// missing sessionUrl0, naming the wrong thing. Wolf refuses in the status line as
// well, with HTTP 400 for an app it does not know. Every XML endpoint is read
// through `ok()`, never through the transport status.
struct MoonlightXmlResponse {
    bool reachable = false;
    // True when the body parsed as a complete XML document with a root element (X-13).
    bool xmlValid = false;
    // The root status_code attribute, or the status line's when the body names none.
    int statusCode = kMoonlightStatusOk;
    QString statusMessage; // root status_message attribute
    // The transport's own status line, which a body-level refusal does NOT
    // report. Only one value is load-bearing: 401 is a host saying it does not
    // know this client, which is trust lost rather than a call that failed.
    int httpStatus = 0;
    // <resume>1</resume>: the refused session can be joined with /resume rather
    // than cancelled.
    bool resumeAvailable = false;
    // A QMap, whose move cannot throw: MSVC's std::map allocates when it is moved, and every reply
    // is moved on its way to the caller.
    QMap<QString, QString> values;
    // The raw document, for list-shaped responses (/applist) whose repeated
    // nodes the flat map cannot carry.
    QByteArray rawBody;

    QString value(const QString& tag) const { return values.value(tag); }
    bool paired() const { return value(QStringLiteral("paired")) == QLatin1String("1"); }
    bool ok() const { return statusCode >= 200 && statusCode <= 299; }
    // The host already has an app running and will not start another. Either
    // /resume that session (when resumeAvailable) or /cancel it.
    bool appAlreadyRunning() const {
        return !ok() &&
               statusMessage.contains(QLatin1String("already running"), Qt::CaseInsensitive);
    }
    bool unauthorized() const { return httpStatus == 401; }
};

class MoonlightHttpClient : public QObject {
    Q_OBJECT
  public:
    explicit MoonlightHttpClient(QObject* parent = nullptr);
    ~MoonlightHttpClient() override;

    // Present this identity on every HTTPS request. Set before any HTTPS call.
    void setClientIdentity(const moonlight::Identity& identity) { identity_ = identity; }

    // The pin gate: shown the peer's certificate (DER) once the TLS handshake
    // completes, and returning false hangs up before a byte of the request is
    // written. Unset, any certificate is accepted.
    using PinVerifier = std::function<bool(const QString& host, const QByteArray& certDer)>;
    void setPinVerifier(PinVerifier v) { pinVerifier_ = std::move(v); }

    using ResponseCb = std::function<void(const MoonlightXmlResponse&)>;

    // Every call names a deadline, because a host that never answers is a failure to report, not
    // a wait: the fleet's five seconds over plain HTTP and ten over TLS, and two minutes for the
    // one call that waits on a human, pairing's phase 1, which the host holds open until the PIN
    // is typed into it.
    static constexpr int kPlainDeadlineMs = 5000;
    static constexpr int kTlsDeadlineMs = 10000;
    static constexpr int kPinEntryDeadlineMs = 120000;

    // GET over plaintext HTTP :httpPort. `query` is appended as ?k=v&... .
    void getHttp(const QString& host, int httpPort, const QString& path,
                 const std::map<QString, QString>& query, int timeoutMs, ResponseCb cb);

    // GET over HTTPS :httpsPort presenting the client certificate.
    void getHttps(const QString& host, int httpsPort, const QString& path,
                  const std::map<QString, QString>& query, int timeoutMs, ResponseCb cb);

    // Binary HTTPS GET (e.g. /appasset cover artwork) that bypasses XML parsing.
    using BinaryCb = std::function<void(int httpStatus, bool reachable, const QByteArray& body)>;
    void getHttpsBinary(const QString& host, int httpsPort, const QString& path,
                        const std::map<QString, QString>& query, int timeoutMs, BinaryCb cb);

    // The same, trusting `certDer` and no other certificate, whatever the pin
    // gate holds: the pairing's phase 5, which only the certificate phases 1 to
    // 4 proved may answer.
    void getHttpsTrusting(const QString& host, int httpsPort, const QString& path,
                          const std::map<QString, QString>& query, QByteArray certDer,
                          int timeoutMs, ResponseCb cb);

  private:
    void perform(const QString& url, bool https, const PinVerifier& verifier, int timeoutMs,
                 ResponseCb cb);

    http::HttpTransport* transport_;
    std::optional<moonlight::Identity> identity_;
    PinVerifier pinVerifier_;
};

// Parse a Moonlight XML document (flat, one level of leaf tags under <root>). A
// body that names no status_code carries `httpStatus`, the status line it came
// under. Exposed for unit testing without a live server.
MoonlightXmlResponse parseMoonlightXml(const QByteArray& body, int httpStatus = kMoonlightStatusOk);

// One /applist entry.
struct MoonlightApp {
    QString id;
    QString title;
    bool hdrSupported = false;

    bool operator==(const MoonlightApp&) const = default;
};

// Parse the /applist document's repeated <App><ID/><AppTitle/></App> nodes,
// which the flat map above would collapse. Malformed entries are skipped.
QList<MoonlightApp> parseMoonlightAppList(const QByteArray& body);

// Build ServerInfoMetadata directly from an already-parsed QXmlStreamReader
// /serverinfo response (no second XML pass).
moonlight::ServerInfoMetadata serverInfoMetadataFrom(const MoonlightXmlResponse& resp);

// Build a "key=value&..." query string, percent-encoding values.
QString buildMoonlightQuery(const std::map<QString, QString>& query);

} // namespace dish::net
