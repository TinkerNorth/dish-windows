// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/http/HttpExchange.h"

#include "source/net/LanSocket.h"

#include <QAbstractSocket>
#include <QMetaObject>
#include <QObject>
#include <QSslCertificate>
#include <QSslSocket>
#include <QTimer>

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

namespace dish::http {
namespace {

constexpr std::size_t kMaxHeaderOverheadBytes = std::size_t{64} * 1024U;

std::string_view viewOf(const QByteArray& bytes) {
    return {bytes.constData(), static_cast<std::size_t>(bytes.size())};
}

// The origin form, "/path?query", encoded the way QNetworkAccessManager encoded it.
std::string targetOf(const QUrl& url) {
    const QUrl::FormattingOptions originForm = QUrl::RemoveScheme | QUrl::RemoveAuthority |
                                               QUrl::RemoveFragment | QUrl::NormalizePathSegments;
    return url.toEncoded(originForm).toStdString();
}

quint16 portOf(const QUrl& url) { return static_cast<quint16>(url.port()); }

class Exchange : public QObject {
  public:
    Exchange(HttpRequest request, PeerCheck peerCheck, HttpDone done, QObject* owner);

    void start();

  private:
    void dialPlain();
    void dialEncrypted(const QSslConfiguration& tls);
    void onEncrypted();
    void send();
    void onReadyRead();
    void onDisconnected();
    void onError(QAbstractSocket::SocketError error);
    void onDeadline();
    bool drainSocketBounded();
    void readResponse(bool peerClosed);
    void fail(reducer::TransportFailure failure, const QString& error);
    void finish(HttpResult result);
    void deliver();

