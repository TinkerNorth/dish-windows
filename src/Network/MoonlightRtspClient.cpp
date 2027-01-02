// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Network/MoonlightRtspClient.h"

#include "core/moonlight/MoonlightRtsp.h"
#include "core/ports/IClock.h"
#include "source/net/LanSocket.h"

#include <QAbstractSocket>
#include <QByteArray>
#include <QLoggingCategory>
#include <QMetaObject>
#include <QString>
#include <QTcpSocket>
#include <QTimer>

#include <algorithm>
#include <memory>
#include <utility>

namespace dish::net {

Q_LOGGING_CATEGORY(lcMoonlightRtsp, "dish.moonlight.rtsp")

namespace {
namespace ml = dish::moonlight;

// Built per call rather than held as a file-static: a std::pair of std::string with static storage
// duration allocates during static initialization, where a throw has nowhere to go.
//
// GFE's protocol version, as every Moonlight client sends it. A host that sees no version assumes a
// much older client and answers a handshake this one cannot finish.
std::pair<std::string, std::string> clientVersionHeader() { return {"X-GS-ClientVersion", "14"}; }

// The session id is the client's to choose and the host only echoes it, so it is a constant rather
// than anything derived: this is the value the reference clients send.
std::pair<std::string, std::string> sessionHeader() { return {"Session", "DEADBEEFCAFE"}; }

// Line ends spelled out, so a framing bug is readable in a log line.
QString escaped(const QByteArray& raw) {
    constexpr int kRawLogChars = 512;
    return QString::fromUtf8(raw.left(kRawLogChars))
        .replace(QLatin1String("\r"), QLatin1String("\\r"))
        .replace(QLatin1String("\n"), QLatin1String("\\n"));
}

} // namespace

MoonlightRtspClient::MoonlightRtspClient(std::string host, std::uint16_t rtspPort,
                                         const ports::IClock& clock, int requestMs)
    : host_(std::move(host)), rtspPort_(rtspPort), clock_(clock), requestMs_(requestMs) {}

std::optional<ml::RtspResponse>
MoonlightRtspClient::send(const std::string& command, const std::string& target,
                          const std::map<std::string, std::string>& options,
                          const std::string& payload) {
    const int cseq = nextCseq();
    stage_ = command + " (CSeq " + std::to_string(cseq) + ")";

    const std::int64_t deadline = clock_.nowMs() + requestMs_;
    const auto left = [this, deadline] {
        return static_cast<int>(std::max<std::int64_t>(deadline - clock_.nowMs(), 0));
    };

    const std::unique_ptr<QTcpSocket> socket(source::net::lanSocket<QTcpSocket>());
    socket->connectToHost(QString::fromStdString(host_), rtspPort_);
    if (!socket->waitForConnected(left())) {
        qCWarning(lcMoonlightRtsp) << "connect for" << QString::fromStdString(stage_)
                                   << "failed:" << socket->errorString();
        return std::nullopt;
    }

    const QByteArray out =
        QByteArray::fromStdString(ml::buildRtspRequest(command, target, cseq, options, payload));
    qCDebug(lcMoonlightRtsp) << "->" << QString::fromStdString(stage_) << "target"
                             << QString::fromStdString(target) << out.size() << "bytes";
    if (socket->write(out) != out.size() || !socket->waitForBytesWritten(left())) {
        qCWarning(lcMoonlightRtsp)
            << QString::fromStdString(stage_) << "could not be written:" << socket->errorString();
        return std::nullopt;
    }

    // Content-length frames the reply when the host sends one. It does not on
    // DESCRIBE, and since it closes the connection once it has answered, the
    // rest of the stream is the body.
    constexpr auto kMaxBytes = static_cast<qsizetype>(kMaxResponseBytes);
    QByteArray buffer;
    bool oversized = false;
    const auto drain = [&buffer, &socket, &oversized] {
        const qsizetype limit = kMaxBytes + 1 - buffer.size();
        if (limit > 0) { buffer += socket->read(limit); }
        if (buffer.size() > kMaxBytes) {
            oversized = true;
            return true;
        }
        return ml::rtspResponseComplete(buffer.toStdString()) ||
               socket->state() == QAbstractSocket::UnconnectedState;
    };
    bool answered = false;
    int remaining = left();
    while (remaining > 0) {
        if (drain()) {
            answered = true;
            break;
        }
        socket->waitForReadyRead(remaining);
        if (drain()) {
            answered = true;
            break;
        }
        remaining = left();
    }
    if (oversized) {
        qCWarning(lcMoonlightRtsp) << QString::fromStdString(stage_)
                                   << "exceeded maximum response size of" << kMaxBytes << "bytes";
        return std::nullopt;
    }
    if (!answered) {
        qCWarning(lcMoonlightRtsp) << QString::fromStdString(stage_) << "had no whole answer in"
                                   << requestMs_ << "ms, only" << buffer.size() << "bytes";
        return std::nullopt;
    }

    if (buffer.isEmpty()) {
        qCWarning(lcMoonlightRtsp) << "host closed the connection during"
                                   << QString::fromStdString(stage_) << "before answering";
        return std::nullopt;
    }
    auto response = ml::parseRtspResponse(buffer.toStdString());
    if (!response.has_value()) {
        qCWarning(lcMoonlightRtsp)
            << "unparsable reply to" << QString::fromStdString(stage_) << ":" << escaped(buffer);
        return std::nullopt;
    }
    if (response->statusCode < 200 || response->statusCode > 299) {
        qCWarning(lcMoonlightRtsp)
            << "<-" << QString::fromStdString(stage_) << "refused:" << response->statusCode;
        return std::nullopt;
    }
    qCDebug(lcMoonlightRtsp) << "<-" << QString::fromStdString(stage_) << response->statusCode
                             << "with" << static_cast<int>(response->options.size()) << "options,"
                             << static_cast<int>(response->payloads.size()) << "payload lines";
    return response;
}

std::optional<ml::RtspResponse> MoonlightRtspClient::setup(const std::string& streamId) {
    auto response =
        send("SETUP", "streamid=" + streamId,
             {{"Transport", "unicast;X-GS-ClientPort=" + streamId}, {"X-GS-ClientVersion", "14"}});
    if (response.has_value() && !ml::setupServerPort(*response).has_value()) {
        qCWarning(lcMoonlightRtsp)
            << "SETUP" << QString::fromStdString(streamId) << "carried no server_port";
    }
    return response;
}

// The three SETUPs and what their replies say. Only the control port is required: audio and video
// are negotiated because the host expects to be asked, but Dish decodes neither, so a host that
// names no port for them is not a failed handshake.
std::optional<RtspHandshakeResult> MoonlightRtspClient::negotiateStreams() {
    const auto audio = setup("audio");
    if (!audio.has_value()) { return std::nullopt; }
    const auto video = setup("video");
    if (!video.has_value()) { return std::nullopt; }
    const auto control = setup("control");
    if (!control.has_value()) { return std::nullopt; }

    const auto controlPort = ml::setupServerPort(*control);
    if (!controlPort.has_value()) { return std::nullopt; }

    RtspHandshakeResult result;
    result.audioPort = static_cast<std::uint16_t>(ml::setupServerPort(*audio).value_or(0));
    result.videoPort = static_cast<std::uint16_t>(ml::setupServerPort(*video).value_or(0));
    result.controlPort = static_cast<std::uint16_t>(*controlPort);
    result.connectData = ml::setupConnectData(*control).value_or(0);

    // Each stream's ping stands in for the other's when a host names only one, which is what
    // Sunshine does. Both empty is the legacy case the caller warns about.
    result.audioPingPayload = ml::setupPingPayload(*audio);
    result.videoPingPayload = ml::setupPingPayload(*video);
    if (result.videoPingPayload.empty()) { result.videoPingPayload = result.audioPingPayload; }
    if (result.audioPingPayload.empty()) { result.audioPingPayload = result.videoPingPayload; }
    return result;
}

std::optional<RtspHandshakeResult> MoonlightRtspClient::handshake(int width, int height, int fps) {
    const std::string target = "rtsp://" + host_ + ":" + std::to_string(rtspPort_);

    if (!send("OPTIONS", target, {clientVersionHeader()}).has_value()) { return std::nullopt; }
    if (!send("DESCRIBE", target, {clientVersionHeader(), {"Accept", "application/sdp"}})
             .has_value()) {
        return std::nullopt;
    }

    // Not const: it is returned, and a const local cannot be moved out of.
    auto result = negotiateStreams();
    if (!result.has_value()) { return std::nullopt; }

    const std::string sdp = ml::buildAnnounceSdp(width, height, fps);
    if (!send("ANNOUNCE", target, {{"Content-type", "application/sdp"}, sessionHeader()}, sdp)
             .has_value()) {
        return std::nullopt;
    }
    if (!send("PLAY", target, {sessionHeader()}).has_value()) { return std::nullopt; }

    qCInfo(lcMoonlightRtsp) << "negotiated ports on" << QString::fromStdString(host_) << ": control"
                            << result->controlPort << "video" << result->videoPort << "audio"
                            << result->audioPort << "; connect-data" << result->connectData
                            << "; ping payload" << static_cast<int>(result->videoPingPayload.size())
                            << "chars";
    if (result->videoPingPayload.empty()) {
        qCWarning(lcMoonlightRtsp)
            << "host named no ping payload; falling back to the legacy 4-byte media ping";
    }
    return result;
}

std::optional<RtspHandshakeResult>
MoonlightRtspClient::handshake(const ml::AnnounceConfig& config) {
    const std::string target = "rtsp://" + host_ + ":" + std::to_string(rtspPort_);

    if (!send("OPTIONS", target, {clientVersionHeader()}).has_value()) { return std::nullopt; }
    const auto describeResp =
        send("DESCRIBE", target, {clientVersionHeader(), {"Accept", "application/sdp"}});
    if (!describeResp.has_value()) { return std::nullopt; }

    auto result = negotiateStreams();
    if (!result.has_value()) { return std::nullopt; }

    const ml::DescribeEncryption descEnc = ml::parseDescribeEncryption(*describeResp);
    ml::AnnounceConfig negotiatedCfg = config;
    negotiatedCfg.encryptionFlags = ml::negotiateEncryptionFlags(descEnc);
    result->encryptionFlags = negotiatedCfg.encryptionFlags;

    const std::string sdp = ml::buildAnnounceSdp(negotiatedCfg);
    if (!send("ANNOUNCE", target, {{"Content-type", "application/sdp"}, sessionHeader()}, sdp)
             .has_value()) {
        return std::nullopt;
    }
    if (!send("PLAY", target, {sessionHeader()}).has_value()) { return std::nullopt; }

    qCInfo(lcMoonlightRtsp) << "negotiated full stream on" << QString::fromStdString(host_)
                            << ": control" << result->controlPort << "video" << result->videoPort
                            << "audio" << result->audioPort << "codec"
                            << negotiatedCfg.bitStreamFormat << negotiatedCfg.width << "x"
                            << negotiatedCfg.height << "@" << negotiatedCfg.fps << "encFlags"
                            << result->encryptionFlags;
    return result;
}

// ── Async event-driven RTSP handshake (WIN-26) ───────────────────────────────

MoonlightRtspExchange* MoonlightRtspExchange::start(QObject* owner, std::string host,
                                                    std::uint16_t rtspPort, int width, int height,
                                                    int fps, DoneCb done, int requestMs) {
    auto* ex =
        new MoonlightRtspExchange(std::move(host), rtspPort, /*fullMedia=*/false, width, height,
                                  fps, std::nullopt, requestMs, std::move(done), owner);
    // Defer the first step to the event loop so `done` can never fire synchronously before the
    // caller stores the returned pointer (WIN-26).
    QMetaObject::invokeMethod(ex, &MoonlightRtspExchange::beginCurrentStep, Qt::QueuedConnection);
    return ex;
}

MoonlightRtspExchange* MoonlightRtspExchange::start(QObject* owner, std::string host,
                                                    std::uint16_t rtspPort,
                                                    const ml::AnnounceConfig& config, DoneCb done,
                                                    int requestMs) {
    auto* ex = new MoonlightRtspExchange(std::move(host), rtspPort, /*fullMedia=*/true, 0, 0, 0,
                                         config, requestMs, std::move(done), owner);
    QMetaObject::invokeMethod(ex, &MoonlightRtspExchange::beginCurrentStep, Qt::QueuedConnection);
    return ex;
}

MoonlightRtspExchange::MoonlightRtspExchange(std::string host, std::uint16_t rtspPort,
                                             bool fullMedia, int width, int height, int fps,
                                             std::optional<ml::AnnounceConfig> config,
                                             int requestMs, DoneCb done, QObject* parent)
    : QObject(parent), host_(std::move(host)), rtspPort_(rtspPort), fullMedia_(fullMedia),
      width_(width), height_(height), fps_(fps), config_(std::move(config)), requestMs_(requestMs),
      done_(std::move(done)), stepTimer_(new QTimer(this)) {
    stepTimer_->setSingleShot(true);
    QObject::connect(stepTimer_, &QTimer::timeout, this, &MoonlightRtspExchange::onStepTimeout);
}

MoonlightRtspExchange::~MoonlightRtspExchange() {
    finished_ = true;
    done_ = nullptr;
    if (stepTimer_ != nullptr) { stepTimer_->stop(); }
    teardownSocket();
}

void MoonlightRtspExchange::cancel() {
    if (finished_) { return; }
    finished_ = true;
    done_ = nullptr;
    stepTimer_->stop();
    teardownSocket();
    deleteLater();
}

void MoonlightRtspExchange::teardownSocket() {
    if (socket_ == nullptr) { return; }
    QTcpSocket* old = socket_;
    socket_ = nullptr;
    old->disconnect(this);
    old->abort();
    old->deleteLater();
}

void MoonlightRtspExchange::beginCurrentStep() {
    if (finished_) { return; }
    const std::string target = "rtsp://" + host_ + ":" + std::to_string(rtspPort_);
    switch (step_) {
    case Step::Options:
        startRequest("OPTIONS", target, {clientVersionHeader()});
        return;
    case Step::Describe:
        startRequest("DESCRIBE", target, {clientVersionHeader(), {"Accept", "application/sdp"}});
        return;
    case Step::SetupAudio:
        startRequest(
            "SETUP", "streamid=audio",
            {{"Transport", "unicast;X-GS-ClientPort=audio"}, {"X-GS-ClientVersion", "14"}});
        return;
    case Step::SetupVideo:
        startRequest(
            "SETUP", "streamid=video",
            {{"Transport", "unicast;X-GS-ClientPort=video"}, {"X-GS-ClientVersion", "14"}});
        return;
    case Step::SetupControl:
        startRequest(
            "SETUP", "streamid=control",
            {{"Transport", "unicast;X-GS-ClientPort=control"}, {"X-GS-ClientVersion", "14"}});
        return;
    case Step::Announce: {
        std::string sdp;
        if (fullMedia_ && config_.has_value()) {
            ml::AnnounceConfig negotiatedCfg = *config_;
            if (describeResp_.has_value()) {
                const ml::DescribeEncryption descEnc = ml::parseDescribeEncryption(*describeResp_);
                negotiatedCfg.encryptionFlags = ml::negotiateEncryptionFlags(descEnc);
            }
            result_.encryptionFlags = negotiatedCfg.encryptionFlags;
            sdp = ml::buildAnnounceSdp(negotiatedCfg);
        } else {
            sdp = ml::buildAnnounceSdp(width_, height_, fps_);
        }
        startRequest("ANNOUNCE", target, {{"Content-type", "application/sdp"}, sessionHeader()},
                     sdp);
        return;
    }
    case Step::Play:
        startRequest("PLAY", target, {sessionHeader()});
        return;
    }
}

void MoonlightRtspExchange::startRequest(const std::string& command, const std::string& target,
                                         const std::map<std::string, std::string>& options,
                                         const std::string& payload) {
    teardownSocket();
    const int cseq = ++cseq_;
    stage_ = command + " (CSeq " + std::to_string(cseq) + ")";
    outbound_ =
        QByteArray::fromStdString(ml::buildRtspRequest(command, target, cseq, options, payload));
    buffer_.clear();

    qCDebug(lcMoonlightRtsp) << "->" << QString::fromStdString(stage_) << "target"
                             << QString::fromStdString(target) << outbound_.size() << "bytes";

    socket_ = source::net::lanSocket<QTcpSocket>(this);
    QObject::connect(socket_, &QTcpSocket::connected, this,
                     &MoonlightRtspExchange::onSocketConnected);
    QObject::connect(socket_, &QTcpSocket::readyRead, this,
                     &MoonlightRtspExchange::onSocketReadyRead);
    QObject::connect(socket_, &QTcpSocket::disconnected, this,
                     &MoonlightRtspExchange::onSocketDisconnected);
    QObject::connect(
        socket_, &QTcpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError err) {
            if (finished_ || err == QAbstractSocket::RemoteHostClosedError) { return; }
            qCWarning(lcMoonlightRtsp)
                << QString::fromStdString(stage_)
                << "socket error:" << (socket_ != nullptr ? socket_->errorString() : QString());
            failCurrentStep();
        });
    stepTimer_->start(std::max(requestMs_, 1));
    socket_->connectToHost(QString::fromStdString(host_), rtspPort_);
}

