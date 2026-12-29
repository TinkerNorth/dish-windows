// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/moonlight/MoonlightRtsp.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <sstream>
#include <system_error>

namespace dish::moonlight {

namespace {

std::string trim(const std::string& s) {
    std::size_t b = 0;
    std::size_t e = s.size();
    while (b < e && (std::isspace(static_cast<unsigned char>(s[b])) != 0)) { ++b; }
    while (e > b && (std::isspace(static_cast<unsigned char>(s[e - 1])) != 0)) { --e; }
    return s.substr(b, e - b);
}

// Split into lines, tolerating both CRLF and bare LF.
std::vector<std::string> splitLines(const std::string& text) {
    std::vector<std::string> lines;
    std::string cur;
    for (char ch : text) {
        if (ch == '\n') {
            if (!cur.empty() && cur.back() == '\r') { cur.pop_back(); }
            lines.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(ch);
        }
    }
    lines.push_back(cur);
    return lines;
}

std::string lowered(const std::string& s) {
    std::string out = s;
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

// Offset of the first byte after the header block's terminating blank line, or
// npos while the block is still incomplete. Both CRLFCRLF and LFLF are accepted
// because hosts differ on line endings.
std::size_t headerEnd(const std::string& text) {
    const auto crlf = text.find("\r\n\r\n");
    const auto lf = text.find("\n\n");
    if (crlf != std::string::npos && (lf == std::string::npos || crlf + 4 <= lf + 2)) {
        return crlf + 4;
    }
    if (lf != std::string::npos) { return lf + 2; }
    return std::string::npos;
}

} // namespace

std::string buildRtspRequest(const std::string& command, const std::string& target, int cseq,
                             const std::map<std::string, std::string>& options,
                             const std::string& payload) {
    std::ostringstream os;
    os << command << ' ' << target << " RTSP/1.0\r\n";
    os << "CSeq: " << cseq << "\r\n";
    for (const auto& [key, value] : options) { os << key << ": " << value << "\r\n"; }
    if (!payload.empty()) {
        os << "Content-length: " << payload.size() << "\r\n";
        os << "\r\n";
        os << payload;
    } else {
        os << "\r\n";
    }
    return os.str();
}

// One pass over one message, status line then headers then payload; the cursor is the state,
// and a function per section would hand it back and forth.
std::optional<RtspResponse> parseRtspResponse(const std::string& text) {
    const auto lines = splitLines(text);
    if (lines.empty()) { return std::nullopt; }

    RtspResponse resp;
    // Status line: "RTSP/1.0 200 OK".
    {
        std::istringstream ss(lines.front());
        std::string proto;
        ss >> proto;
        if (proto.rfind("RTSP", 0) != 0) { return std::nullopt; }
        if (!(ss >> resp.statusCode)) { return std::nullopt; }
    }

    std::size_t i = 1;
    bool inPayload = false;
    for (; i < lines.size(); ++i) {
        const std::string& line = lines[i];
        if (!inPayload) {
            if (line.empty()) {
                inPayload = true;
                continue;
            }
            const auto colon = line.find(':');
            if (colon == std::string::npos) { continue; }
            const std::string key = trim(line.substr(0, colon));
            const std::string value = trim(line.substr(colon + 1));
            if (key == "CSeq") {
                // Only a value that is an integer in full counts; anything else
                // leaves the default rather than the digit prefix atoi guessed.
                int cseq = 0;
                const auto [end, ec] =
                    std::from_chars(value.data(), value.data() + value.size(), cseq);
                if (ec == std::errc{} && end == value.data() + value.size()) { resp.cseq = cseq; }
            } else {
                resp.options.emplace_back(key, value);
            }
        } else {
            if (line.empty()) { continue; }
            const auto eq = line.find('=');
            if (eq == std::string::npos) {
                resp.payloads.emplace_back(std::string(), trim(line));
            } else {
                resp.payloads.emplace_back(trim(line.substr(0, eq)), trim(line.substr(eq + 1)));
            }
        }
    }
    return resp;
}

template <typename UInt> std::optional<UInt> parseUnsignedDec(std::string_view text) noexcept {
    if (text.empty()) { return std::nullopt; }
    UInt value = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || end != text.data() + text.size()) { return std::nullopt; }
    return value;
}

std::optional<std::size_t> rtspContentLength(const std::string& text) {
    const std::size_t end = headerEnd(text);
    const std::string block = text.substr(0, end == std::string::npos ? text.size() : end);
    for (const auto& line : splitLines(block)) {
        const auto colon = line.find(':');
        if (colon == std::string::npos) { continue; }
        if (lowered(trim(line.substr(0, colon))) != "content-length") { continue; }
        return parseUnsignedDec<std::size_t>(trim(line.substr(colon + 1)));
    }
    return std::nullopt;
}

bool rtspResponseComplete(const std::string& text) {
    const std::size_t end = headerEnd(text);
    if (end == std::string::npos) { return false; }
    const auto declared = rtspContentLength(text);
    if (!declared.has_value()) { return false; }
    return text.size() - end >= *declared;
}

std::uint32_t surroundChannelMaskFor(int channels) noexcept {
    if (channels == 8) { return 0x63FU; } // FL|FR|FC|LFE|BL|BR|SL|SR
    if (channels == 6) { return 0x3FU; }  // FL|FR|FC|LFE|BL|BR
    return 0x3U;                          // FL|FR
}

std::uint32_t surroundAudioInfoFor(int channels) noexcept {
    const std::uint32_t ch = (channels == 8) ? 8U : (channels == 6 ? 6U : 2U);
    return (surroundChannelMaskFor(static_cast<int>(ch)) << 16U) | ch;
}

NegotiatedVideoCodec selectBestCodecMode(std::uint32_t serverCodecMask, bool clientAv1,
                                         bool clientAv1Hdr10, bool clientHevc, bool clientHevcHdr10,
                                         bool client444, bool wantHdr10, bool want444,
                                         std::string_view preferredCodec) {
    // Fallback mask when an older host omits ServerCodecModeSupport.
    const std::uint32_t mask = (serverCodecMask != 0U) ? serverCodecMask : kCodecMaskH264;

    const auto tryAv1 = [&]() -> std::optional<NegotiatedVideoCodec> {
        if (!clientAv1) { return std::nullopt; }
        const bool hdr = wantHdr10 && clientAv1Hdr10 && ((mask & kCodecMaskAv1Main10) != 0U);
        const bool c444 = want444 && client444 &&
                          ((mask & (hdr ? kCodecMaskAv1_444_10 : kCodecMaskAv1_444)) != 0U);
        if (hdr || ((mask & kCodecMaskAv1) != 0U)) {
            return NegotiatedVideoCodec{kBitStreamAv1, "av1", hdr, c444};
        }
        return std::nullopt;
    };

    const auto tryHevc = [&]() -> std::optional<NegotiatedVideoCodec> {
        if (!clientHevc) { return std::nullopt; }
        const bool hdr = wantHdr10 && clientHevcHdr10 && ((mask & kCodecMaskHevcMain10) != 0U);
        const bool c444 = want444 && client444 &&
                          ((mask & (hdr ? kCodecMaskHevc444_10 : kCodecMaskHevc444)) != 0U);
        if (hdr || ((mask & kCodecMaskHevc) != 0U)) {
            return NegotiatedVideoCodec{kBitStreamHevc, "hevc", hdr, c444};
        }
        return std::nullopt;
    };

    const auto makeH264 = [&]() -> NegotiatedVideoCodec {
        const bool c444 = want444 && client444 && ((mask & kCodecMaskH264_444) != 0U);
        return NegotiatedVideoCodec{kBitStreamH264, "h264", false, c444};
    };

    if (preferredCodec == "av1") {
        if (auto c = tryAv1()) { return *c; }
    } else if (preferredCodec == "hevc") {
        if (auto c = tryHevc()) { return *c; }
    } else if (preferredCodec == "h264") {
        return makeH264();
    }

    if (auto c = tryAv1()) { return *c; }
    if (auto c = tryHevc()) { return *c; }
    return makeH264();
}

std::string buildAnnounceSdp(const AnnounceConfig& config) {
    const int width = std::max(config.width, 320);
    const int height = std::max(config.height, 240);
    const int fps = std::clamp(config.fps, 15, 240);
    const int baseRefreshX100 =
        config.clientRefreshRateX100 > 0 ? config.clientRefreshRateX100 : (fps * 100);
    const int refreshX100 = config.doubleRefresh ? (baseRefreshX100 * 2) : baseRefreshX100;
    const int bitrate = std::clamp(config.bitrateKbps, 500, 250000);
    const int packetSize = std::clamp(config.packetSize, 512, 1392);
    const int channels = (config.audioChannels == 8) ? 8 : (config.audioChannels == 6 ? 6 : 2);
    const std::uint32_t chMask = surroundChannelMaskFor(channels);
    const int surroundEnable = channels > 2 ? 1 : 0;
    // encoderCscMode: 0 = Rec.601 limited, 1 = Rec.709 limited, 3 = Rec.2020 limited.
    const int cscMode = config.hdr10 ? 3 : 1;

    const std::string attributes[] = {
        "v=0",
        "o=android 0 14 IN IPv4 0.0.0.0",
        "s=NVIDIA Streaming Client",
        "a=x-nv-video[0].clientViewportWd:" + std::to_string(width),
        "a=x-nv-video[0].clientViewportHt:" + std::to_string(height),
        "a=x-nv-video[0].maxFPS:" + std::to_string(fps),
        "a=x-nv-video[0].packetSize:" + std::to_string(packetSize),
        "a=x-nv-video[0].rateControlMode:4",
        "a=x-nv-video[0].timeoutLengthMs:7000",
        "a=x-nv-video[0].framesWithInvalidRefThreshold:0",
        "a=x-nv-video[0].refPicInvalidation:" +
            std::string(config.enableRefPicInvalidation ? "1" : "0"),
        "a=x-nv-video[0].encoderCscMode:" + std::to_string(cscMode),
        "a=x-nv-video[0].dynamicRangeMode:" + std::string(config.hdr10 ? "1" : "0"),
        "a=x-nv-video[0].chromaSamplingType:" + std::string(config.chroma444 ? "1" : "0"),
        "a=x-nv-video[0].maxNumReferenceFrames:1",
        "a=x-nv-video[0].videoEncoderSlicesPerFrame:1",
        "a=x-nv-video[0].clientRefreshRateX100:" + std::to_string(refreshX100),
        "a=x-nv-vqos[0].bitStreamFormat:" + std::to_string(config.bitStreamFormat),
        "a=x-nv-vqos[0].bw.minimumBitrateKbps:" + std::to_string(bitrate),
        "a=x-nv-vqos[0].bw.maximumBitrateKbps:" + std::to_string(bitrate),
        "a=x-ml-video.configuredBitrateKbps:" + std::to_string(bitrate),
        "a=x-nv-vqos[0].fec.enable:1",
        "a=x-nv-vqos[0].fec.minRequiredFecPackets:2",
        "a=x-nv-vqos[0].fec.repairPercent:20",
        "a=x-nv-vqos[0].drc.enable:0",
        "a=x-nv-vqos[0].videoQualityScoreUpdateTime:5000",
        "a=x-nv-vqos[0].qosTrafficType:5",
        "a=x-nv-aqos.qosTrafficType:4",
        "a=x-nv-aqos.packetDuration:5",
        "a=x-nv-audio.surround.numChannels:" + std::to_string(channels),
        "a=x-nv-audio.surround.channelMask:" + std::to_string(chMask),
        "a=x-nv-audio.surround.enable:" + std::to_string(surroundEnable),
        "a=x-nv-audio.surround.AudioQuality:1",
        "a=x-nv-general.useReliableUdp:13",
        "a=x-nv-general.featureFlags:167",
        "a=x-ml-general.featureFlags:7",
        "a=x-ss-general.encryptionEnabled:" + std::to_string(config.encryptionFlags),
        "t=0 0",
    };

    std::string sdp;
    for (const auto& line : attributes) {
        sdp += line;
        sdp += "\r\n";
    }
    return sdp;
}

// One attribute per line, in one function on purpose: the list IS the protocol, and it reads
// best against a capture of a real client's ANNOUNCE, top to bottom.
std::string buildAnnounceSdp(int width, int height, int fps) {
    // clientRefreshRateX100 is hundredths of a frame per second.
    constexpr int kFpsHundredths = 100;
    // The floor the protocol lets us ask for. No payload is ever decoded, so the
    // only thing bitrate buys here is host-side encoder work we throw away.
    constexpr int kMinBitrateKbps = 500;

    const std::string attributes[] = {
        "v=0",
        "o=android 0 14 IN IPv4 0.0.0.0",
        "s=NVIDIA Streaming Client",
        "a=x-nv-video[0].clientViewportWd:" + std::to_string(width),
        "a=x-nv-video[0].clientViewportHt:" + std::to_string(height),
        "a=x-nv-video[0].maxFPS:" + std::to_string(fps),
        "a=x-nv-video[0].packetSize:1024",
        "a=x-nv-video[0].rateControlMode:4",
        "a=x-nv-video[0].timeoutLengthMs:7000",
        "a=x-nv-video[0].framesWithInvalidRefThreshold:0",
        "a=x-nv-video[0].refPicInvalidation:0",
        "a=x-nv-video[0].encoderCscMode:0",
        "a=x-nv-video[0].dynamicRangeMode:0",
        "a=x-nv-video[0].maxNumReferenceFrames:1",
        "a=x-nv-video[0].videoEncoderSlicesPerFrame:1",
        "a=x-nv-video[0].clientRefreshRateX100:" + std::to_string(fps * kFpsHundredths),
        "a=x-nv-vqos[0].bitStreamFormat:0",
        "a=x-nv-vqos[0].bw.minimumBitrateKbps:" + std::to_string(kMinBitrateKbps),
        "a=x-nv-vqos[0].bw.maximumBitrateKbps:" + std::to_string(kMinBitrateKbps),
        "a=x-nv-vqos[0].fec.enable:1",
        "a=x-nv-vqos[0].fec.minRequiredFecPackets:2",
        "a=x-nv-vqos[0].fec.repairPercent:20",
        "a=x-nv-vqos[0].drc.enable:0",
        "a=x-nv-vqos[0].videoQualityScoreUpdateTime:5000",
        "a=x-nv-vqos[0].qosTrafficType:5",
        "a=x-nv-aqos.qosTrafficType:4",
        "a=x-nv-aqos.packetDuration:5",
        "a=x-nv-audio.surround.numChannels:2",
        "a=x-nv-audio.surround.channelMask:3",
        "a=x-nv-audio.surround.enable:0",
        "a=x-nv-audio.surround.AudioQuality:0",
        "a=x-nv-general.useReliableUdp:13",
        "a=x-nv-general.featureFlags:167",
        "a=x-ml-general.featureFlags:3",
        "a=x-ss-general.encryptionEnabled:0",
        "t=0 0",
    };

    std::string sdp;
    for (const auto& line : attributes) {
        sdp += line;
        sdp += "\r\n";
    }
    return sdp;
}

std::optional<int> serverPortFromTransport(const std::string& transportValue) {
    // Look for "server_port=" followed by digits.
    const std::string key = "server_port=";
    const auto pos = transportValue.find(key);
    if (pos == std::string::npos) { return std::nullopt; }
    std::size_t p = pos + key.size();
    std::string digits;
    while (p < transportValue.size() &&
           (std::isdigit(static_cast<unsigned char>(transportValue[p])) != 0)) {
        digits.push_back(transportValue[p]);
        ++p;
    }
    if (digits.empty()) { return std::nullopt; }
    int port = 0;
    const auto [end, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), port);
    if (ec != std::errc{} || end != digits.data() + digits.size()) { return std::nullopt; }
    return port;
}