    HttpRequest request_;
    PeerCheck peerCheck_;
    HttpDone done_;
    QSslSocket* socket_;
    QTimer* deadline_;
    QByteArray received_;
    HttpResult result_;
};

Exchange::Exchange(HttpRequest request, PeerCheck peerCheck, HttpDone done, QObject* owner)
    : QObject(owner), request_(std::move(request)), peerCheck_(std::move(peerCheck)),
      done_(std::move(done)), socket_(source::net::lanSocket<QSslSocket>(this)),
      deadline_(new QTimer(this)) {
    setObjectName(request_.url.toString(QUrl::FullyEncoded));
    deadline_->setSingleShot(true);
    QObject::connect(deadline_, &QTimer::timeout, this, &Exchange::onDeadline);
    QObject::connect(socket_, &QSslSocket::readyRead, this, &Exchange::onReadyRead);
    QObject::connect(socket_, &QSslSocket::disconnected, this, &Exchange::onDisconnected);
    QObject::connect(socket_, &QSslSocket::errorOccurred, this, &Exchange::onError);
}

void Exchange::start() {
    const bool hasDeadline = request_.timeoutMs > 0;
    if (hasDeadline) { deadline_->start(request_.timeoutMs); }
    if (request_.tls.has_value()) {
        dialEncrypted(*request_.tls);
        return;
    }
    dialPlain();
}

void Exchange::dialPlain() {
    QObject::connect(socket_, &QSslSocket::connected, this, &Exchange::send);
    socket_->connectToHost(request_.url.host(), portOf(request_.url));
}

// Every caller's configuration turns peer verification off, the certificates being self-signed,
// so no certificate error stops the handshake; trust is the pin onEncrypted checks.
void Exchange::dialEncrypted(const QSslConfiguration& tls) {
    QObject::connect(socket_, &QSslSocket::encrypted, this, &Exchange::onEncrypted);
    socket_->setSslConfiguration(tls);
    socket_->connectToHostEncrypted(request_.url.host(), portOf(request_.url));
}

// The first moment the peer's certificate can be checked, and still before a byte of the request,
// secrets included, has been written.
void Exchange::onEncrypted() {
    const bool trusted = !peerCheck_ || peerCheck_(socket_->peerCertificate().toDer());
    if (!trusted) {
        fail(reducer::TransportFailure::Aborted,
             QStringLiteral("the peer certificate was refused"));
        return;
    }
    send();
}

void Exchange::send() {
    const std::string bytes =
        wire::formatHttpRequest(viewOf(request_.method), targetOf(request_.url),
                                request_.url.authority(QUrl::FullyEncoded).toStdString(),
                                request_.headers, viewOf(request_.body));
    socket_->write(bytes.data(), static_cast<qint64>(bytes.size()));
}

bool Exchange::drainSocketBounded() {
    if (request_.maxResponseBytes == 0U) {
        received_.append(socket_->readAll());
        return true;
    }
    const std::size_t maxWire = request_.maxResponseBytes + kMaxHeaderOverheadBytes;
    const auto current = static_cast<std::size_t>(received_.size());
    if (current > maxWire) {
        fail(reducer::TransportFailure::Other,
             QStringLiteral("the answer exceeded the size limit"));
        return false;
    }
    const auto budget = static_cast<qint64>((maxWire - current) + 1U);
    received_.append(socket_->read(budget));
    if (static_cast<std::size_t>(received_.size()) > maxWire) {
        fail(reducer::TransportFailure::Other,
             QStringLiteral("the answer exceeded the size limit"));
        return false;
    }
    return true;
}

void Exchange::onReadyRead() {
    if (!drainSocketBounded()) { return; }
    readResponse(false);
}

void Exchange::onDisconnected() {
    if (!drainSocketBounded()) { return; }
    readResponse(true);
}

// A peer that hangs up is judged by what it sent before it did, in onDisconnected: that is how a
// body with no declared length ends.
void Exchange::onError(QAbstractSocket::SocketError error) {
    if (error == QAbstractSocket::RemoteHostClosedError) { return; }
    fail(transportFailureOf(error), socket_->errorString());
}

void Exchange::onDeadline() {
    fail(reducer::TransportFailure::TimedOut,
         QStringLiteral("no answer within %1 ms").arg(request_.timeoutMs));
}

void Exchange::readResponse(bool peerClosed) {
    wire::HttpParse parse =
        wire::parseHttpResponse(viewOf(received_), peerClosed, request_.maxResponseBytes);
    switch (parse.state) {
    case wire::HttpParse::State::Incomplete:
        return;
    case wire::HttpParse::State::Malformed:
        fail(reducer::TransportFailure::Other,
             QStringLiteral("the answer was not a whole HTTP response"));
        return;
    case wire::HttpParse::State::TooLarge:
        fail(reducer::TransportFailure::Other,
             QStringLiteral("the answer exceeded the size limit"));
        return;
    case wire::HttpParse::State::Complete:
        finish(HttpResult{std::move(parse.response), reducer::TransportFailure::None, QString()});
        return;
    }
}

void Exchange::fail(reducer::TransportFailure failure, const QString& error) {
    finish(HttpResult{wire::HttpResponse{}, failure, error});
}

// The socket stops talking to this the moment the outcome is settled, so nothing can arrive after
// it; the socket is closed, and the outcome handed over, from the event loop rather than from
// inside one of the socket's own signals.
void Exchange::finish(HttpResult result) {
    deadline_->stop();
    socket_->disconnect(this);
    result_ = std::move(result);
    QMetaObject::invokeMethod(this, &Exchange::deliver, Qt::QueuedConnection);
}

// `done` goes last and nothing of this is touched after it: it may destroy the owner, and this
// with it.
void Exchange::deliver() {
    socket_->abort();
    const HttpDone done = std::move(done_);
    const HttpResult result = std::move(result_);
    deleteLater();
    done(result);
}

} // namespace

void exchangeHttp(QObject* owner, HttpRequest request, PeerCheck peerCheck, HttpDone done) {
    auto* exchange = new Exchange(std::move(request), std::move(peerCheck), std::move(done), owner);
    exchange->start();
}

// Every socket error is named, so a new one is a decision rather than a default. Only a refusal and
// a failed handshake are causes a user can act on; the rest are the ways a dial comes to nothing.
reducer::TransportFailure transportFailureOf(QAbstractSocket::SocketError error) {
    switch (error) {
    case QAbstractSocket::ConnectionRefusedError:
        return reducer::TransportFailure::Refused;
    case QAbstractSocket::SslHandshakeFailedError:
        return reducer::TransportFailure::Tls;
    case QAbstractSocket::RemoteHostClosedError:
    case QAbstractSocket::HostNotFoundError:
    case QAbstractSocket::SocketAccessError:
    case QAbstractSocket::SocketResourceError:
    case QAbstractSocket::SocketTimeoutError:
    case QAbstractSocket::DatagramTooLargeError:
    case QAbstractSocket::NetworkError:
    case QAbstractSocket::AddressInUseError:
    case QAbstractSocket::SocketAddressNotAvailableError:
    case QAbstractSocket::UnsupportedSocketOperationError:
    case QAbstractSocket::UnfinishedSocketOperationError:
    case QAbstractSocket::ProxyAuthenticationRequiredError:
    case QAbstractSocket::ProxyConnectionRefusedError:
    case QAbstractSocket::ProxyConnectionClosedError:
    case QAbstractSocket::ProxyConnectionTimeoutError:
    case QAbstractSocket::ProxyNotFoundError:
    case QAbstractSocket::ProxyProtocolError:
    case QAbstractSocket::OperationError:
    case QAbstractSocket::SslInternalError:
    case QAbstractSocket::SslInvalidUserDataError:
    case QAbstractSocket::TemporaryError:
    case QAbstractSocket::UnknownSocketError:
        break;
    }
    return reducer::TransportFailure::Unreachable;
}

} // namespace dish::http
