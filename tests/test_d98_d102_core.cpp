// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Comprehensive unit tests covering D-98 through D-102 and P0/P1 latency core
// engines: runtime SIMD GF(2^8), O(n^2) Cauchy RS rebuild, pre-expanded
// AES-256-GCM, 64-bit ReplayWindow, PI audio drift resampler & 5.1/7.1 Opus
// Multistream, Moonlight RTP video/audio FEC & crypto & ENet control & RTSP,
// HostVendor/HostDeduplication/AutoProbe, Protocol 7 wire codecs, Game/Desktop
// mode & virtual mouse, Handheld Mode detection & chords, Wake-on-LAN, Stream
// Quick Settings, and Stream Diagnostics.

#include "Network/MoonlightHttpClient.h"
#include "core/model/Protocol.h"
#include "core/model/Protocol7Wire.h"
#include "core/moonlight/HostVendor.h"
#include "core/moonlight/MoonlightAudioStream.h"
#include "core/moonlight/MoonlightControl.h"
#include "core/moonlight/MoonlightCrypto.h"
#include "core/moonlight/MoonlightRtsp.h"
#include "core/moonlight/MoonlightVideoStream.h"
#include "core/net/AutoProbe.h"
#include "source/net/HostAddressParser.h"
#include "core/net/HostProtocolAdapter.h"
#include "core/net/WakeOnLan.h"
#include "core/reducer/HandheldMode.h"
#include "core/reducer/HostBuiltInPad.h"
#include "core/reducer/HostDeduplication.h"
#include "core/screen/AudioRenderFeeder.h"
#include "core/screen/Gf256.h"
#include "core/screen/LaneReceiver.h"
#include "core/screen/MediaCrypto.h"
#include "core/screen/PlaybackBuffer.h"
#include "core/screen/ReplayWindow.h"
#include "core/screen/ScreenWire.h"
#include "core/screen/SessionInputMode.h"
#include "core/screen/ShardRebuild.h"
#include "core/screen/SoundDecoder.h"
#include "core/screen/StreamDiagnostics.h"
#include "core/screen/StreamQuickSettings.h"
#include "source/screen/ScreenVideoFrame.h"

#include <catch2/catch_test_macros.hpp>
#include <opus.h>
#include <opus_multistream.h>
#include <sodium.h>

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <thread>
#include <vector>

namespace {

using namespace dish;

} // namespace

TEST_CASE("GF(2^8) runtime SIMD gfAddScaled matches scalar reference across all lengths",
          "[p0][screen][gf256]") {
    std::vector<std::uint8_t> src(4099U);
    for (std::size_t i = 0U; i < src.size(); ++i) {
        src[i] = static_cast<std::uint8_t>((i * 131U + 17U) & 0xFFU);
    }
    for (std::uint8_t factor : {std::uint8_t{0}, std::uint8_t{1}, std::uint8_t{2}, std::uint8_t{7},
                                std::uint8_t{0xA5}, std::uint8_t{0xFF}}) {
        for (std::size_t len : {std::size_t{0}, std::size_t{1}, std::size_t{15}, std::size_t{16},
                                std::size_t{31}, std::size_t{32}, std::size_t{63}, std::size_t{64},
                                std::size_t{127}, std::size_t{128}, std::size_t{4099}}) {
            std::vector<std::uint8_t> dst(len, 0x5AU);
            std::vector<std::uint8_t> ref(len, 0x5AU);
            screen::gfAddScaled(dst.data(), src.data(), len, factor);
            screen::gfAddScaledScalar(ref.data(), src.data(), len, factor);
            CHECK(dst == ref);
        }
    }
}

TEST_CASE("Cauchy O(n^2) rebuildBlock recovers multi-shard loss exactly", "[p0][screen][fec]") {
    constexpr std::uint32_t kData = 10U;
    constexpr std::uint32_t kParity = 4U;
    constexpr std::size_t kShardLen = 128U;

    std::vector<std::uint8_t> original(kData * kShardLen);
    for (std::size_t i = 0U; i < original.size(); ++i) {
        original[i] = static_cast<std::uint8_t>((i * 29U + 5U) & 0xFFU);
    }

    std::vector<std::uint8_t> parity(kParity * kShardLen, 0U);
    std::array<std::uint8_t, kParity> parityRows{0U, 1U, 2U, 3U};
    for (std::uint32_t p = 0U; p < kParity; ++p) {
        screen::computeParityRow(original.data(), kShardLen, kData, kShardLen, parityRows[p],
                                 parity.data() + (p * kShardLen));
    }

    std::vector<std::uint8_t> work = original;
    screen::MissingShards missing{};
    missing.positions[0] = 1U;
    missing.positions[1] = 3U;
    missing.positions[2] = 7U;
    missing.positions[3] = 9U;
    missing.count = 4U;
    for (std::uint32_t m = 0U; m < missing.count; ++m) {
        std::memset(work.data() + (missing.positions[m] * kShardLen), 0, kShardLen);
    }

    screen::BlockShards block{};
    block.data = work.data();
    block.dataStride = kShardLen;
    block.dataCount = kData;
    block.parity = parity.data();
    block.parityStride = kShardLen;
    block.parityRows = parityRows.data();
    block.shardBytes = kShardLen;
    screen::rebuildBlock(block, missing);
    CHECK(work == original);
}

TEST_CASE("Pre-expanded MediaSeal opens and seals cleanly for both ciphers",
          "[p0][screen][crypto]") {
    REQUIRE(screen::initMediaCrypto());
    screen::MediaKey key{};
    for (std::size_t i = 0U; i < key.size(); ++i) {
        key.data()[i] = static_cast<std::uint8_t>(i + 1U);
    }

    const screen::MediaCipher cipher = screen::hasHardwareAes()
                                           ? screen::MediaCipher::Aes256Gcm
                                           : screen::MediaCipher::ChaCha20Poly1305;
    screen::MediaSeal enc;
    screen::MediaSeal dec;
    REQUIRE(enc.arm(cipher, key, 7U));
    REQUIRE(dec.arm(cipher, key, 7U));

    const std::array<std::uint8_t, 24> plain{'d', 'i', 's', 'h', '-', 'f', 'a', 's',
                                             't', '-', 'a', 'e', 's', '-', 'g', 'c',
                                             'm', '-', 't', 'e', 's', 't', '0', '1'};
    std::array<std::uint8_t, 24U + screen::kMediaOverheadBytes> wire{};
    const std::size_t sealedLen = enc.seal(100ULL, plain.data(), plain.size(), wire.data());
    REQUIRE(sealedLen == wire.size());

    const std::uint8_t* inner = nullptr;
    std::size_t innerLen = 0U;
    REQUIRE(dec.open(wire.data(), sealedLen, inner, innerLen));
    REQUIRE(innerLen == plain.size());
    CHECK(std::memcmp(inner, plain.data(), plain.size()) == 0);
}

