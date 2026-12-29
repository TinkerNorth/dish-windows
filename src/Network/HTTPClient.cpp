// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "HTTPClient.h"

#include "source/http/HttpTransport.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QUrl>

#include <memory>
#include <utility>
#include <vector>

namespace dish::net {

namespace {

// VerifyNone only stops the handshake refusing the self-signed certificate before the pin verifier
// has seen it; the verifier is the real gate.
QSslConfiguration satelliteTls() {
    QSslConfiguration tls = QSslConfiguration::defaultConfiguration();
    tls.setPeerVerifyMode(QSslSocket::VerifyNone);
    return tls;
}

// Every call is JSON, and the rest ride only when they carry something. The proof header exists so
// a diverged pairing key fails with a terminal 401 rather than as a silently undecryptable UDP
// session.
std::vector<wire::HttpHeader> satelliteHeaders(const QString& deviceId, const QString& hmacProof,
                                               const QString& acceptLanguage,
                                               const QString& ifNoneMatch) {
    struct Field {
        const char* name;
        const QString& value;
    };
    const Field optionalFields[] = {{"X-Device-Id", deviceId},
                                    {"X-Hmac-Proof", hmacProof},
                                    {"Accept-Language", acceptLanguage},
                                    {"If-None-Match", ifNoneMatch}};
    std::vector<wire::HttpHeader> headers{{"Content-Type", "application/json"}};
    for (const Field& field : optionalFields) {
        if (!field.value.isEmpty()) { headers.emplace_back(field.name, field.value.toStdString()); }
    }
    return headers;
}

QJsonObject parseObject(const QByteArray& body) {
    if (body.isEmpty()) { return {}; }
    QJsonParseError err{};
    const auto doc = QJsonDocument::fromJson(body, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) { return {}; }
    return doc.object();
}

// A reply that never arrived is "connect failed" whatever the endpoint; one that did is read by the
// endpoint's own parser and stamped with the transport status, which the body cannot carry.
models::PairResponse pairResponseFrom(const QByteArray& body, int status, bool reachable,
                                      models::PairResponse (*parse)(const QJsonObject&)) {
    if (!reachable) {
        models::PairResponse r;
        r.ok = false;
        r.error = QStringLiteral("connect failed");
        // No JSON body arrived, so httpStatus stays 0 as well.
        r.reachable = false;
        return r;
    }
    auto r = parse(parseObject(body));
    r.httpStatus = status;
    return r;
}

} // namespace

HTTPClient::HTTPClient(QObject* parent) : HTTPClient(new http::HttpTransport, parent) {}

HTTPClient::HTTPClient(http::HttpTransport* transport, QObject* parent)
    : QObject(parent), transport_(transport) {
    transport_->setParent(this);
}

HTTPClient::~HTTPClient() = default;

// A status is the server answering, whatever it said; without one the transport failed, and the
// failure says how.
HTTPClient::RawReply HTTPClient::rawReplyOf(const http::HttpResult& result, bool pinMismatch) {
    RawReply out;
    out.status = result.response.status;
    out.reachable = out.status != 0;
    out.body = QByteArray::fromStdString(result.response.body);
    out.etag = QString::fromStdString(result.response.header("etag"));
    out.artVariant = QString::fromStdString(result.response.header("x-dish-art-variant"));
    out.artAspect = QString::fromStdString(result.response.header("x-dish-art-aspect"));
    const QString retryHdr =
        QString::fromStdString(result.response.header("retry-after")).trimmed();
    if (!retryHdr.isEmpty()) {
        bool ok = false;
        const int parsed = retryHdr.toInt(&ok);
        if (ok && parsed > 0) { out.retryAfterSec = parsed; }
    }
    out.pinMismatch = pinMismatch;
    out.failure = result.failure;
    return out;
}

void HTTPClient::perform(const QString& url, const QByteArray& method, const QByteArray& body,
                         const QString& deviceId, const QString& hmacProof,
                         const QString& acceptLanguage, const QString& ifNoneMatch,
                         std::function<void(const RawReply&)> done, int timeoutMs) {
    http::HttpRequest request{
        .url = QUrl(url),
        .method = method,
        .headers = satelliteHeaders(deviceId, hmacProof, acceptLanguage, ifNoneMatch),
        .body = body,
        .tls = satelliteTls(),
        .timeoutMs = timeoutMs};
    // The pin is checked on the TLS `encrypted` edge, and a refusal there leaves no status and no
    // body, so the mismatch rides out beside the reply or it would read as a dropped connection.
    const auto pinMismatch = std::make_shared<bool>(false);
    const QString host = request.url.host();
    http::PeerCheck peerCheck;
    if (pinVerifier_) {
        peerCheck = [verifier = pinVerifier_, host, pinMismatch](const QByteArray& certDer) {
            return verifier(host, certDer, *pinMismatch);
        };
    }
    transport_->exchange(std::move(request), std::move(peerCheck),
                         [pinMismatch, done = std::move(done)](const http::HttpResult& result) {
                             done(rawReplyOf(result, *pinMismatch));
                         });
}

void HTTPClient::putSession(const QString& ip, int port, const QString& deviceId,
                            const QString& deviceName, const QString& hmacProof,
                            const QList<models::ControllerDescriptor>& controllers,
                            bool mouseControl, int protocolVersion, SessionCb cb) {
    putSession(ip, port, deviceId, deviceName, hmacProof, controllers, mouseControl,
               /*requestScreen=*/false, protocolVersion, std::move(cb));
}

void HTTPClient::putSession(const QString& ip, int port, const QString& deviceId,
                            const QString& deviceName, const QString& hmacProof,
                            const QList<models::ControllerDescriptor>& controllers,
                            bool mouseControl, bool requestScreen, int protocolVersion,
                            SessionCb cb) {
    const QString url = QStringLiteral("https://%1:%2/api/connections").arg(ip).arg(port);
    QJsonObject hostFeatures{{"mouseControl", mouseControl}};
    if (requestScreen) {
        hostFeatures.insert(QStringLiteral("screen"), true);
        hostFeatures.insert(QStringLiteral("keyboardControl"), true);
        hostFeatures.insert(QStringLiteral("clipboard"), true);
    }
    const QJsonObject obj{
        {"deviceId", deviceId},
        {"deviceName", deviceName},
        {"protocolVersion", protocolVersion},
        {"hmacProof", hmacProof},
        {"controllers", models::controllersJson(controllers)},
        {"hostFeatures", hostFeatures},
    };
    const auto body = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    perform(url, "PUT", body, deviceId, hmacProof, {}, {}, [cb = std::move(cb)](const RawReply& r) {
        models::SessionResponse resp;
        if (r.reachable) { resp = models::SessionResponse::fromJson(parseObject(r.body)); }
        resp.httpStatus = r.status;
        resp.reachable = r.reachable;
        resp.failure = r.failure;
        cb(resp, r.pinMismatch);
    });
}

void HTTPClient::getSession(const QString& ip, int port, const QString& connectionId,
                            const QString& deviceId, const QString& hmacProof, ViewCb cb) {
    const QString url =
        QStringLiteral("https://%1:%2/api/connections/%3").arg(ip).arg(port).arg(connectionId);
    perform(url, "GET", {}, deviceId, hmacProof, {}, {}, [cb = std::move(cb)](const RawReply& r) {
        models::SessionViewDto view;
        if (r.reachable) { view = models::SessionViewDto::fromJson(parseObject(r.body)); }
        view.httpStatus = r.status;
        view.reachable = r.reachable;
        cb(view);
    });
}

void HTTPClient::getConnectionDiagnostics(const QString& ip, int port, const QString& connectionId,
                                          const QString& deviceId, const QString& hmacProof,
                                          int timeoutMs, RawCb cb) {
    const QString url = QStringLiteral("https://%1:%2/api/connections/%3/diagnostics")
                            .arg(ip)
                            .arg(port)
                            .arg(connectionId);
    perform(
        url, "GET", {}, deviceId, hmacProof, {}, {},
        [cb = std::move(cb)](const RawReply& r) {
            const bool timedOut = r.failure == reducer::TransportFailure::TimedOut;
            cb(r.status, timedOut, r.body);
        },
        timeoutMs);
}

void HTTPClient::deleteSession(const QString& ip, int port, const QString& connectionId,
                               const QString& deviceId, const QString& hmacProof, AckCb cb) {
    const QString url =
        QStringLiteral("https://%1:%2/api/connections/%3").arg(ip).arg(port).arg(connectionId);
    perform(url, "DELETE", {}, deviceId, hmacProof, {}, {},
            [cb = std::move(cb)](const RawReply& r) {
                const auto code = models::SessionResponse::fromJson(parseObject(r.body)).code;
                cb(r.status, r.reachable, code.value_or(QString()));
            });
}

void HTTPClient::putController(const QString& ip, int port, const QString& connectionId,
                               const QString& deviceId, const QString& hmacProof,
                               const models::ControllerDescriptor& descriptor, ControllerCb cb) {
    const QString url = QStringLiteral("https://%1:%2/api/connections/%3/controllers/%4")
                            .arg(ip)
                            .arg(port)
                            .arg(connectionId)
                            .arg(descriptor.ctrlIdx);
    const auto body = QJsonDocument(descriptor.toJson()).toJson(QJsonDocument::Compact);
    perform(url, "PUT", body, deviceId, hmacProof, {}, {}, [cb = std::move(cb)](const RawReply& r) {
        models::ControllerPutResponse resp;
        if (r.reachable) { resp = models::ControllerPutResponse::fromJson(parseObject(r.body)); }
        resp.httpStatus = r.status;
        resp.reachable = r.reachable;
        cb(resp);
    });
}

void HTTPClient::deleteController(const QString& ip, int port, const QString& connectionId,
                                  int ctrlIdx, const QString& deviceId, const QString& hmacProof,
                                  ControllerCb cb) {
    const QString url = QStringLiteral("https://%1:%2/api/connections/%3/controllers/%4")
                            .arg(ip)
                            .arg(port)
                            .arg(connectionId)
                            .arg(ctrlIdx);
    perform(url, "DELETE", {}, deviceId, hmacProof, {}, {},
            [cb = std::move(cb)](const RawReply& r) {
                models::ControllerPutResponse resp;
                if (r.reachable) {
                    resp = models::ControllerPutResponse::fromJson(parseObject(r.body));
                }
                resp.httpStatus = r.status;
                resp.reachable = r.reachable;
                cb(resp);
            });
}

void HTTPClient::pair(const QString& ip, int port, const QString& deviceId,
                      const QString& deviceName, const QString& pin, const QString& clientPin,
                      int protocolVersion, PairCb cb) {
    const QString url = QStringLiteral("https://%1:%2/api/pair").arg(ip).arg(port);
    const QJsonObject obj{
        {"deviceId", deviceId}, {"deviceName", deviceName}, {"protocolVersion", protocolVersion},
        {"pin", pin},           {"clientPin", clientPin},
    };
    perform(url, "POST", QJsonDocument(obj).toJson(QJsonDocument::Compact), {}, {}, {}, {},
            [cb = std::move(cb)](const RawReply& r) {
                auto parsed = pairResponseFrom(r.body, r.status, r.reachable,
                                               &models::PairResponse::fromJson);
                if (r.status == 429) {
                    parsed.pinBurned = true;
                    if (parsed.retryAfterSec <= 0 && r.retryAfterSec > 0) {
                        parsed.retryAfterSec = r.retryAfterSec;
                    }
                }
                cb(parsed, r.pinMismatch);
            });
}

void HTTPClient::pairStatus(const QString& ip, int port, const QString& deviceId, PairCb cb) {
    const QString url = QStringLiteral("https://%1:%2/api/pair/status?deviceId=%3")
                            .arg(ip)
                            .arg(port)
                            .arg(QString::fromUtf8(QUrl::toPercentEncoding(deviceId)));
    perform(url, "GET", {}, {}, {}, {}, {}, [cb = std::move(cb)](const RawReply& r) {
        auto parsed =
            pairResponseFrom(r.body, r.status, r.reachable, &models::PairResponse::fromStatusJson);
        if (r.status == 429) {
            parsed.pinBurned = true;
            if (parsed.retryAfterSec <= 0 && r.retryAfterSec > 0) {
                parsed.retryAfterSec = r.retryAfterSec;
            }
        }
        cb(parsed, r.pinMismatch);
    });
}

void HTTPClient::unpair(const QString& ip, int port, const QString& deviceId,
                        const QString& hmacProof, AckCb cb) {
    const QString url = QStringLiteral("https://%1:%2/api/pair").arg(ip).arg(port);
    perform(url, "DELETE", {}, deviceId, hmacProof, {}, {},
            [cb = std::move(cb)](const RawReply& r) {
                const auto code = models::SessionResponse::fromJson(parseObject(r.body)).code;
                cb(r.status, r.reachable, code.value_or(QString()));
            });
}

void HTTPClient::getCapabilities(const QString& ip, int port, CapabilitiesCb cb) {
    const QString url = QStringLiteral("https://%1:%2/api/server/capabilities").arg(ip).arg(port);
    perform(url, "GET", {}, {}, {}, {}, {}, [cb = std::move(cb)](const RawReply& r) {
        models::CapabilitiesDto caps;
        if (r.reachable) { caps = models::CapabilitiesDto::fromJson(parseObject(r.body)); }
        caps.httpStatus = r.status;
        caps.reachable = r.reachable;
        cb(caps);
    });
}

void HTTPClient::getCatalog(const QString& ip, int port, const QString& acceptLanguage,
                            const QString& etag, CatalogCb cb) {
    const QString url = QStringLiteral("https://%1:%2/api/catalog").arg(ip).arg(port);
    perform(url, "GET", {}, {}, {}, acceptLanguage, etag, [cb = std::move(cb)](const RawReply& r) {
        models::CatalogDto cat;
        if (r.status != 304 && r.reachable) {
            cat = models::CatalogDto::fromJson(parseObject(r.body));
        }
        cat.httpStatus = r.status;
        cat.notModified = r.status == 304;
        cat.reachable = r.reachable;
        cat.etag = r.etag;
        cb(cat);
    });
}

void HTTPClient::getScreen(const QString& ip, int port, const QString& deviceId,
                           const QString& hmacProof, const QString& acceptLanguage,
                           ScreenStateCb cb) {
    const QString url = QStringLiteral("https://%1:%2/api/screen").arg(ip).arg(port);
    perform(url, "GET", {}, deviceId, hmacProof, acceptLanguage, {},
            [cb = std::move(cb)](const RawReply& r) {
                models::ScreenStateDto state;
                if (r.reachable) { state = models::ScreenStateDto::fromJson(parseObject(r.body)); }
                state.httpStatus = r.status;
                state.reachable = r.reachable;
                state.pinMismatch = r.pinMismatch;
                cb(state);
            });
}

void HTTPClient::postScreen(const QString& ip, int port, const QString& deviceId,
                            const QString& hmacProof, const QString& acceptLanguage,
                            const models::ScreenPostDto& write, ScreenStateCb cb) {
    const QString url = QStringLiteral("https://%1:%2/api/screen").arg(ip).arg(port);
    const auto body = QJsonDocument(write.toJson()).toJson(QJsonDocument::Compact);
    perform(url, "POST", body, deviceId, hmacProof, acceptLanguage, {},
            [cb = std::move(cb)](const RawReply& r) {
                models::ScreenStateDto state;
                if (r.reachable) { state = models::ScreenStateDto::fromJson(parseObject(r.body)); }
                state.httpStatus = r.status;
                state.reachable = r.reachable;
                state.pinMismatch = r.pinMismatch;
                cb(state);
            });
}

void HTTPClient::deleteScreenApp(const QString& ip, int port, const QString& appId,
                                 const QString& deviceId, const QString& hmacProof,
                                 const QString& acceptLanguage, ScreenStateCb cb, bool force) {
    QString url = QStringLiteral("https://%1:%2/api/screen/apps/%3")
                      .arg(ip)
                      .arg(port)
                      .arg(QString::fromUtf8(QUrl::toPercentEncoding(appId)));
    if (force) { url += QStringLiteral("?force=true"); }
    perform(url, "DELETE", {}, deviceId, hmacProof, acceptLanguage, {},
            [cb = std::move(cb)](const RawReply& r) {
                models::ScreenStateDto state;
                if (r.reachable) { state = models::ScreenStateDto::fromJson(parseObject(r.body)); }
                state.httpStatus = r.status;
                state.reachable = r.reachable;
                state.pinMismatch = r.pinMismatch;
                cb(state);
            });
}

void HTTPClient::getScreenTargets(const QString& ip, int port, const QString& deviceId,
                                  const QString& hmacProof, ScreenTargetsCb cb) {
    const QString url = QStringLiteral("https://%1:%2/api/screen/targets").arg(ip).arg(port);
    perform(url, "GET", {}, deviceId, hmacProof, {}, {}, [cb = std::move(cb)](const RawReply& r) {
        models::CastTargetsDto targets;
        if (r.reachable) { targets = models::CastTargetsDto::fromJson(parseObject(r.body)); }
        targets.httpStatus = r.status;
        targets.reachable = r.reachable;
        targets.pinMismatch = r.pinMismatch;
        cb(targets);
    });
}

void HTTPClient::getHostProbe(const QString& ip, int port, int timeoutMs, RawCb cb) {
    const QString url = QStringLiteral("https://%1:%2/api/host").arg(ip).arg(port);
    perform(
        url, "GET", {}, {}, {}, {}, {},
        [cb = std::move(cb)](const RawReply& r) {
            const bool timedOut = r.failure == reducer::TransportFailure::TimedOut;
            cb(r.status, timedOut, r.body);
        },
        timeoutMs);
}

void HTTPClient::getScreenLibrary(const QString& ip, int port, const QString& deviceId,
                                  const QString& hmacProof, const QString& acceptLanguage,
                                  RawCb cb) {
    const QString url = QStringLiteral("https://%1:%2/api/screen/library").arg(ip).arg(port);
    perform(url, "GET", {}, deviceId, hmacProof, acceptLanguage, {},
            [cb = std::move(cb)](const RawReply& r) {
                const bool timedOut = r.failure == reducer::TransportFailure::TimedOut;
                cb(r.status, timedOut, r.body);
            });
}

void HTTPClient::getScreenLibraryDto(const QString& ip, int port, const QString& deviceId,
                                     const QString& hmacProof, const QString& acceptLanguage,
                                     const QString& ifNoneMatch, ScreenLibraryCb cb) {
    const QString url = QStringLiteral("https://%1:%2/api/screen/library").arg(ip).arg(port);
    perform(url, "GET", {}, deviceId, hmacProof, acceptLanguage, ifNoneMatch,
            [cb = std::move(cb)](const RawReply& r) {
                models::ScreenLibraryDto lib;
                if (r.status != 304 && r.reachable) {
                    lib = models::ScreenLibraryDto::fromJson(parseObject(r.body));
                }
                lib.httpStatus = r.status;
                lib.reachable = r.reachable;
                lib.notModified = (r.status == 304);
                lib.etag = r.etag;
                cb(lib);
            });
}

void HTTPClient::getScreenAppArt(const QString& ip, int port, const QString& appId,
                                 const QString& deviceId, const QString& hmacProof,
                                 const QString& ifNoneMatch, RawCb cb) {
    const QString url = QStringLiteral("https://%1:%2/api/screen/apps/%3/art")
                            .arg(ip)
                            .arg(port)
                            .arg(QString::fromUtf8(QUrl::toPercentEncoding(appId)));
    perform(url, "GET", {}, deviceId, hmacProof, {}, ifNoneMatch,
            [cb = std::move(cb)](const RawReply& r) {
                const bool timedOut = r.failure == reducer::TransportFailure::TimedOut;
                cb(r.status, timedOut, r.body);
            });
}

void HTTPClient::getScreenAppArtVariant(const QString& ip, int port, const QString& appId,
                                        const QString& variant, const QString& deviceId,
                                        const QString& hmacProof, const QString& ifNoneMatch,
                                        ArtReplyCb cb) {
    getScreenAppArtVariantWithMeta(
        ip, port, appId, variant, deviceId, hmacProof, ifNoneMatch,
        [cb = std::move(cb)](int status, bool timedOut, const QByteArray& body, const QString& etag,
                             const QString& /*artVariant*/,
                             const QString& /*artAspect*/) { cb(status, timedOut, body, etag); });
}

void HTTPClient::getScreenAppArtVariantWithMeta(const QString& ip, int port, const QString& appId,
                                                const QString& variant, const QString& deviceId,
                                                const QString& hmacProof,
                                                const QString& ifNoneMatch, ArtMetaReplyCb cb) {
    QString url = QStringLiteral("https://%1:%2/api/screen/apps/%3/art")
                      .arg(ip)
                      .arg(port)
                      .arg(QString::fromUtf8(QUrl::toPercentEncoding(appId)));
    if (!variant.isEmpty()) {
        url += QStringLiteral("?variant=") + QString::fromUtf8(QUrl::toPercentEncoding(variant));
    }
    perform(url, "GET", {}, deviceId, hmacProof, {}, ifNoneMatch,
            [cb = std::move(cb)](const RawReply& r) {
                const bool timedOut = r.failure == reducer::TransportFailure::TimedOut;
                cb(r.status, timedOut, r.body, r.etag, r.artVariant, r.artAspect);
            });
}

void HTTPClient::postHostSleep(const QString& ip, int port, const QString& deviceId,
                               const QString& hmacProof, AckCb cb) {
    const QString url = QStringLiteral("https://%1:%2/api/host/sleep").arg(ip).arg(port);
    perform(url, "POST", "{}", deviceId, hmacProof, {}, {},
            [cb = std::move(cb)](const RawReply& r) {
                const auto code = models::SessionResponse::fromJson(parseObject(r.body)).code;
                cb(r.status, r.reachable, code.value_or(QString()));
            });
}

void HTTPClient::getScreenDisplays(const QString& ip, int port, const QString& deviceId,
                                   const QString& hmacProof, ScreenDisplaysCb cb) {
    const QString url = QStringLiteral("https://%1:%2/api/screen/displays").arg(ip).arg(port);
    perform(url, "GET", {}, deviceId, hmacProof, {}, {}, [cb = std::move(cb)](const RawReply& r) {
        models::ScreenDisplaysDto out;
        if (r.reachable) { out = models::ScreenDisplaysDto::fromJson(parseObject(r.body)); }
        out.httpStatus = r.status;
        out.reachable = r.reachable;
        out.pinMismatch = r.pinMismatch;
        cb(out);
    });
}

void HTTPClient::getScreenStreams(const QString& ip, int port, const QString& deviceId,
                                  const QString& hmacProof, ScreenStreamsCb cb) {
    const QString url = QStringLiteral("https://%1:%2/api/screen/streams").arg(ip).arg(port);
    perform(url, "GET", {}, deviceId, hmacProof, {}, {}, [cb = std::move(cb)](const RawReply& r) {
        models::ScreenStreamsListDto out;
        if (r.reachable) { out = models::ScreenStreamsListDto::fromJson(parseObject(r.body)); }
        out.httpStatus = r.status;
        out.reachable = r.reachable;
        out.pinMismatch = r.pinMismatch;
        cb(out);
    });
}

void HTTPClient::postScreenStream(const QString& ip, int port, const QString& deviceId,
                                  const QString& hmacProof, const QString& acceptLanguage,
                                  const models::ScreenStreamCreateDto& create, ScreenStreamCb cb) {
    const QString url = QStringLiteral("https://%1:%2/api/screen/streams").arg(ip).arg(port);
    const QByteArray body = QJsonDocument(create.toJson()).toJson(QJsonDocument::Compact);
    perform(url, "POST", body, deviceId, hmacProof, acceptLanguage, {},
            [cb = std::move(cb)](const RawReply& r) {
                models::ScreenStreamResponseDto resp;
                if (r.reachable) {
                    resp = models::ScreenStreamResponseDto::fromJson(parseObject(r.body));
                }
                resp.httpStatus = r.status;
                resp.reachable = r.reachable;
                resp.pinMismatch = r.pinMismatch;
                cb(resp);
            });
}

void HTTPClient::patchScreenStream(const QString& ip, int port, const QString& streamId,
                                   const QString& deviceId, const QString& hmacProof,
                                   const QString& acceptLanguage,
                                   const models::ScreenStreamPatchDto& patch, ScreenStreamCb cb) {
    const QString url = QStringLiteral("https://%1:%2/api/screen/streams/%3")
                            .arg(ip)
                            .arg(port)
                            .arg(QString::fromUtf8(QUrl::toPercentEncoding(streamId)));
    const QByteArray body = QJsonDocument(patch.toJson()).toJson(QJsonDocument::Compact);
    perform(url, "PATCH", body, deviceId, hmacProof, acceptLanguage, {},
            [cb = std::move(cb)](const RawReply& r) {
                models::ScreenStreamResponseDto resp;
                if (r.reachable) {
                    resp = models::ScreenStreamResponseDto::fromJson(parseObject(r.body));
                }
                resp.httpStatus = r.status;
                resp.reachable = r.reachable;
                resp.pinMismatch = r.pinMismatch;
                cb(resp);
            });
}

void HTTPClient::deleteScreenStream(const QString& ip, int port, const QString& streamId,
                                    const QString& deviceId, const QString& hmacProof,
                                    const QString& acceptLanguage, ScreenStateCb cb, bool stopApp) {
    const QString url = QStringLiteral("https://%1:%2/api/screen/streams/%3?stopApp=%4")
                            .arg(ip)
                            .arg(port)
                            .arg(QString::fromUtf8(QUrl::toPercentEncoding(streamId)))
                            .arg(stopApp ? QStringLiteral("true") : QStringLiteral("false"));
    perform(url, "DELETE", {}, deviceId, hmacProof, acceptLanguage, {},
            [cb = std::move(cb)](const RawReply& r) {
                models::ScreenStateDto state;
                if (r.reachable) { state = models::ScreenStateDto::fromJson(parseObject(r.body)); }
                state.httpStatus = r.status;
                state.reachable = r.reachable;
                state.pinMismatch = r.pinMismatch;
                cb(state);
            });
}

void HTTPClient::postScreenStreamInputPolicy(const QString& ip, int port, const QString& streamId,
                                             const QString& inputPolicy, const QString& deviceId,
                                             const QString& hmacProof,
                                             const QString& acceptLanguage, ScreenStateCb cb) {
    const QString url = QStringLiteral("https://%1:%2/api/screen/streams/%3/input-policy")
                            .arg(ip)
                            .arg(port)
                            .arg(QString::fromUtf8(QUrl::toPercentEncoding(streamId)));
    const QByteArray body =
        QJsonDocument(QJsonObject{{"inputPolicy", inputPolicy}}).toJson(QJsonDocument::Compact);
    perform(url, "POST", body, deviceId, hmacProof, acceptLanguage, {},
            [cb = std::move(cb)](const RawReply& r) {
                models::ScreenStateDto state;
                if (r.reachable) { state = models::ScreenStateDto::fromJson(parseObject(r.body)); }
                state.httpStatus = r.status;
                state.reachable = r.reachable;
                state.pinMismatch = r.pinMismatch;
                cb(state);
            });
}

void HTTPClient::postScreenRosterPanicMute(const QString& ip, int port, bool paused,
                                           const QString& deviceId, const QString& hmacProof,
                                           const QString& acceptLanguage, ScreenStateCb cb) {
    const QString url =
        QStringLiteral("https://%1:%2/api/screen/roster/panic-mute").arg(ip).arg(port);
    // Live Satellite (`routes_client.cpp:panicMuteV8Route`) reads `"muted"`.
    const QByteArray body =
        QJsonDocument(QJsonObject{{"muted", paused}}).toJson(QJsonDocument::Compact);
    perform(url, "POST", body, deviceId, hmacProof, acceptLanguage, {},
            [cb = std::move(cb)](const RawReply& r) {
                models::ScreenStateDto state;
                if (r.reachable) { state = models::ScreenStateDto::fromJson(parseObject(r.body)); }
                state.httpStatus = r.status;
                state.reachable = r.reachable;
                state.pinMismatch = r.pinMismatch;
                cb(state);
            });
}

void HTTPClient::postScreenOverlay(const QString& ip, int port,
                                   const models::ScreenOverlayPostDto& overlay,
                                   const QString& deviceId, const QString& hmacProof, AckCb cb) {
    const QString url = QStringLiteral("https://%1:%2/api/screen/overlay").arg(ip).arg(port);
    const QByteArray body = QJsonDocument(overlay.toJson()).toJson(QJsonDocument::Compact);
    perform(url, "POST", body, deviceId, hmacProof, {}, {},
            [cb = std::move(cb)](const RawReply& r) {
                const auto code = models::SessionResponse::fromJson(parseObject(r.body)).code;
                cb(r.status, r.reachable, code.value_or(QString()));
            });
}

} // namespace dish::net