void MoonlightRtspExchange::onSocketConnected() {
    if (finished_ || socket_ == nullptr) { return; }
    if (socket_->write(outbound_) != outbound_.size()) {
        qCWarning(lcMoonlightRtsp)
            << QString::fromStdString(stage_) << "could not be written:" << socket_->errorString();
        failCurrentStep();
    }
}

void MoonlightRtspExchange::onSocketReadyRead() { drainResponse(false); }

void MoonlightRtspExchange::onSocketDisconnected() { drainResponse(true); }

void MoonlightRtspExchange::onStepTimeout() {
    if (finished_) { return; }
    qCWarning(lcMoonlightRtsp) << QString::fromStdString(stage_) << "had no whole answer in"
                               << requestMs_ << "ms, only" << buffer_.size() << "bytes";
    failCurrentStep();
}

void MoonlightRtspExchange::drainResponse(bool peerClosed) {
    if (finished_ || socket_ == nullptr) { return; }
    constexpr auto kMaxBytes = static_cast<qsizetype>(MoonlightRtspClient::kMaxResponseBytes);
    const qsizetype limit = kMaxBytes + 1 - buffer_.size();
    if (limit > 0) { buffer_ += socket_->read(limit); }
    if (buffer_.size() > kMaxBytes) {
        qCWarning(lcMoonlightRtsp) << QString::fromStdString(stage_)
                                   << "exceeded maximum response size of" << kMaxBytes << "bytes";
        failCurrentStep();
        return;
    }
    const bool done = ml::rtspResponseComplete(buffer_.toStdString()) || peerClosed ||
                      socket_->state() == QAbstractSocket::UnconnectedState;
    if (!done) { return; }

    stepTimer_->stop();
    teardownSocket();

    if (buffer_.isEmpty()) {
        qCWarning(lcMoonlightRtsp) << "host closed the connection during"
                                   << QString::fromStdString(stage_) << "before answering";
        failCurrentStep();
        return;
    }
    const auto response = ml::parseRtspResponse(buffer_.toStdString());
    if (!response.has_value()) {
        qCWarning(lcMoonlightRtsp)
            << "unparsable reply to" << QString::fromStdString(stage_) << ":" << escaped(buffer_);
        failCurrentStep();
        return;
    }
    if (response->statusCode < 200 || response->statusCode > 299) {
        qCWarning(lcMoonlightRtsp)
            << "<-" << QString::fromStdString(stage_) << "refused:" << response->statusCode;
        failCurrentStep();
        return;
    }
    handleStepResponse(*response);
}