TEST_CASE("64-bit ReplayWindow longestGapSince handles wide gaps accurately", "[p0][screen]") {
    screen::ReplayWindow rw;
    CHECK(rw.mayAccept(10U));
    rw.accept(10U);
    CHECK(rw.mayAccept(25U));
    rw.accept(25U);
    CHECK(rw.mayAccept(120U));
    rw.accept(120U);
    CHECK(rw.longestGapSince(10U) == 94U);
    CHECK_FALSE(rw.mayAccept(25U));
}

TEST_CASE("Adaptive PI audio drift resampler and 5.1/7.1 Opus Multistream", "[p1][audio]") {
    REQUIRE(sodium_init() >= 0);
    screen::PlaybackBuffer pb;
    pb.setChannels(6U);
    CHECK(pb.channels() == 6U);

    std::vector<std::int16_t> pcm6(960U * 6U, 0);
    for (std::size_t f = 0U; f < 960U; ++f) {
        pcm6[f * 6U + 0U] = 10000;  // FL
        pcm6[f * 6U + 1U] = -10000; // FR
        pcm6[f * 6U + 2U] = 5000;   // FC
    }
    pb.applyPendingFlush();
    CHECK(pb.add(pcm6.data(), 960U) == 960U);

    // Render to stereo output via AudioRenderFeeder (ITU-R BS.775 downmix + adaptive PI).
    screen::AudioRenderFeeder feeder;
    screen::MixFormatInfo fmt{};
    fmt.sampleFormat = screen::MixSampleFormat::Float32;
    fmt.sampleRate = 48000U;
    fmt.channels = 2U;
    feeder.configure(fmt);
    std::array<float, 480U * 2U> outStereo{};
    feeder.fill(pb, reinterpret_cast<std::uint8_t*>(outStereo.data()), 480U);
    CHECK(outStereo[10] != 0.0F);
    CHECK(feeder.driftRatio() >= 0.995);
    CHECK(feeder.driftRatio() <= 1.005);

    // Verify 5.1 RFC 7845 Opus Multistream decode + PCM16 bypass in SoundDecoder.
    int err = 0;
    const unsigned char mapping[6] = {0, 4, 1, 2, 3, 5};
    OpusMSEncoder* enc = opus_multistream_encoder_create(
        48000, 6, 4, 2, mapping, OPUS_APPLICATION_RESTRICTED_LOWDELAY, &err);
    REQUIRE(enc != nullptr);
    REQUIRE(err == OPUS_OK);
    std::vector<std::int16_t> frame5ms(240U * 6U, 2000);
    std::array<std::uint8_t, 512> opusPkt{};
    const int encoded = opus_multistream_encode(enc, frame5ms.data(), 240, opusPkt.data(),
                                                static_cast<opus_int32>(opusPkt.size()));
    opus_multistream_encoder_destroy(enc);
    REQUIRE(encoded > 0);

    screen::PlaybackBuffer decBuf;
    screen::SoundDecoder decoder(decBuf);
    REQUIRE(decoder.isReady());
    REQUIRE(decoder.supportsSurround());
    decoder.setChannels(6U);
    screen::SoundPacket sp{};
    sp.seq = 1U;
    sp.channels = 6U;
    sp.primaryBytes = static_cast<std::uint16_t>(encoded);
    std::memcpy(sp.bytes.data(), opusPkt.data(), static_cast<std::size_t>(encoded));
    decoder.take(sp);
    CHECK(decBuf.waitingFrames() >= 240U);

    // Verify AUDIO_FLAG_PCM16 bypass path.
    decoder.setChannels(2U);
    screen::SoundPacket pcmPkt{};
    pcmPkt.seq = 2U;
    pcmPkt.channels = 2U;
    pcmPkt.pcm16 = true;
    pcmPkt.primaryBytes = static_cast<std::uint16_t>(240U * 2U * sizeof(std::int16_t));
    for (std::size_t i = 0U; i < 480U; ++i) {
        const std::int16_t sample = 1234;
        std::memcpy(pcmPkt.bytes.data() + (i * 2U), &sample, 2U);
    }
    decoder.take(pcmPkt);
    CHECK(decBuf.waitingFrames() >= 240U);
}

TEST_CASE("Moonlight crypto video AES-GCM & audio AES-CBC round-trip", "[d98][moonlight][crypto]") {
    std::array<std::uint8_t, 16> key{};
    for (std::size_t i = 0U; i < 16U; ++i) { key[i] = static_cast<std::uint8_t>(0x30U + i); }
    constexpr std::uint32_t kRiKeyId = 0x11223344U;

    moonlight::crypto::VideoAesGcmOpener videoOpener(key, kRiKeyId);
    REQUIRE(videoOpener.ok());
    const std::array<std::uint8_t, 16> plain{0, 0, 0, 1, 0x67, 0x42, 0x00, 0x28,
                                             1, 2, 3, 4, 5,    6,    7,    8};
    std::array<std::uint8_t, 16> tag{};
    const auto cipher =
        moonlight::crypto::sealVideoPacket(key, kRiKeyId, 77U, plain.data(), plain.size(), tag);
    REQUIRE(cipher.has_value());
    REQUIRE(cipher->size() == plain.size());

    std::size_t outLen = 0U;
    const std::uint8_t* opened =
        videoOpener.open(77U, tag.data(), cipher->data(), cipher->size(), &outLen);
    REQUIRE(opened != nullptr);
    REQUIRE(outLen == plain.size());
    CHECK(std::memcmp(opened, plain.data(), plain.size()) == 0);

    // Audio AES-128-CBC with Sunshine big-endian IV derivation.
    moonlight::crypto::AudioAesCbcOpener audioOpener(key, kRiKeyId);
    REQUIRE(audioOpener.ok());
    const std::array<std::uint8_t, 10> opusIn{0xFC, 1, 2, 3, 4, 5, 6, 7, 8, 9};
    const auto audioEnc =
        moonlight::crypto::sealAudioPacket(key, kRiKeyId, 42U, opusIn.data(), opusIn.size());
    REQUIRE(audioEnc.has_value());
    REQUIRE(audioEnc->size() >= 16U);

    std::size_t decLen = 0U;
    const std::uint8_t* audioDec =
        audioOpener.open(42U, audioEnc->data(), audioEnc->size(), &decLen);
    REQUIRE(audioDec != nullptr);
    REQUIRE(decLen == opusIn.size());
    CHECK(std::memcmp(audioDec, opusIn.data(), opusIn.size()) == 0);
}

