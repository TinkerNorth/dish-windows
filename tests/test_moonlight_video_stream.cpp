// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Regression tests for Moonlight RS Vandermonde alpha^((r-1)*c) FEC recovery
// across k = 4, 8, 16, 40 data shards, plus RTSP DESCRIBE encryption flag
// negotiation (SS_ENC_CONTROL_V2 | SS_ENC_VIDEO | SS_ENC_AUDIO).

#include "core/moonlight/MoonlightRtsp.h"
#include "core/moonlight/MoonlightVideoStream.h"
#include "core/screen/ViewerLink.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace {

using dish::moonlight::kNvFlagContainsPicData;
using dish::moonlight::kNvFlagEof;
using dish::moonlight::kNvFlagSof;
using dish::moonlight::MoonlightVideoStream;
using dish::moonlight::ParsedVideoPacket;
using dish::moonlight::VideoFeedbackAction;

void verifyRsRecoveryFor(std::size_t dataShards, std::size_t parityShards,
                         const std::vector<std::size_t>& dropDataIndices) {
    constexpr std::size_t kPayloadBytes = 64U;
    constexpr std::size_t kNvBytes = dish::moonlight::kNvVideoPacketBytes;
    constexpr std::size_t kShardBytes = kNvBytes + kPayloadBytes;

    // Build synthetic data datagrams and compute Luigi Rizzo Vandermonde RS parity shards.
    std::vector<std::vector<std::uint8_t>> dataDatagrams(dataShards);
    std::vector<std::vector<std::uint8_t>> fecInputs(dataShards,
                                                     std::vector<std::uint8_t>(kShardBytes, 0U));
    std::vector<const std::uint8_t*> dataPtrs(dataShards, nullptr);
    std::vector<std::size_t> dataLens(dataShards, kShardBytes);
    std::vector<std::uint8_t> expectedFrame;

    const std::uint8_t fecPct =
        static_cast<std::uint8_t>((parityShards * 100U + dataShards - 1U) / dataShards);

    for (std::size_t i = 0U; i < dataShards; ++i) {
        std::vector<std::uint8_t> payload(kPayloadBytes, 0U);
        if (i == 0U) {
            // 8-byte NV short frame header (headerType=0x01, frameType=2 IDR) + Annex-B IDR NALU.
            payload[0] = 0x01U;
            payload[1] = 0x14U;
            payload[2] = 0x00U;
            payload[3] = 0x02U;
            payload[8] = 0x00U;
            payload[9] = 0x00U;
            payload[10] = 0x00U;
            payload[11] = 0x01U;
            payload[12] = 0x65U;
            for (std::size_t b = 13U; b < kPayloadBytes; ++b) {
                payload[b] = static_cast<std::uint8_t>((i * 31U + b * 17U) & 0xFFU);
            }
            expectedFrame.insert(expectedFrame.end(), payload.begin() + 8, payload.end());
        } else {
            for (std::size_t b = 0U; b < kPayloadBytes; ++b) {
                payload[b] = static_cast<std::uint8_t>((i * 31U + b * 17U + 5U) & 0xFFU);
            }
            expectedFrame.insert(expectedFrame.end(), payload.begin(), payload.end());
        }

        ParsedVideoPacket pkt{};
        pkt.rtpSeq = static_cast<std::uint16_t>(100U + i);
        pkt.rtpTimestamp = 90000U;
        pkt.streamPacketIndex = static_cast<std::uint32_t>(i);
        pkt.frameIndex = 1U;
        pkt.flags = kNvFlagContainsPicData;
        if (i == 0U) { pkt.flags |= kNvFlagSof; }
        if (i + 1U == dataShards) { pkt.flags |= kNvFlagEof; }
        pkt.multiFecFlags = 0x10U;
        pkt.blockIndex = 0U;
        pkt.blockCount = 1U;
        pkt.shardIndex = static_cast<std::uint16_t>(i);
        pkt.dataShards = static_cast<std::uint16_t>(dataShards);
        pkt.fecPercentage = fecPct;
        pkt.payload = payload.data();
        pkt.payloadLen = payload.size();

        std::array<std::uint8_t, 512> wire{};
        const std::size_t wireLen =
            dish::moonlight::encodeVideoDatagram(pkt, wire.data(), wire.size());
        REQUIRE(wireLen == dish::moonlight::kRtpHeaderBytes +
                               dish::moonlight::kNvVideoReservedBytes + kNvBytes + kPayloadBytes);
        dataDatagrams[i].assign(wire.begin(), wire.begin() + static_cast<std::ptrdiff_t>(wireLen));
        // FEC operates over [NV_VIDEO_PACKET (16 B) | payload].
        std::memcpy(fecInputs[i].data(),
                    wire.data() + dish::moonlight::kRtpHeaderBytes +
                        dish::moonlight::kNvVideoReservedBytes,
                    kShardBytes);
        dataPtrs[i] = fecInputs[i].data();
    }

    std::vector<std::vector<std::uint8_t>> parityBufs(parityShards,
                                                      std::vector<std::uint8_t>(kShardBytes, 0U));
    std::vector<std::uint8_t*> parityPtrs(parityShards, nullptr);
    for (std::size_t p = 0U; p < parityShards; ++p) { parityPtrs[p] = parityBufs[p].data(); }
    REQUIRE(dish::moonlight::encodeVideoRsParity(dataPtrs.data(), dataLens.data(), dataShards,
                                                 parityShards, kShardBytes, parityPtrs.data()));

    dish::screen::DecoderLink decoderLink;
    dish::screen::ViewerCounters counters;
    MoonlightVideoStream stream(decoderLink, counters);
    VideoFeedbackAction feedback{};

    auto isDropped = [&](std::size_t idx) {
        for (const std::size_t d : dropDataIndices) {
            if (d == idx) { return true; }
        }
        return false;
    };

    for (std::size_t i = 0U; i < dataShards; ++i) {
        if (isDropped(i)) { continue; }
        stream.onDatagram(dataDatagrams[i].data(), dataDatagrams[i].size(), 10'000ULL + i * 100ULL,
                          feedback);
    }
    for (std::size_t p = 0U; p < dropDataIndices.size(); ++p) {
        ParsedVideoPacket pkt{};
        pkt.rtpSeq = static_cast<std::uint16_t>(100U + dataShards + p);
        pkt.rtpTimestamp = 90000U;
        pkt.streamPacketIndex = static_cast<std::uint32_t>(dataShards + p);
        pkt.frameIndex = 1U;
        pkt.flags = 0U;
        pkt.multiFecFlags = 0x10U;
        pkt.blockIndex = 0U;
        pkt.blockCount = 1U;
        pkt.shardIndex = static_cast<std::uint16_t>(dataShards + p);
        pkt.dataShards = static_cast<std::uint16_t>(dataShards);
        pkt.fecPercentage = fecPct;
        // Parity shard payload carries the entire kShardBytes parity block ([NV_VIDEO_PACKET |
        // data]).
        pkt.payload = parityBufs[p].data();
        pkt.payloadLen = kShardBytes;

        std::array<std::uint8_t, 512> finalWire{};
        const std::size_t n =
            dish::moonlight::encodeVideoDatagram(pkt, finalWire.data(), finalWire.size());
        REQUIRE(n > 0U);
        ParsedVideoPacket checkPkt{};
        REQUIRE(dish::moonlight::parseVideoDatagram(finalWire.data(), n, checkPkt));
        stream.onDatagram(finalWire.data(), n, 20'000ULL + p * 100ULL, feedback);
    }

    CHECK(stream.framesCompleted() == 1ULL);
    CHECK(stream.framesRecoveredFec() == 1ULL);
    dish::screen::ReadyFrame ready{};
    REQUIRE(decoderLink.ready.tryPop(ready));
    REQUIRE(ready.len == expectedFrame.size());
    CHECK(std::memcmp(ready.bytes, expectedFrame.data(), expectedFrame.size()) == 0);
}

} // namespace

