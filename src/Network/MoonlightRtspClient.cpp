// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Network/MoonlightRtspClient.h"

#include "core/moonlight/MoonlightRtsp.h"
#include "core/ports/IClock.h"
#include "source/net/LanSocket.h"

#include <QByteArray>
#include <QLoggingCategory>
#include <QString>
#include <QTcpSocket>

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
    constexpr qsizetype kMaxBytes = static_cast<qsizetype>(kMaxResponseBytes);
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

} // namespace dish::net