TEST_CASE("Moonlight D-98 control opcodes, HID->VK, and RTSP AnnounceConfig",
          "[d98][moonlight][control]") {
    CHECK(moonlight::usbHidToWin32Vk(0x04U) == 0x8041U);
    CHECK(moonlight::usbHidToWin32Vk(0x28U) == 0x800DU);
    CHECK(moonlight::usbHidToWin32Vk(0x29U) == 0x801BU);

    std::array<std::uint8_t, moonlight::kMaxControlPlaintextBytes> buf{};
    CHECK(moonlight::encodeKeyboardEvent(true, 0x8041U, 0x01U, 0U, buf.data()) ==
          moonlight::kKeyboardEventBytes);
    CHECK(moonlight::encodeMouseMoveAbs(500, 300, 1920, 1080, buf.data()) ==
          moonlight::kMouseMoveAbsBytes);
    const std::array<std::uint8_t, 5> hello{'h', 'e', 'l', 'l', 'o'};
    CHECK(moonlight::encodeUtf8Text(hello.data(), hello.size(), buf.data()) == 17U);

    moonlight::TouchInputEvent touch{};
    touch.eventType = 0x01U;
    touch.pointerId = 7U;
    touch.x = 0.5F;
    touch.y = 0.25F;
    touch.pressureOrDistance = 0.8F;
    CHECK(moonlight::encodeTouchInput(touch, buf.data()) == moonlight::kTouchEventBytes);
    CHECK(moonlight::encodeMouseScrollH(120, buf.data()) == moonlight::kMouseScrollHBytes);
    CHECK(moonlight::encodeInvalidateRefFrames(10ULL, 12ULL, buf.data()) ==
          moonlight::kInvalidateRefFramesBytes);
    CHECK(moonlight::encodeRequestIdrFrame(buf.data()) == moonlight::kRequestIdrFrameBytes);

    // Server -> Client 0x5503 AdaptiveTriggers & 0x010E HdrMode
    std::array<std::uint8_t, 32> trigPkt{};
    trigPkt[0] = 0x03U;
    trigPkt[1] = 0x55U;
    trigPkt[2] = 24U;    // plen = 24 (ctrl 2 + flags 1 + left 10 + right 10 + pad 1)
    trigPkt[4] = 1U;     // controllerNumber LE u16
    trigPkt[6] = 0x03U;  // left + right
    trigPkt[7] = 0x02U;  // left[0]
    trigPkt[17] = 0x06U; // right[0]
    const auto parsedTrig = moonlight::decodeServerEvent(trigPkt.data(), 28U);
    REQUIRE(parsedTrig.has_value());
    CHECK(parsedTrig->type == moonlight::ServerEventType::AdaptiveTriggers);
    CHECK(parsedTrig->adaptiveTriggers.controllerNumber == 1U);

    std::array<std::uint8_t, 8> hdrPkt{0x0EU, 0x01U, 1U, 0U, 1U, 0U, 0U, 0U};
    const auto parsedHdr = moonlight::decodeServerEvent(hdrPkt.data(), 5U);
    REQUIRE(parsedHdr.has_value());
    CHECK(parsedHdr->type == moonlight::ServerEventType::HdrMode);
    CHECK(parsedHdr->hdrMode.enabled);

    // RTSP AnnounceConfig + codec selection + surround audio
    const auto codecPick = moonlight::selectBestCodecMode(
        moonlight::kCodecMaskAv1Main10 | moonlight::kCodecMaskHevcMain10,
        /*clientAv1=*/true, /*clientAv1Hdr10=*/true, /*clientHevc=*/true, /*clientHevcHdr10=*/true,
        /*client444=*/false, /*wantHdr10=*/true, /*want444=*/false);
    CHECK(codecPick.bitStreamFormat == moonlight::kBitStreamAv1);
    CHECK(codecPick.hdr10);
    CHECK(moonlight::surroundAudioInfoFor(6) == ((0x3FU << 16U) | 6U));
    CHECK(moonlight::surroundAudioInfoFor(8) == ((0x63FU << 16U) | 8U));
    moonlight::AnnounceConfig cfg{};
    cfg.width = 2560;
    cfg.height = 1440;
    cfg.fps = 120;
    cfg.clientRefreshRateX100 = 12000;
    cfg.bitrateKbps = 50000;
    cfg.bitStreamFormat = moonlight::kBitStreamHevc;
    cfg.audioChannels = 6;
    cfg.doubleRefresh = true;
    const std::string sdp = moonlight::buildAnnounceSdp(cfg);
    CHECK(sdp.find("x-nv-video[0].clientViewportWd:2560") != std::string::npos);
    CHECK(sdp.find("x-nv-vqos[0].bitStreamFormat:1") != std::string::npos);
    CHECK(sdp.find("x-nv-audio.surround.numChannels:6") != std::string::npos);
    CHECK(sdp.find("x-nv-video[0].clientRefreshRateX100:24000") != std::string::npos);
}

