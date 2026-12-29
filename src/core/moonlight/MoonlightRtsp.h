// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Plaintext RTSP request formatting and response parsing for the Moonlight
// handshake (OPTIONS -> DESCRIBE -> SETUP{audio,video,control} -> ANNOUNCE ->
// PLAY). Message shapes follow rtsp.adoc and the Wolf reference parser; nothing
// is copied from GPL sources.
//
// Pure text in / text out: the socket lives in Network/MoonlightRtspClient. We
// only care about the control stream, so video/audio config is announced at
// minimal settings and the SETUP `server_port` values are the useful output.
//
// Framing lives here too, because a Moonlight host frames a reply two different
// ways: with a Content-length, or by hanging up. rtspResponseComplete answers
// the first case; the caller reads to EOF for the second.

#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dish::moonlight {

// A parsed RTSP response.
struct RtspResponse {
    int statusCode = 0;
    int cseq = 0;
    // Header option lines (key, value) as sent. A list, not a map: a std::map's move allocates
    // under MSVC, which would make this struct's move a function that may throw.
    std::vector<std::pair<std::string, std::string>> options;
    // The last option sent under `name`, exact-case, as the map lookup it replaces found it.
    std::optional<std::string> option(std::string_view name) const {
        for (auto it = options.rbegin(); it != options.rend(); ++it) {
            if (it->first == name) { return it->second; }
        }
        return std::nullopt;
    }
    // Payload lines after the blank line: (key, value) pairs of `key=value` or
    // `a=...` SDP-style attributes.
    std::vector<std::pair<std::string, std::string>> payloads;
};

// Build an RTSP request. `options` are emitted as "Key: value" lines after the
// mandatory "CSeq: n"; `payload`, when non-empty, follows the blank line. Lines
// are CRLF-terminated.
std::string buildRtspRequest(const std::string& command, const std::string& target, int cseq,
                             const std::map<std::string, std::string>& options = {},
                             const std::string& payload = {});

// Parse an RTSP response. nullopt when the message is not a well-formed response
// (no "RTSP/1.0 <code>" status line).
std::optional<RtspResponse> parseRtspResponse(const std::string& text);

// The Content-length a response header block declares, if it declares one. The
// name is matched case-insensitively: hosts spell it both ways.
std::optional<std::size_t> rtspContentLength(const std::string& text);

// Whether `text` already holds a whole response: the header block terminated by
// a blank line, plus the body its Content-length declares. A reply that names no
// Content-length is framed by the host hanging up instead, so this stays false
// for it and the caller must read to end-of-stream.
bool rtspResponseComplete(const std::string& text);

// ServerCodecModeSupport bitmask constants from GameStream/Sunshine/Apollo/Vibepollo.
inline constexpr std::uint32_t kCodecMaskH264 = 0x00000001U;
inline constexpr std::uint32_t kCodecMaskHevc = 0x00000100U;
inline constexpr std::uint32_t kCodecMaskHevcMain10 = 0x00000200U;
inline constexpr std::uint32_t kCodecMaskAv1 = 0x00010000U;
inline constexpr std::uint32_t kCodecMaskAv1Main10 = 0x00020000U;
inline constexpr std::uint32_t kCodecMaskH264_444 = 0x00040000U;
inline constexpr std::uint32_t kCodecMaskHevc444 = 0x00080000U;
inline constexpr std::uint32_t kCodecMaskHevc444_10 = 0x00100000U;
inline constexpr std::uint32_t kCodecMaskAv1_444 = 0x00200000U;
inline constexpr std::uint32_t kCodecMaskAv1_444_10 = 0x00400000U;
inline constexpr std::uint32_t kCodecMaskPyroWaveAny = 0x78000000U;

// Encryption capability flags (x-ss-general.encryptionEnabled).
inline constexpr std::uint32_t kEncControlV2 = 0x01U;
inline constexpr std::uint32_t kEncVideo = 0x02U;
inline constexpr std::uint32_t kEncAudio = 0x04U;

struct DescribeEncryption {
    std::uint32_t supported = 0U;
    std::uint32_t requested = 0U;