std::optional<int> setupServerPort(const RtspResponse& response) {
    const auto transport = response.option("Transport");
    if (!transport.has_value()) { return std::nullopt; }
    return serverPortFromTransport(*transport);
}

std::optional<std::uint32_t> setupConnectData(const RtspResponse& response) {
    const auto connectData = response.option("X-SS-Connect-Data");
    if (!connectData.has_value()) { return std::nullopt; }
    const auto parsed = parseUnsignedDec<std::uint64_t>(trim(*connectData));
    if (!parsed.has_value()) { return std::nullopt; }
    return static_cast<std::uint32_t>(*parsed & 0xFFFFFFFFULL);
}

std::string setupPingPayload(const RtspResponse& response) {
    const auto payload = response.option("X-SS-Ping-Payload");
    if (!payload.has_value()) { return {}; }
    return trim(*payload);
}

DescribeEncryption parseDescribeEncryption(const RtspResponse& response) noexcept {
    DescribeEncryption out{};
    const auto parseU32 = [](std::string_view value) noexcept -> std::optional<std::uint32_t> {
        std::size_t b = 0U;
        while (b < value.size() && (std::isspace(static_cast<unsigned char>(value[b])) != 0)) {
            ++b;
        }
        std::size_t e = value.size();
        while (e > b && (std::isspace(static_cast<unsigned char>(value[e - 1U])) != 0)) { --e; }
        const std::string_view trimmed = value.substr(b, e - b);
        if (trimmed.empty()) { return std::nullopt; }
        std::uint32_t v = 0U;
        const auto [end, ec] = std::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), v);
        if (ec != std::errc{} || end != trimmed.data() + trimmed.size()) { return std::nullopt; }
        return v;
    };

    for (const auto& [key, val] : response.payloads) {
        if (key != "a") { continue; }
        const std::string_view sv(val);
        for (const std::string_view prefix :
             {"x-ss-general.encryptionSupported:", "x-ml-general.encryptionSupported:"}) {
            if (sv.starts_with(prefix)) {
                if (const auto parsed = parseU32(sv.substr(prefix.size())); parsed.has_value()) {
                    out.supported = *parsed;
                }
            }
        }
        for (const std::string_view prefix :
             {"x-ss-general.encryptionRequested:", "x-ml-general.encryptionRequested:"}) {
            if (sv.starts_with(prefix)) {
                if (const auto parsed = parseU32(sv.substr(prefix.size())); parsed.has_value()) {
                    out.requested = *parsed;
                }
            }
        }
    }
    return out;
}

std::uint32_t negotiateEncryptionFlags(const DescribeEncryption& enc) noexcept {
    constexpr std::uint32_t kClientSupported = kEncControlV2 | kEncVideo | kEncAudio;
    const std::uint32_t hostOffered = enc.supported | enc.requested;
    // Always keep Control V2 enabled alongside any mutually supported video/audio encryption.
    return kEncControlV2 | (hostOffered & kClientSupported);
}

} // namespace dish::moonlight