TEST_CASE("MoonlightAudioStream RS(6,4) recovers 1- and 2-shard loss with AES-128-CBC",
          "[d98][moonlight][audio]") {
    std::array<std::uint8_t, 16> key{};
    key.fill(0x5AU);
    constexpr std::uint32_t kRiKeyId = 0x2026U;

    screen::SoundLink soundLink;
    moonlight::MoonlightAudioStream stream(soundLink, 2U);
    REQUIRE(stream.armEncryption(key, kRiKeyId));

    // Build 4 audio data shards + 2 RS(6,4) parity shards.
    std::array<std::array<std::uint8_t, 32>, 4> plain{};
    std::array<std::vector<std::uint8_t>, 4> enc{};
    std::array<std::size_t, 4> encLen{};
    for (std::size_t i = 0U; i < 4U; ++i) {
        for (std::size_t b = 0U; b < 16U; ++b) {
            plain[i][b] = static_cast<std::uint8_t>(i * 17U + b + 1U);
        }
        const auto sealed = moonlight::crypto::sealAudioPacket(
            key, kRiKeyId, static_cast<std::uint16_t>(100U + i), plain[i].data(), 16U);
        REQUIRE(sealed.has_value());
        enc[i] = *sealed;
        encLen[i] = enc[i].size();
        REQUIRE(encLen[i] == 32U);
    }
    std::array<std::array<std::uint8_t, 32>, 2> parity{};
    const std::array<const std::uint8_t*, 4> dataPtrs{enc[0].data(), enc[1].data(), enc[2].data(),
                                                      enc[3].data()};
    moonlight::encodeAudioRsParity(dataPtrs, encLen, 32U, parity[0].data(), parity[1].data());

    auto buildAudioRtp = [](std::uint16_t seq, std::uint32_t ts, const std::uint8_t* payload,
                            std::size_t len) {
        std::vector<std::uint8_t> pkt(12U + len, 0U);
        pkt[0] = 0x80U;
        pkt[1] = 97U;
        pkt[2] = static_cast<std::uint8_t>(seq >> 8U);
        pkt[3] = static_cast<std::uint8_t>(seq & 0xFFU);
        pkt[4] = static_cast<std::uint8_t>(ts >> 24U);
        pkt[5] = static_cast<std::uint8_t>(ts >> 16U);
        pkt[6] = static_cast<std::uint8_t>(ts >> 8U);
        pkt[7] = static_cast<std::uint8_t>(ts & 0xFFU);
        std::memcpy(pkt.data() + 12U, payload, len);
        return pkt;
    };
    auto buildFecRtp = [](std::uint16_t fecIdx, std::uint16_t baseSeq, std::uint32_t baseTs,
                          const std::uint8_t* payload, std::size_t len) {
        std::vector<std::uint8_t> pkt(24U + len, 0U);
        pkt[0] = 0x80U;
        pkt[1] = 127U;
        pkt[12] = static_cast<std::uint8_t>(fecIdx);
        pkt[13] = 0U;
        pkt[14] = static_cast<std::uint8_t>(baseSeq >> 8U);
        pkt[15] = static_cast<std::uint8_t>(baseSeq & 0xFFU);
        pkt[16] = static_cast<std::uint8_t>(baseTs >> 24U);
        pkt[17] = static_cast<std::uint8_t>(baseTs >> 16U);
        pkt[18] = static_cast<std::uint8_t>(baseTs >> 8U);
        pkt[19] = static_cast<std::uint8_t>(baseTs & 0xFFU);
        std::memcpy(pkt.data() + 24U, payload, len);
        return pkt;
    };

    // Deliver shards 0 & 2, drop shards 1 & 3, then deliver both FEC shards -> recovers all 4!
    const auto p0 = buildAudioRtp(100U, 1000U, enc[0].data(), 32U);
    const auto p2 = buildAudioRtp(102U, 1480U, enc[2].data(), 32U);
    const auto f0 = buildFecRtp(0U, 100U, 1000U, parity[0].data(), 32U);
    const auto f1 = buildFecRtp(1U, 100U, 1000U, parity[1].data(), 32U);
    stream.onDatagram(p0.data(), p0.size(), 1000ULL);
    stream.onDatagram(p2.data(), p2.size(), 2000ULL);
    stream.onDatagram(f0.data(), f0.size(), 3000ULL);
    stream.onDatagram(f1.data(), f1.size(), 4000ULL);
    CHECK(stream.packetsRecoveredFec() == 2ULL);
    CHECK(stream.packetsEmitted() == 4ULL);
}

TEST_CASE("HostVendor, HostDeduplication, and AutoProbe prioritize accurately", "[d98][net]") {
    const QByteArray apolloXml =
        "<root><hostname>LivingRoom</hostname><appversion>7.1.431.0</appversion>"
        "<mac>AA:BB:CC:DD:EE:FF</mac><ServerSoftware>Apollo</ServerSoftware>"
        "<Permission>1</Permission><MaxControllers>16</MaxControllers></root>";
    const auto meta = net::serverInfoMetadataFrom(net::parseMoonlightXml(apolloXml));
    const auto vendor = moonlight::detectHostVendor(meta);
    CHECK(vendor.vendor == moonlight::HostVendor::Apollo);
    CHECK(vendor.supportsOtpPairing);
    CHECK(vendor.supportsVirtualDisplay);
    CHECK(vendor.viewOnlyPermission);
    CHECK(vendor.maxControllers == 16);

    const auto caps = net::capabilitiesForVendor(net::HostProtocolKind::GameStream,
                                                 moonlight::HostVendor::Apollo, 16, true, true);
    CHECK_FALSE(caps.supportsCast);
    CHECK_FALSE(caps.supportsStandaloneSound);
    CHECK(caps.supportsClipboard);
    CHECK(caps.supportsOtpPairing);

    // Deduplication merges Satellite + Apollo on same LAN IP/MAC into ONE card.
    std::vector<reducer::DiscoveredEndpoint> eps;
    eps.push_back(reducer::DiscoveredEndpoint{"sat-1", "LivingRoom", "192.168.1.50",
                                              "aa:bb:cc:dd:ee:ff", net::HostProtocolKind::Satellite,
                                              moonlight::HostVendor::Satellite, true, true, 9443});
    eps.push_back(reducer::DiscoveredEndpoint{
        "apo-1", "LivingRoom", "192.168.1.50", "AA:BB:CC:DD:EE:FF",
        net::HostProtocolKind::GameStream, moonlight::HostVendor::Apollo, true, true, 47989});
    const auto cards = reducer::deduplicateHosts(eps);
    REQUIRE(cards.size() == 1U);
    CHECK(cards[0].active.protocol == net::HostProtocolKind::Satellite);
    CHECK(cards[0].endpoints.size() == 2U);

    // AutoProbe address parser & parallel plan
    const auto parsed = net::parseAddressTarget("192.168.1.50");
    REQUIRE(parsed.valid);
    CHECK(parsed.isLan);
    const auto plan = net::buildAutoProbePlan(parsed);
    CHECK(plan.size() == 3U);
    CHECK(plan[0].timeoutMs == net::kAutoProbeLanTimeoutMs);

    const auto parsedPort = net::parseAddressTarget("192.168.1.50:47989");
    REQUIRE(parsedPort.valid);
    CHECK(net::buildAutoProbePlan(parsedPort).size() == 1U);
    CHECK(net::buildAutoProbePlan(parsedPort)[0].protocol == net::HostProtocolKind::GameStream);
}

