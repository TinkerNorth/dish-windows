// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Network/MoonlightHttpClient.h"

#include "source/http/HttpTransport.h"

#include <QLoggingCategory>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslSocket>
#include <QUrl>
#include <QUrlQuery>
#include <QXmlStreamReader>

#include <algorithm>
#include <utility>

namespace dish::net {

Q_LOGGING_CATEGORY(lcMoonlightHttp, "dish.moonlight.http")

MoonlightHttpClient::MoonlightHttpClient(QObject* parent)
    : QObject(parent), transport_(new http::HttpTransport(this)) {}

MoonlightHttpClient::~MoonlightHttpClient() = default;

QString buildMoonlightQuery(const std::map<QString, QString>& query) {
    QUrlQuery q;
    for (const auto& [key, value] : query) { q.addQueryItem(key, value); }
    return q.toString(QUrl::FullyEncoded);
}

MoonlightXmlResponse parseMoonlightXml(const QByteArray& body, int httpStatus) {
    MoonlightXmlResponse resp;
    resp.statusCode = httpStatus;
    resp.rawBody = body;
    QXmlStreamReader xml(body);
    QString currentTag;
    QString currentText;
    bool sawRoot = false;
    while (!xml.atEnd()) {
        const auto token = xml.readNext();
        if (token == QXmlStreamReader::StartElement) {
            if (xml.name() == QLatin1String("root")) {
                sawRoot = true;
                const auto attrs = xml.attributes();
                if (attrs.hasAttribute(QStringLiteral("status_code"))) {
                    resp.statusCode = attrs.value(QStringLiteral("status_code")).toInt();
                }
                resp.statusMessage = attrs.value(QStringLiteral("status_message")).toString();
            } else {
                currentTag = xml.name().toString();
                currentText.clear();
            }
        } else if (token == QXmlStreamReader::Characters && !currentTag.isEmpty()) {
            currentText += xml.text();
        } else if (token == QXmlStreamReader::EndElement) {
            if (!currentTag.isEmpty() && !currentText.trimmed().isEmpty()) {
                resp.values[currentTag] = currentText;
            }
            currentTag.clear();
            currentText.clear();
        }
    }
    resp.resumeAvailable = resp.value(QStringLiteral("resume")) == QLatin1String("1");
    resp.xmlValid = sawRoot && !xml.hasError();
    if (httpStatus >= 200 && httpStatus <= 299 && !body.isEmpty() && !resp.xmlValid) {
        resp.reachable = false;
        resp.statusCode = 0;
        resp.values.clear();
        return resp;
    }
    if (!xml.hasError()) { resp.reachable = true; }
    return resp;
}

moonlight::ServerInfoMetadata serverInfoMetadataFrom(const MoonlightXmlResponse& resp) {
    moonlight::ServerInfoMetadata m{};
    const auto field = [&resp](const char* tag) {
        return resp.value(QLatin1String(tag)).toStdString();
    };
    m.hostname = field("hostname");
    m.uniqueId = field("uniqueid");
    m.appVersion = field("appversion");
    m.gfeVersion = field("GfeVersion");
    m.macAddress = field("mac");
    m.serverSoftware = field("ServerSoftware");
    m.codecModeSupport = moonlight::detail::parseU32(field("ServerCodecModeSupport"), 0U);
    m.httpsPort = static_cast<int>(moonlight::detail::parseU32(field("HttpsPort"), 47984U));

    const std::string permStr = field("Permission");
    if (!permStr.empty()) {
        m.hasPermissionTag = true;
        m.permissionMask = moonlight::detail::parseU32(permStr, 0U);
    }

    const QByteArray lower = resp.rawBody.toLower();
    const auto has = [&lower](const char* token) { return lower.contains(token); };
    m.isVibepolloMarker = has("vibepollo") || has("pyrowave");
    m.isApolloMarker = has("apollo") || has("sudovda") || has("otppair") || m.hasPermissionTag;
    m.isPunktfunkGameStream = has("punktfunk");
    m.isWolfMarker = has("wolf");

    m.supportsOtpPairing = m.isApolloMarker || m.isVibepolloMarker || has("otppair");
    m.supportsVirtualDisplay =
        m.isApolloMarker || m.isVibepolloMarker || has("virtualdisplay") || has("sudovda");
    m.supportsDoubleRefresh = m.isApolloMarker || m.isVibepolloMarker || has("double_refresh");
    m.supportsClipboard = m.isApolloMarker || m.isVibepolloMarker || has("clipboard");
    m.supportsPyroWave = (m.codecModeSupport & 0x78000000U) != 0U || has("pyrowave");
    m.supportsVrr1000Hz = m.isVibepolloMarker || has("vrr");

    const std::string maxPads = field("MaxControllers");
    if (!maxPads.empty()) {
        m.maxControllers =
            std::clamp(static_cast<int>(moonlight::detail::parseU32(maxPads, 4U)), 1, 16);
    } else if (m.isApolloMarker || m.isVibepolloMarker || m.appVersion.rfind("7.1.431", 0) == 0U) {
        m.maxControllers = 16;
    }
    return m;
}

QList<MoonlightApp> parseMoonlightAppList(const QByteArray& body) {
    QList<MoonlightApp> apps;
    QXmlStreamReader xml(body);
    MoonlightApp current;
    bool inApp = false;
    QString leaf;
    while (!xml.atEnd()) {
        const auto token = xml.readNext();
        if (token == QXmlStreamReader::StartElement) {
            if (xml.name() == QLatin1String("App")) {
                inApp = true;
                current = MoonlightApp{};
            } else if (inApp) {
                leaf = xml.name().toString();
            }
        } else if (token == QXmlStreamReader::Characters && inApp && !leaf.isEmpty() &&
                   !xml.isWhitespace()) {
            if (leaf == QLatin1String("ID")) {
                current.id = xml.text().toString();
            } else if (leaf == QLatin1String("AppTitle")) {
                current.title = xml.text().toString();
            } else if (leaf == QLatin1String("IsHdrSupported")) {
                const QString v = xml.text().toString().trimmed();
                current.hdrSupported = (v == QLatin1String("1") ||
                                        v.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0);
            }
        } else if (token == QXmlStreamReader::EndElement) {
            if (xml.name() == QLatin1String("App")) {
                inApp = false;
                if (!current.id.isEmpty()) { apps.append(current); }
            }
            leaf.clear();
        }
    }
    return apps;
}

namespace {

QString formatUrlAuthorityHost(const QString& host) {
    if (host.contains(QLatin1Char(':')) && !host.startsWith(QLatin1Char('['))) {
        return QStringLiteral("[%1]").arg(host);
    }
    return host;
}

} // namespace

void MoonlightHttpClient::getHttp(const QString& host, int httpPort, const QString& path,
                                  const std::map<QString, QString>& query, int timeoutMs,
                                  ResponseCb cb) {
    QString url =
        QStringLiteral("http://%1:%2%3").arg(formatUrlAuthorityHost(host)).arg(httpPort).arg(path);
    const QString qs = buildMoonlightQuery(query);
    if (!qs.isEmpty()) { url += QLatin1Char('?') + qs; }
    perform(url, /*https=*/false, pinVerifier_, timeoutMs, std::move(cb));
}

void MoonlightHttpClient::getHttps(const QString& host, int httpsPort, const QString& path,
                                   const std::map<QString, QString>& query, int timeoutMs,
                                   ResponseCb cb) {
    QString url = QStringLiteral("https://%1:%2%3")
                      .arg(formatUrlAuthorityHost(host))
                      .arg(httpsPort)
                      .arg(path);
    const QString qs = buildMoonlightQuery(query);
    if (!qs.isEmpty()) { url += QLatin1Char('?') + qs; }
    perform(url, /*https=*/true, pinVerifier_, timeoutMs, std::move(cb));
}

namespace {

// Self-signed host cert, so trust comes from the TOFU pin rather than a CA. Never offer a ticket,
// never share a session between sockets, never persist one: see the header. A resumed handshake is
// the one thing a Moonlight host will not survive.
QSslConfiguration sslConfigFor(const std::optional<moonlight::Identity>& identity) {
    QSslConfiguration ssl = QSslConfiguration::defaultConfiguration();
    ssl.setPeerVerifyMode(QSslSocket::VerifyNone);
    ssl.setSslOption(QSsl::SslOptionDisableSessionTickets, true);
    ssl.setSslOption(QSsl::SslOptionDisableSessionSharing, true);
    ssl.setSslOption(QSsl::SslOptionDisableSessionPersistence, true);
    ssl.setSessionTicket(QByteArray());
    if (identity.has_value()) {
        const QSslCertificate cert(QByteArray::fromStdString(identity->certPem), QSsl::Pem);
        const QSslKey key(QByteArray::fromStdString(identity->privateKeyPem), QSsl::Rsa, QSsl::Pem);
        if (!cert.isNull()) { ssl.setLocalCertificate(cert); }
        if (!key.isNull()) { ssl.setPrivateKey(key); }
    }
    return ssl;
}

MoonlightXmlResponse unanswered(const http::HttpResult& result, const QString& path) {
    qCWarning(lcMoonlightHttp) << path << "unreachable:" << result.error;
    return {};
}

// A host says no in the body as often as in the status line, so an answer is read whatever the
// status line says, and only the body's own status_code outranks it.
MoonlightXmlResponse answered(const http::HttpResult& result, const QString& path) {
    const int httpStatus = result.response.status;
    const QByteArray body = QByteArray::fromStdString(result.response.body);
    MoonlightXmlResponse resp = parseMoonlightXml(body, httpStatus);
    resp.reachable = true;
    resp.httpStatus = httpStatus;
    // A 2xx reply with a non-empty truncated or malformed XML body must never appear ok()
    // or carry partial tags (X-13); callers gate on `r.reachable && r.ok()`.
    if (httpStatus >= 200 && httpStatus <= 299 && !body.isEmpty() && !resp.xmlValid) {
        resp.statusCode = 0;
        resp.values.clear();
        qCWarning(lcMoonlightHttp)
            << path << "truncated or malformed XML body (http" << httpStatus << ")";
        return resp;
    }
    if (resp.ok()) {
        qCDebug(lcMoonlightHttp) << path << "answered" << resp.statusCode;
    } else {
        qCWarning(lcMoonlightHttp)
            << path << "refused:" << resp.statusCode << resp.statusMessage << "http" << httpStatus
            << "resume available:" << resp.resumeAvailable;
    }
    return resp;
}

// reachable is the distinction that matters to every caller: a host that answered, whatever it
// said, is a different thing from one that did not answer at all.
MoonlightXmlResponse readReply(const http::HttpResult& result, const QString& path) {
    const bool anythingAnswered = result.response.status != 0;
    return anythingAnswered ? answered(result, path) : unanswered(result, path);
}

void handOver(const QString& path, const MoonlightHttpClient::ResponseCb& cb,
              const http::HttpResult& result) {
    const MoonlightXmlResponse resp = readReply(result, path);
    if (cb) { cb(resp); }
}

} // namespace

// The pin is checked on `encrypted`, the last moment before any request bytes go out, so a host
// whose certificate changed never sees the request at all. The verifier is the one in force when
// the call was made: a store detaches it with calls still in flight. Every call names its own
// deadline, because only the caller knows whether it waits on a host or on a human.
void MoonlightHttpClient::getHttpsTrusting(const QString& host, int httpsPort, const QString& path,
                                           const std::map<QString, QString>& query,
                                           QByteArray certDer, int timeoutMs, ResponseCb cb) {
    QString url = QStringLiteral("https://%1:%2%3")
                      .arg(formatUrlAuthorityHost(host))
                      .arg(httpsPort)
                      .arg(path);
    const QString qs = buildMoonlightQuery(query);
    if (!qs.isEmpty()) { url += QLatin1Char('?') + qs; }
    perform(
        url, /*https=*/true,
        [trusted = std::move(certDer)](const QString&, const QByteArray& der) {
            return der == trusted;
        },
        timeoutMs, std::move(cb));
}

void MoonlightHttpClient::getHttpsBinary(const QString& host, int httpsPort, const QString& path,
                                         const std::map<QString, QString>& query, int timeoutMs,
                                         BinaryCb cb) {
    QString url = QStringLiteral("https://%1:%2%3")
                      .arg(formatUrlAuthorityHost(host))
                      .arg(httpsPort)
                      .arg(path);
    const QString qs = buildMoonlightQuery(query);
    if (!qs.isEmpty()) { url += QLatin1Char('?') + qs; }

    http::HttpRequest request;
    request.url = QUrl(url);
    request.method = QByteArrayLiteral("GET");
    request.timeoutMs = timeoutMs;
    request.tls = sslConfigFor(identity_);
    http::PeerCheck peerCheck;
    if (pinVerifier_) {
        peerCheck = [verifier = pinVerifier_, h = request.url.host()](const QByteArray& der) {
            return verifier(h, der);
        };
    }
    transport_->exchange(std::move(request), std::move(peerCheck),
                         [cb = std::move(cb)](const http::HttpResult& result) {
                             if (!cb) { return; }
                             const int status = result.response.status;
                             const bool reachable = status != 0;
                             const QByteArray body =
                                 reachable ? QByteArray::fromStdString(result.response.body)
                                           : QByteArray{};
                             cb(status, reachable, body);
                         });
}

void MoonlightHttpClient::perform(const QString& url, bool https, const PinVerifier& verifier,
                                  int timeoutMs, ResponseCb cb) {
    http::HttpRequest request;
    request.url = QUrl(url);
    request.method = QByteArrayLiteral("GET");
    request.timeoutMs = timeoutMs;
    request.tls = https ? std::optional(sslConfigFor(identity_)) : std::nullopt;
    http::PeerCheck peerCheck;
    if (verifier) {
        peerCheck = [verifier, host = request.url.host()](const QByteArray& der) {
            return verifier(host, der);
        };
    }
    const QString path = request.url.path();
    transport_->exchange(
        std::move(request), std::move(peerCheck),
        [path, cb = std::move(cb)](const http::HttpResult& result) { handOver(path, cb, result); });
}

} // namespace dish::net
