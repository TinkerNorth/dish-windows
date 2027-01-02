// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Synchronous plaintext RTSP client for the Moonlight handshake. Runs the
// OPTIONS -> DESCRIBE -> SETUP{audio,video,control} -> ANNOUNCE -> PLAY sequence
// against the host's RTSP port, negotiating the video/audio/control ports (we
// discard media; only the control port, the connect token and the media ping
// payload matter).
//
// ONE CONNECTION PER MESSAGE, and it has to be. A Moonlight host answers exactly
// one RTSP message per TCP connection and then hangs up on its own; a second
// message written into that socket is never seen at all. Measured against a live
// Sunshine host, reusing the socket cost the whole stream setup, which failed at
// DESCRIBE with the host already gone. So each request opens its own socket and
// closes it.
//
// The reply is framed by that hang-up as much as by Content-length: the DESCRIBE
// answer carries no length header and is terminated by the close, so a reply
// without one is read to end-of-stream.
//
// Blocking by design: MoonlightSession drives it from a worker thread, off the
// GUI loop. The message formatting/parsing/framing is the pure
// core/moonlight/Rtsp code; this only owns the sockets and the CSeq counter.

#pragma once

#include "core/moonlight/MoonlightRtsp.h"

#include <QByteArray>
#include <QObject>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>

class QTcpSocket;
class QTimer;

namespace dish::ports {
class IClock;
} // namespace dish::ports

namespace dish::net {

// The useful outcome of a successful handshake.
struct RtspHandshakeResult {
    std::uint16_t controlPort = 0;
    std::uint16_t videoPort = 0;
    std::uint16_t audioPort = 0;
    std::uint32_t connectData = 0; // ENet secret from the control SETUP, 0 if none
    // X-SS-Ping-Payload from the video/audio SETUP responses (16 chars when the
    // host supports the session-id extension, empty otherwise). The RTP client
    // ping carries it so the host can match the datagram to this session.
    std::string videoPingPayload;
    std::string audioPingPayload;
    // Negotiated x-ss-general.encryptionEnabled mask (kEncControlV2 | kEncVideo | kEncAudio).
    std::uint32_t encryptionFlags = 0x01U;
};

class MoonlightRtspClient {
  public:
    // What one request may take in all: the dial, the question and every piece of the answer.
    static constexpr int kRequestMs = 5000;
    // Upper bound on one RTSP response so a misbehaving host cannot grow the buffer unboundedly.
    static constexpr std::size_t kMaxResponseBytes = std::size_t{64} * std::size_t{1024};

    // `clock` must outlive the client.
    MoonlightRtspClient(std::string host, std::uint16_t rtspPort, const ports::IClock& clock,
                        int requestMs = kRequestMs);

    // Runs the full handshake. The display mode rides the ANNOUNCE SDP. Returns
    // the negotiated ports on success, nullopt on the first step that fails.
    std::optional<RtspHandshakeResult> handshake(int width, int height, int fps);
    std::optional<RtspHandshakeResult> handshake(const moonlight::AnnounceConfig& config);

    // The step the handshake died on, as it appears in the log ("SETUP
    // (CSeq 4)"). A host that hangs up mid-handshake reaches us as a bare write
    // or read failure with no reply attached, so the step is the only thing that
    // identifies it.
    const std::string& lastStage() const { return stage_; }

  private:
    // One request over one socket: connect, ask, read the answer, close.
    std::optional<moonlight::RtspResponse> send(const std::string& command,
                                                const std::string& target,
                                                const std::map<std::string, std::string>& options,
                                                const std::string& payload = {});
    std::optional<moonlight::RtspResponse> setup(const std::string& streamId);

    // The three SETUP exchanges, read into the result the caller returns.
    std::optional<RtspHandshakeResult> negotiateStreams();
    int nextCseq() { return ++cseq_; }

    std::string host_;
    std::uint16_t rtspPort_;
    const ports::IClock& clock_;
    int requestMs_;
    int cseq_ = 0;
    std::string stage_ = "connect";
};

// Non-blocking, event-driven RTSP handshake (WIN-26). Runs the exact same
// 7-step OPTIONS..PLAY exchange as MoonlightRtspClient on the caller's Qt
// event loop without spawning a blocking worker thread. cancel() or destroying
// the owner aborts the active socket immediately in 0 ms and suppresses `done`.
class MoonlightRtspExchange final : public QObject {
    Q_OBJECT
  public:
    using DoneCb =
        std::function<void(std::optional<RtspHandshakeResult> result, std::string failedStage)>;

    // Pad-only mode (width, height, fps).
    static MoonlightRtspExchange* start(QObject* owner, std::string host, std::uint16_t rtspPort,
                                        int width, int height, int fps, DoneCb done,
                                        int requestMs = MoonlightRtspClient::kRequestMs);
    // Full-media mode (negotiated AnnounceConfig).
    static MoonlightRtspExchange* start(QObject* owner, std::string host, std::uint16_t rtspPort,
                                        const moonlight::AnnounceConfig& config, DoneCb done,
                                        int requestMs = MoonlightRtspClient::kRequestMs);

    ~MoonlightRtspExchange() override;

    // Immediately aborts any in-flight TCP exchange and suppresses the callback.
    void cancel();

  private:
    enum class Step : std::uint8_t {
        Options,
        Describe,
        SetupAudio,
        SetupVideo,
        SetupControl,
        Announce,
        Play,
    };

    MoonlightRtspExchange(std::string host, std::uint16_t rtspPort, bool fullMedia, int width,
                          int height, int fps, std::optional<moonlight::AnnounceConfig> config,
                          int requestMs, DoneCb done, QObject* parent);

    void beginCurrentStep();
    void startRequest(const std::string& command, const std::string& target,
                      const std::map<std::string, std::string>& options,
                      const std::string& payload = {});
    void teardownSocket();
    void onSocketConnected();
    void onSocketReadyRead();
    void onSocketDisconnected();
    void onStepTimeout();
    void drainResponse(bool peerClosed);
    void handleStepResponse(const moonlight::RtspResponse& response);
    void failCurrentStep();
    void finish(std::optional<RtspHandshakeResult> result);

    std::string host_;
    std::uint16_t rtspPort_ = 0;
    bool fullMedia_ = false;
    int width_ = 0;
    int height_ = 0;
    int fps_ = 0;
    std::optional<moonlight::AnnounceConfig> config_;
    int requestMs_ = MoonlightRtspClient::kRequestMs;
    DoneCb done_;

    Step step_ = Step::Options;
    int cseq_ = 0;
    std::string stage_ = "connect";
    bool finished_ = false;

    QTcpSocket* socket_ = nullptr;
    QTimer* stepTimer_ = nullptr;
    QByteArray outbound_;
    QByteArray buffer_;

    std::optional<moonlight::RtspResponse> describeResp_;
    RtspHandshakeResult result_{};
};

} // namespace dish::net