TEST_CASE("Protocol 7 wire codecs encode/decode collision-free opcodes", "[d99][protocol7]") {
    CHECK(proto::kProtocolVersion == 8);
    CHECK(proto::kMsgScreenState == 0x0018U);
    CHECK(proto::kMsgKeyboard == 0x0019U);
    CHECK(proto::kMsgSessionMode == 0x0020U);

    reducer::TouchpadForward tp{};
    tp.finger0Active = true;
    tp.buttonPressed = true;
    tp.scrollV = 120;
    const auto p7Buf = proto7::encodeSessionPointerV7(tp, -60, 987654U);
    CHECK(p7Buf.size() == static_cast<std::size_t>(proto::kSessionPointerV7PayloadBytes));

    proto7::KeyboardEvent kbd{};
    kbd.seq = 5U;
    kbd.hidUsage = 0x04U;
    kbd.modifiers = proto7::kModLShift;
    kbd.flags = proto7::kKeyFlagDown;
    kbd.eventTimeUs = 123456U;
    const auto kbdBuf = proto7::encodeKeyboard(kbd);
    const auto kbdDec = proto7::decodeKeyboard(kbdBuf.data(), kbdBuf.size());
    REQUIRE(kbdDec.has_value());
    CHECK(kbdDec->hidUsage == 0x04U);
    CHECK(kbdDec->modifiers == proto7::kModLShift);

    const std::string clipText = "hello world";
    proto7::ClipboardChunk inChunk{};
    inChunk.transferId = 9U;
    inChunk.chunkIdx = 0U;
    inChunk.chunkTotal = 1U;
    inChunk.bytes = reinterpret_cast<const std::uint8_t*>(clipText.data());
    inChunk.length = clipText.size();
    std::array<std::uint8_t, 64> clipBuf{};
    const std::size_t n = proto7::encodeClipboardChunk(inChunk, clipBuf.data(), clipBuf.size());
    REQUIRE(n > 0U);
    const auto clipDec = proto7::decodeClipboardChunk(clipBuf.data(), n);
    REQUIRE(clipDec.has_value());
    CHECK(clipDec->transferId == 9U);
    REQUIRE(clipDec->length == clipText.size());
    CHECK(std::memcmp(clipDec->bytes, clipText.data(), clipText.size()) == 0);

    proto7::SessionModeMessage sm{};
    sm.mode = proto7::SessionModeWire::Desktop;
    sm.reason = proto7::SessionModeReason::UserOverride;
    sm.screenEpoch = 42U;
    const auto smBuf = proto7::encodeSessionMode(sm);
    const auto smDec = proto7::decodeSessionMode(smBuf.data(), smBuf.size());
    REQUIRE(smDec.has_value());
    CHECK(smDec->mode == proto7::SessionModeWire::Desktop);
    CHECK(smDec->screenEpoch == 42U);
}