    bool operator==(const DescribeEncryption&) const = default;
};

// Parses x-ss-general.encryptionSupported and x-ss-general.encryptionRequested
// from an RTSP DESCRIBE response and computes the mutually supported flags.
DescribeEncryption parseDescribeEncryption(const RtspResponse& response) noexcept;
std::uint32_t negotiateEncryptionFlags(const DescribeEncryption& enc) noexcept;

// Bitstream formats for x-nv-vqos[0].bitStreamFormat.
inline constexpr int kBitStreamH264 = 0;
inline constexpr int kBitStreamHevc = 1;
inline constexpr int kBitStreamAv1 = 2;
inline constexpr int kBitStreamPyroWave = 100;

struct AnnounceConfig {
    int width = 1920;
    int height = 1080;
    int fps = 60;
    // Exact refresh rate * 100 (e.g. 5994, 12000; Apollo double_refresh sends 2x).
    int clientRefreshRateX100 = 6000;
    int bitrateKbps = 20000;
    int packetSize = 1392; // 1392 LAN, 1024 WAN
    int bitStreamFormat = kBitStreamH264;
    bool hdr10 = false;
    bool chroma444 = false;
    int audioChannels = 2; // 2, 6, or 8
    bool enableRefPicInvalidation = true;
    std::uint32_t encryptionFlags = kEncControlV2;
    bool doubleRefresh = false;
};

struct NegotiatedVideoCodec {
    int bitStreamFormat = kBitStreamH264;
    std::string codecName = "h264";
    bool hdr10 = false;
    bool chroma444 = false;
};

// Selects the highest-quality mutually supported video codec from the host's
// ServerCodecModeSupport mask and client hardware capabilities.
NegotiatedVideoCodec selectBestCodecMode(std::uint32_t serverCodecMask, bool clientAv1,
                                         bool clientAv1Hdr10, bool clientHevc, bool clientHevcHdr10,
                                         bool client444, bool wantHdr10, bool want444,
                                         std::string_view preferredCodec = "auto");

// Returns the GameStream surroundAudioInfo value for 2, 6, or 8 channels:
//   2.0 Stereo: (0x3 << 16) | 2 = 196610
//   5.1:        (0x3F << 16) | 6 = 4128774
//   7.1:        (0x63F << 16) | 8 = 104792072
std::uint32_t surroundAudioInfoFor(int channels) noexcept;
std::uint32_t surroundChannelMaskFor(int channels) noexcept;

// Full streaming ANNOUNCE SDP builder negotiating real resolution, FPS,
// codec, HDR10, 4:4:4, surround audio, bitrate, MTU, and encryption.
std::string buildAnnounceSdp(const AnnounceConfig& config);

// Legacy minimal ANNOUNCE builder preserved for controller-only tests.
std::string buildAnnounceSdp(int width, int height, int fps);

// Extract the numeric `server_port=N` from a SETUP response's Transport option.
// nullopt when absent or unparseable.
std::optional<int> serverPortFromTransport(const std::string& transportValue);

// Convenience over the two above: the server_port from a SETUP response.
std::optional<int> setupServerPort(const RtspResponse& response);

// The X-SS-Connect-Data value (the ENet connect secret) from a control SETUP
// response, when the host supplies it. nullopt otherwise.
//
// READ WIDE, THEN NARROW. The token is unsigned 32-bit and a real host's
// routinely sits above INT32_MAX (4270471497 came off a live Sunshine host), so
// a signed parse yields nothing and the control stream connects with a token of
// zero. Parsed as 64-bit and narrowed to the 32 bits ENet puts on the wire.
std::optional<std::uint32_t> setupConnectData(const RtspResponse& response);

// The X-SS-Ping-Payload from an audio or video SETUP response: the host's
// per-session media-ping secret. It LOOKS like hex but is 16 printable ASCII
// bytes that go back verbatim inside the SS_PING datagram; hex-decoding it
// produces a length the host silently drops. Empty when the host named none.
std::string setupPingPayload(const RtspResponse& response);

} // namespace dish::moonlight