void MoonlightRtspExchange::handleStepResponse(const ml::RtspResponse& response) {
    switch (step_) {
    case Step::Options:
        step_ = Step::Describe;
        beginCurrentStep();
        return;
    case Step::Describe:
        describeResp_ = response;
        step_ = Step::SetupAudio;
        beginCurrentStep();
        return;
    case Step::SetupAudio:
        result_.audioPort = static_cast<std::uint16_t>(ml::setupServerPort(response).value_or(0));
        result_.audioPingPayload = ml::setupPingPayload(response);
        step_ = Step::SetupVideo;
        beginCurrentStep();
        return;
    case Step::SetupVideo:
        result_.videoPort = static_cast<std::uint16_t>(ml::setupServerPort(response).value_or(0));
        result_.videoPingPayload = ml::setupPingPayload(response);
        if (result_.videoPingPayload.empty()) {
            result_.videoPingPayload = result_.audioPingPayload;
        }
        if (result_.audioPingPayload.empty()) {
            result_.audioPingPayload = result_.videoPingPayload;
        }
        step_ = Step::SetupControl;
        beginCurrentStep();
        return;
    case Step::SetupControl: {
        const auto controlPort = ml::setupServerPort(response);
        if (!controlPort.has_value()) {
            qCWarning(lcMoonlightRtsp) << "SETUP control carried no server_port";
            failCurrentStep();
            return;
        }
        result_.controlPort = static_cast<std::uint16_t>(*controlPort);
        result_.connectData = ml::setupConnectData(response).value_or(0);
        step_ = Step::Announce;
        beginCurrentStep();
        return;
    }
    case Step::Announce:
        step_ = Step::Play;
        beginCurrentStep();
        return;
    case Step::Play:
        qCInfo(lcMoonlightRtsp) << "negotiated ports on" << QString::fromStdString(host_)
                                << ": control" << result_.controlPort << "video"
                                << result_.videoPort << "audio" << result_.audioPort
                                << "; connect-data" << result_.connectData << "; ping payload"
                                << static_cast<int>(result_.videoPingPayload.size()) << "chars";
        finish(result_);
        return;
    }
}

void MoonlightRtspExchange::failCurrentStep() { finish(std::nullopt); }

void MoonlightRtspExchange::finish(std::optional<RtspHandshakeResult> result) {
    if (finished_) { return; }
    finished_ = true;
    stepTimer_->stop();
    teardownSocket();
    DoneCb cb = std::move(done_);
    std::string stage = stage_;
    deleteLater();
    if (cb) { cb(std::move(result), std::move(stage)); }
}

} // namespace dish::net