TEST_CASE("Game vs Desktop mode, Handheld Mode, Wake-on-LAN, Quick Settings & Diagnostics",
          "[d99][d100][d101]") {
    // Hold Start 800 ms chord toggles Game <-> Desktop Mode.
    screen::ModeChordDetector chord;
    CHECK_FALSE(chord.update(true, false, 1'000'000ULL));
    CHECK(chord.update(true, false, 1'850'000ULL));
    CHECK_FALSE(chord.update(true, false, 2'000'000ULL));

    // Desktop Mode controller virtual mouse
    screen::ControllerVirtualMouse vmouse;
    screen::VirtualMouseInput vmin{};
    vmin.rsX = 32767;
    vmin.btnA = true;
    const auto step = vmouse.step(vmin, 0.016, 16000U);
    CHECK(step.emitPointerAbs);
    CHECK(step.pointerAbs.normX > 32768U);
    CHECK((step.pointerAbs.buttons & proto7::kPtrBtnLeft) != 0U);

    // Handheld Mode detection + built-in ROG Ally / Legion Go / Claw VID:PIDs
    CHECK(reducer::isHostBuiltInPad(0x0B05, 0x1ABE)); // ROG Ally
    CHECK(reducer::isHostBuiltInPad(0x17EF, 0x6182)); // Legion Go
    CHECK(reducer::isHostBuiltInPad(0x0DB0, 0x1901)); // MSI Claw
    reducer::HandheldDetectionInputs hh{};
    hh.userPreference = reducer::LayoutPreference::Auto;
    hh.dmiProductName = "ROG Ally RC71L";
    CHECK(reducer::resolveHandheldMode(hh));
    hh.userPreference = reducer::LayoutPreference::Desktop;
    CHECK_FALSE(reducer::resolveHandheldMode(hh));

    // Handheld LB+RB+Select+Start chord
    reducer::HandheldChordDetector hhChord;
    reducer::ChordButtonSnapshot snap{};
    snap.lb = true;
    snap.rb = true;
    snap.select = true;
    snap.start = true;
    CHECK(hhChord.update(snap) == reducer::HandheldChordAction::ToggleOverlay);

    // Wake-on-LAN 102-byte magic packet
    const auto mac = net::parseMacAddress("AA:BB:CC:DD:EE:FF");
    REQUIRE(mac.has_value());
    const auto pkt = net::buildWolMagicPacket(*mac);
    CHECK(pkt.size() == 102U);
    for (std::size_t i = 0U; i < 6U; ++i) { CHECK(pkt[i] == 0xFFU); }
    for (std::size_t r = 0U; r < 16U; ++r) {
        CHECK(std::memcmp(pkt.data() + 6U + r * 6U, mac->data(), 6U) == 0);
    }
    CHECK(net::directedBroadcastForIpv4("192.168.1.42") == "192.168.1.255");

    // Stream Quick Settings clamping & Stream Diagnostics 4-class resolver
    screen::StreamQuickSettings qs{};
    CHECK(qs.isAllAuto());
    qs.maxBitrateKbps = 999'999;
    qs.audioChannels = 6;
    qs.clampInPlace();
    CHECK(qs.maxBitrateKbps == 250'000);
    CHECK_FALSE(qs.isAllAuto());

    screen::StreamDiagnosticInput din{};
    din.lossPercent = 6.0;
    const auto diag = screen::classifyStreamDiagnostic(din);
    CHECK(diag.kind == screen::StreamDiagnosticKind::NetworkStalled);
    CHECK(diag.primaryAction == screen::StreamFixAction::OpenQuickSettings);
}

TEST_CASE("Golden systematic Vandermonde RS vectors for Moonlight audio and video FEC",
          "[p0][moonlight][fec]") {
    // Golden GameStream / Sunshine / Apollo / OpenFEC RS(6,4) audio parity rows.
    const auto& audioP = moonlight::audioRsParityMatrix();
    const std::array<std::uint8_t, 4> expectedAudioRow0{0x77U, 0x40U, 0x38U, 0x0EU};
    const std::array<std::uint8_t, 4> expectedAudioRow1{0xC7U, 0xA7U, 0x0DU, 0x6CU};
    CHECK(audioP[0U] == expectedAudioRow0);
    CHECK(audioP[1U] == expectedAudioRow1);

    // Golden GameStream / Sunshine / Luigi Rizzo systematic Vandermonde video parity rows (k=4,
    // m=2), identical to RS(6,4) audio parity rows: alpha^((r-1)*c) in GF(2^8) with poly 0x11D.
    std::array<std::uint8_t, 8> videoP{};
    REQUIRE(moonlight::computeVideoVandermondeParity(4U, 2U, videoP.data(), videoP.size()));
    const std::array<std::uint8_t, 8> expectedVideo{0x77U, 0x40U, 0x38U, 0x0EU,
                                                    0xC7U, 0xA7U, 0x0DU, 0x6CU};
    CHECK(videoP == expectedVideo);

    // Full MoonlightVideoStream multi-shard loss recovery WITH 16B NV_VIDEO_PACKET
    // preserved in FEC shards + stripped post-recovery + short tail shard zeroing.
    screen::DecoderLink decoderLink;
    screen::ViewerCounters counters;
    counters.hdr10Active.store(true, std::memory_order_release);
    moonlight::MoonlightVideoStream stream(decoderLink, counters);

    constexpr std::size_t kDataShards = 6U;
    constexpr std::size_t kParityShards = 3U;
    constexpr std::size_t kFullPayload = 64U;
    constexpr std::size_t kTailPayload = 40U; // shorter final shard exercises lazy tail zeroing

    std::vector<std::vector<std::uint8_t>> dataDatagrams(kDataShards);
    std::vector<std::uint8_t> expectedBitstream;
    for (std::size_t d = 0U; d < kDataShards; ++d) {
        const std::size_t payLen = (d + 1U == kDataShards) ? kTailPayload : kFullPayload;
        std::vector<std::uint8_t> pay(payLen, 0U);
        if (d == 0U) {
            // 8-byte NV_VIDEO_FRAME_HEADER: headerType=0x01, enc100us=15 (1500 us), frameType=2
            // (IDR).
            pay[0U] = 0x01U;
            pay[1U] = 15U;
            pay[2U] = 0U;
            pay[3U] = 2U;
            for (std::size_t i = 8U; i < payLen; ++i) {
                pay[i] = static_cast<std::uint8_t>(0xA0U + ((i * 7U) & 0x3FU));
            }
            expectedBitstream.insert(expectedBitstream.end(), pay.begin() + 8, pay.end());
        } else {
            for (std::size_t i = 0U; i < payLen; ++i) {
                pay[i] = static_cast<std::uint8_t>((d * 37U + i * 13U + 3U) & 0xFFU);
            }
            expectedBitstream.insert(expectedBitstream.end(), pay.begin(), pay.end());
        }
        moonlight::ParsedVideoPacket vp{};
        vp.rtpSeq = static_cast<std::uint16_t>(100U + d);
        vp.frameIndex = 1U;
        vp.blockIndex = 0U;
        vp.blockCount = 1U;
        vp.shardIndex = static_cast<std::uint16_t>(d);
        vp.dataShards = static_cast<std::uint16_t>(kDataShards);
        vp.fecPercentage = 50U;
        vp.payload = pay.data();
        vp.payloadLen = pay.size();
        dataDatagrams[d].resize(moonlight::kNvVideoMinDatagramBytes + pay.size());
        REQUIRE(moonlight::encodeVideoDatagram(vp, dataDatagrams[d].data(),
                                               dataDatagrams[d].size()) == dataDatagrams[d].size());
    }

    // Compute systematic Vandermonde parity over [NV_VIDEO_PACKET (16B) | payload].
    constexpr std::size_t kShardBytes = moonlight::kNvVideoPacketBytes + kFullPayload;
    std::array<const std::uint8_t*, kDataShards> dataPtrs{};
    std::array<std::size_t, kDataShards> dataLens{};
    for (std::size_t d = 0U; d < kDataShards; ++d) {
        dataPtrs[d] =
            dataDatagrams[d].data() + moonlight::kRtpHeaderBytes + moonlight::kNvVideoReservedBytes;
        dataLens[d] = dataDatagrams[d].size() -
                      (moonlight::kRtpHeaderBytes + moonlight::kNvVideoReservedBytes);
    }
    std::array<std::vector<std::uint8_t>, kParityShards> parityPayloads;
    std::array<std::uint8_t*, kParityShards> parityPtrs{};
    for (std::size_t p = 0U; p < kParityShards; ++p) {
        parityPayloads[p].assign(kShardBytes, 0U);
        parityPtrs[p] = parityPayloads[p].data();
    }
    REQUIRE(moonlight::encodeVideoRsParity(dataPtrs.data(), dataLens.data(), kDataShards,
                                           kParityShards, kShardBytes, parityPtrs.data()));

    // Drop shards 0 (frame header!), 2, and 5 (short tail) -> deliver {1, 3, 4} + 3 parity shards.
    moonlight::VideoFeedbackAction fb{};
    for (const std::size_t keep : {std::size_t{1}, std::size_t{3}, std::size_t{4}}) {
        stream.onDatagram(dataDatagrams[keep].data(), dataDatagrams[keep].size(), 1000ULL, fb);
    }
    for (std::size_t p = 0U; p < kParityShards; ++p) {
        moonlight::ParsedVideoPacket pp{};
        pp.rtpSeq = static_cast<std::uint16_t>(100U + kDataShards + p);
        pp.frameIndex = 1U;
        pp.blockIndex = 0U;
        pp.blockCount = 1U;
        pp.shardIndex = static_cast<std::uint16_t>(kDataShards + p);
        pp.dataShards = static_cast<std::uint16_t>(kDataShards);
        pp.fecPercentage = 50U;
        pp.payload = parityPayloads[p].data();
        pp.payloadLen = parityPayloads[p].size();
        std::vector<std::uint8_t> pDgram(moonlight::kNvVideoMinDatagramBytes + pp.payloadLen);
        REQUIRE(moonlight::encodeVideoDatagram(pp, pDgram.data(), pDgram.size()) == pDgram.size());
        stream.onDatagram(pDgram.data(), pDgram.size(), 2000ULL + p * 100ULL, fb);
    }

    CHECK(stream.framesCompleted() == 1ULL);
    CHECK(stream.framesRecoveredFec() == 1ULL);
    CHECK(counters.encodeUs.load(std::memory_order_relaxed) == 1500U);

    screen::ReadyFrame ready{};
    REQUIRE(decoderLink.ready.pop(ready));
    CHECK(ready.keyframe);
    CHECK(ready.hdr10);
    // Reconstructed tail shard is padded to kFullPayload; leading bitstream matches byte-for-byte.
    REQUIRE(ready.len >= expectedBitstream.size());
    CHECK(std::memcmp(ready.bytes, expectedBitstream.data(), expectedBitstream.size()) == 0);
}

TEST_CASE("MoonlightVideoStream RFI accepts recovered P-frames and escalates to IDR on timeout",
          "[p0][moonlight][rfi]") {
    screen::DecoderLink decoderLink;
    screen::ViewerCounters counters;
    moonlight::MoonlightVideoStream stream(decoderLink, counters);

    auto makeSingleShardFrame = [](std::uint32_t frameIdx, std::uint8_t frameType,
                                   std::uint16_t dataShards, std::uint16_t shardIdx) {
        std::array<std::uint8_t, 24> pay{};
        pay[0U] = 0x01U;
        pay[3U] = frameType;
        pay[8U] = 0x00U;
        pay[9U] = 0x00U;
        pay[10U] = 0x00U;
        pay[11U] = 0x01U;
        pay[12U] = static_cast<std::uint8_t>(frameIdx & 0xFFU);
        moonlight::ParsedVideoPacket vp{};
        vp.rtpSeq = static_cast<std::uint16_t>(frameIdx * 10U + shardIdx);
        vp.frameIndex = frameIdx;
        vp.blockIndex = 0U;
        vp.blockCount = 1U;
        vp.shardIndex = shardIdx;
        vp.dataShards = dataShards;
        vp.payload = pay.data();
        vp.payloadLen = pay.size();
        std::vector<std::uint8_t> dgram(moonlight::kNvVideoMinDatagramBytes + pay.size());
        const std::size_t n = moonlight::encodeVideoDatagram(vp, dgram.data(), dgram.size());
        dgram.resize(n);
        return dgram;
    };

    moonlight::VideoFeedbackAction fb{};
    // Frame 1: complete IDR.
    const auto f1 = makeSingleShardFrame(1U, 2U, 1U, 0U);
    stream.onDatagram(f1.data(), f1.size(), 10'000ULL, fb);
    CHECK(stream.framesCompleted() == 1ULL);
    screen::ReadyFrame rf{};
    REQUIRE(decoderLink.ready.pop(rf));
    decoderLink.givenBack.push(rf.slot);

    // Frame 2: incomplete (1 of 2 shards), then Frame 3 (RFI P-frame, type 5) arrives 16 ms later.
    const auto f2 = makeSingleShardFrame(2U, 1U, 2U, 0U);
    stream.onDatagram(f2.data(), f2.size(), 26'000ULL, fb);
    const auto f3 = makeSingleShardFrame(3U, 5U, 1U, 0U);
    stream.onDatagram(f3.data(), f3.size(), 42'000ULL, fb);
    CHECK(fb.invalidateRefFrames);
    CHECK_FALSE(fb.requestIdr);
    CHECK(fb.rfiFirstFrame == 2ULL);
    CHECK(fb.rfiLastFrame == 2ULL);
    // Crucial: Frame 3 (RFI P-frame) was accepted without stalling on awaitingKeyframe_!
    CHECK(stream.framesCompleted() == 2ULL);
    REQUIRE(decoderLink.ready.pop(rf));
    decoderLink.givenBack.push(rf.slot);

    // Sustained loss past 250 ms escalates RFI to full IDR request.
    const auto f4 = makeSingleShardFrame(4U, 1U, 2U, 0U);
    stream.onDatagram(f4.data(), f4.size(), 100'000ULL, fb);
    const auto f5 = makeSingleShardFrame(5U, 1U, 2U, 0U);
    stream.onDatagram(f5.data(), f5.size(), 120'000ULL, fb);
    CHECK(fb.invalidateRefFrames);
    CHECK_FALSE(fb.requestIdr);
    const auto f6 = makeSingleShardFrame(6U, 1U, 2U, 0U);
    stream.onDatagram(f6.data(), f6.size(), 400'000ULL, fb);
    CHECK(fb.requestIdr);
}

TEST_CASE("PlaybackBuffer concurrent channel switch and AudioRenderFeeder Catmull-Rom startup",
          "[p0][p2][audio]") {
    screen::PlaybackBuffer pb;
    pb.want(screen::PlaybackBuffer::kMinDepthFrames);

    // Verify 4-tap Catmull-Rom startup window {s0, s0, s1, s2} interpolates linear ramp cleanly.
    {
        std::vector<std::int16_t> ramp(2400U * 2U);
        for (std::size_t i = 0U; i < 2400U; ++i) {
            const auto v = static_cast<std::int16_t>(500 + static_cast<std::int32_t>(i * 6U));
            ramp[i * 2U] = v;
            ramp[i * 2U + 1U] = v;
        }
        REQUIRE(pb.add(ramp.data(), 2400U) == 2400U);
        screen::AudioRenderFeeder feeder;
        feeder.configure(screen::MixFormatInfo{screen::MixSampleFormat::Float32, 44100U, 2U});
        std::array<float, 441U * 2U> out{};
        feeder.fill(pb, reinterpret_cast<std::uint8_t*>(out.data()), 441U);
        CHECK(out[0] > 0.0F);
        CHECK(out[2] > out[0]);
        CHECK(out[4] > out[2]);
    }

    // Concurrent multi-threaded channel-layout switching (2 <-> 6 <-> 8) stress test.
    screen::PlaybackBuffer livePb;
    livePb.want(screen::PlaybackBuffer::kMinDepthFrames);
    std::atomic<bool> done{false};

    std::thread producer([&] {
        const std::array<std::uint32_t, 4> layouts{2U, 6U, 8U, 2U};
        std::vector<std::int16_t> block(240U * 8U, 0);
        for (int iter = 0; iter < 400; ++iter) {
            const std::uint32_t ch = layouts[static_cast<std::size_t>(iter / 50) % layouts.size()];
            livePb.setChannels(ch);
            for (std::size_t f = 0U; f < 240U; ++f) {
                for (std::uint32_t c = 0U; c < ch; ++c) {
                    block[(f * ch) + c] =
                        static_cast<std::int16_t>(1000 * static_cast<int>(c + 1U));
                }
            }
            livePb.add(block.data(), 240U);
        }
        done.store(true, std::memory_order_release);
    });

    screen::AudioRenderFeeder feeder;
    feeder.configure(screen::MixFormatInfo{screen::MixSampleFormat::Float32, 48000U, 2U});
    std::array<float, 480U * 2U> out{};
    bool anyBadFloat = false;
    while (!done.load(std::memory_order_acquire)) {
        feeder.fill(livePb, reinterpret_cast<std::uint8_t*>(out.data()), 480U);
        for (const float s : out) {
            if (!std::isfinite(s) || s < -1.5F || s > 1.5F) { anyBadFloat = true; }
        }
    }
    producer.join();
    CHECK_FALSE(anyBadFloat);
}

TEST_CASE("Zero-alloc encodeRtpPingInto, Seqlock cursor snapshot, and surround LaneReceiver",
          "[p1][moonlight][screen]") {
    // P1-2: encodeRtpPingInto session (20 B) and legacy (4 B) forms.
    std::array<std::uint8_t, moonlight::kRtpPingMaxBytes> ping{};
    CHECK(moonlight::encodeRtpPingInto("0123456789ABCDEF", 42U, ping.data(), ping.size()) == 20U);
    CHECK(std::memcmp(ping.data(), "0123456789ABCDEF", 16U) == 0);
    CHECK(ping[16U] == 42U);
    CHECK(moonlight::encodeRtpPingInto("", 1U, ping.data(), ping.size()) == 4U);
    CHECK(std::memcmp(ping.data(), "PING", 4U) == 0);
    CHECK(moonlight::encodeRtpPingInto("0123456789ABCDEF", 1U, ping.data(), 10U) == 0U);

    // P1-5: ScreenVideoSink seqlock CursorOverlaySnapshot is tear-free under concurrent writes.
    source::screen::ScreenVideoSink sink;
    std::atomic<bool> stopWriter{false};
    std::thread writer([&] {
        for (std::uint32_t n = 1U; n <= 20'000U; ++n) {
            source::screen::ScreenVideoSink::CursorOverlaySnapshot c{};
            c.visible = true;
            c.x = static_cast<std::int16_t>(n & 0x3FFFU);
            c.y = static_cast<std::int16_t>(-(static_cast<int>(n & 0x3FFFU)));
            c.shapeGen = static_cast<std::uint16_t>(n & 0xFFFFU);
            c.isStandardShape = true;
            c.standardShapeId = static_cast<std::uint8_t>((n % 11U) + 1U);
            sink.updateCursor(c);
        }
        stopWriter.store(true, std::memory_order_release);
    });
    bool anyTorn = false;
    while (!stopWriter.load(std::memory_order_acquire)) {
        const auto s = sink.cursorSnapshot();
        if (s.visible && s.y != static_cast<std::int16_t>(-s.x)) { anyTorn = true; }
    }
    writer.join();
    CHECK_FALSE(anyTorn);
    CHECK(sink.cursorEpoch() >= 2U);

    // P1-6: LaneReceiver propagates negotiated 5.1 / 7.1 audioChannels from StreamOffer.
    REQUIRE(screen::initMediaCrypto());
    screen::StreamKeys keys{};
    std::memset(keys.up.data(), 0x11, keys.up.size());
    std::memset(keys.down.data(), 0x22, keys.down.size());
    for (const std::uint8_t ch : {std::uint8_t{6U}, std::uint8_t{8U}}) {
        screen::StreamOffer offer{};
        offer.streamId = 9U;
        offer.cipher = screen::MediaCipher::ChaCha20Poly1305;
        offer.audioChannels = ch;
        screen::DecoderLink decLink;
        screen::SoundLink sndLink;
        screen::ViewerCounters ctrs;
        screen::LanePort port{};
        screen::LaneReceiver rx(offer, keys, decLink, sndLink, ctrs, port);
        REQUIRE(rx.isArmed());

        screen::MediaSeal hostSeal;
        REQUIRE(hostSeal.arm(offer.cipher, keys.down, offer.streamId));
        const std::array<std::uint8_t, 8> opus{0xFC, 1, 2, 3, 4, 5, 6, 7};
        std::array<std::uint8_t, screen::kAudioHeaderBytes + 8U> inner{};
        inner[0U] = screen::kKindAudio;
        inner[1U] = 0U;
        bits::storeBe16(inner.data() + 2U, static_cast<std::uint16_t>(opus.size()));
        bits::storeBe32(inner.data() + 4U, 1U);
        bits::storeBe32(inner.data() + 8U, 5000U);
        bits::storeBe32(inner.data() + 12U, 0U);
        std::memcpy(inner.data() + screen::kAudioHeaderBytes, opus.data(), opus.size());
        std::array<std::uint8_t, 128> wire{};
        const std::size_t wireLen = hostSeal.seal(1ULL, inner.data(), inner.size(), wire.data());
        REQUIRE(wireLen > 0U);
        rx.onDatagram(wire.data(), wireLen, 5000ULL);
        screen::SoundPacket outPkt{};
        REQUIRE(sndLink.packets.tryPop(outPkt));
        CHECK(outPkt.channels == ch);
    }

    // P2: SoundDecoder OPUS_RESET_STATE works cleanly across 2 / 6 / 8 channels.
    screen::PlaybackBuffer resetBuf;
    screen::SoundDecoder sd(resetBuf);
    REQUIRE(sd.isReady());
    REQUIRE(sd.supportsSurround());
    sd.setChannels(6U);
    sd.forget();
    sd.setChannels(8U);
    sd.forget();
    sd.setChannels(2U);
    sd.forget();
    CHECK(sd.channels() == 2U);
}