TEST_CASE("Moonlight RS Vandermonde alpha^((r-1)*c) parity matrix is well-formed",
          "[moonlight][fec]") {
    for (const std::size_t k :
         {std::size_t{4U}, std::size_t{8U}, std::size_t{16U}, std::size_t{40U}}) {
        const std::size_t m = std::max<std::size_t>(2U, k / 4U);
        std::vector<std::uint8_t> parity(m * k, 0U);
        REQUIRE(dish::moonlight::computeVideoVandermondeParity(k, m, parity.data(), parity.size()));
        bool anyNonZero = false;
        for (const std::uint8_t b : parity) {
            if (b != 0U) { anyNonZero = true; }
        }
        CHECK(anyNonZero);
    }
}

TEST_CASE("MoonlightVideoStream recovers lost data shards across k=4,8,16,40",
          "[moonlight][fec][video]") {
    verifyRsRecoveryFor(4U, 2U, {1U});
    verifyRsRecoveryFor(8U, 2U, {2U, 5U});
    verifyRsRecoveryFor(16U, 4U, {1U, 7U, 14U});
    verifyRsRecoveryFor(40U, 8U, {3U, 19U, 38U});
}

TEST_CASE("Moonlight RTSP DESCRIBE negotiates SS_ENC_CONTROL_V2 | VIDEO | AUDIO",
          "[moonlight][rtsp][encryption]") {
    const std::string describeReply = "RTSP/1.0 200 OK\r\n"
                                      "CSeq: 2\r\n"
                                      "\r\n"
                                      "a=x-ss-general.encryptionSupported:7\r\n"
                                      "a=x-ss-general.encryptionRequested:5\r\n";
    const auto parsed = dish::moonlight::parseRtspResponse(describeReply);
    REQUIRE(parsed.has_value());
    const auto enc = dish::moonlight::parseDescribeEncryption(*parsed);
    CHECK(enc.supported == 7U);
    CHECK(enc.requested == 5U);
    const std::uint32_t negotiated = dish::moonlight::negotiateEncryptionFlags(enc);
    CHECK((negotiated & dish::moonlight::kEncControlV2) != 0U);
    CHECK((negotiated & dish::moonlight::kEncAudio) != 0U);
    CHECK((negotiated & dish::moonlight::kEncVideo) != 0U);

    dish::moonlight::AnnounceConfig cfg{};
    cfg.encryptionFlags = negotiated;
    const std::string sdp = dish::moonlight::buildAnnounceSdp(cfg);
    CHECK(sdp.find("x-ss-general.encryptionEnabled:7") != std::string::npos);

    // Also accept x-ml-general prefix (cross-OS Sunshine/Moonlight parity).
    const std::string mlReply = "RTSP/1.0 200 OK\r\nCSeq: 2\r\n\r\n"
                                "a=x-ml-general.encryptionSupported:5\r\n"
                                "a=x-ml-general.encryptionRequested:1\r\n";
    const auto mlParsed = dish::moonlight::parseRtspResponse(mlReply);
    REQUIRE(mlParsed.has_value());
    const auto mlEnc = dish::moonlight::parseDescribeEncryption(*mlParsed);
    CHECK(mlEnc.supported == 5U);
    CHECK(mlEnc.requested == 1U);
}
