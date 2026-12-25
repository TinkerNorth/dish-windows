// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Byte-for-byte verification of dish::screen against the cross-fleet contract
// vectors in tests/fixtures/screen-vectors/screen_vectors.h (screen-v1.json).

#include "core/screen/FrameStore.h"
#include "core/screen/MediaCrypto.h"
#include "core/screen/ScreenWire.h"
#include "core/screen/ShardRebuild.h"
#include "fixtures/screen-vectors/screen_vectors.h"

#include <catch2/catch_test_macros.hpp>
#include <sodium.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace scr = dish::screen;
namespace vec = screen_vectors;

namespace {

std::uint8_t hexNibble(char c) {
    if (c >= '0' && c <= '9') { return static_cast<std::uint8_t>(c - '0'); }
    if (c >= 'a' && c <= 'f') { return static_cast<std::uint8_t>(c - 'a' + 10); }
    if (c >= 'A' && c <= 'F') { return static_cast<std::uint8_t>(c - 'A' + 10); }
    FAIL_CHECK("invalid hex digit");
    return 0U;
}

std::vector<std::uint8_t> fromHex(const char* hex) {
    const std::string_view sv(hex);
    REQUIRE(sv.size() % 2U == 0U);
    std::vector<std::uint8_t> out(sv.size() / 2U);
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = static_cast<std::uint8_t>((static_cast<unsigned>(hexNibble(sv[i * 2U])) << 4U) |
                                           static_cast<unsigned>(hexNibble(sv[(i * 2U) + 1U])));
    }
    return out;
}

std::string toHex(const std::uint8_t* data, std::size_t len) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(len * 2U, '0');
    for (std::size_t i = 0; i < len; ++i) {
        const auto byte = static_cast<unsigned int>(data[i]);
        out[i * 2U] = kHex[(byte >> 4U) & 0x0FU];
        out[(i * 2U) + 1U] = kHex[byte & 0x0FU];
    }
    return out;
}

std::string sha256Hex(const std::uint8_t* data, std::size_t len) {
    std::array<std::uint8_t, crypto_hash_sha256_BYTES> digest{};
    crypto_hash_sha256(digest.data(), data, len);
    return toHex(digest.data(), digest.size());
}

std::vector<std::uint8_t> makePattern(std::uint32_t length, std::uint32_t seed) {
    std::vector<std::uint8_t> out(length);
    for (std::uint32_t i = 0; i < length; ++i) {
        out[i] = static_cast<std::uint8_t>(((i * 131U) + ((i >> 8U) * 17U) + seed) & 0xFFU);
    }
    return out;
}

scr::StreamKeys deriveVectorKeys() {
    REQUIRE(scr::initMediaCrypto());
    const auto pairing = fromHex(vec::kPairingKey);
    const auto streamSaltBytes = fromHex(vec::kStreamSalt);
    const auto viewerSaltBytes = fromHex(vec::kViewerSalt);
    REQUIRE(pairing.size() == scr::kMediaKeyBytes);
    REQUIRE(streamSaltBytes.size() == scr::kMediaSaltBytes);
    REQUIRE(viewerSaltBytes.size() == scr::kMediaSaltBytes);

    scr::StreamSalt streamSalt{};
    std::memcpy(streamSalt.data(), streamSaltBytes.data(), streamSalt.size());
    scr::ViewerSalt viewerSalt;
    viewerSalt.copyFrom(viewerSaltBytes.data());

    scr::StreamKeys keys;
    scr::deriveMediaKeys(pairing.data(), streamSalt, viewerSalt, vec::kStreamId, keys);
    return keys;
}

} // namespace

TEST_CASE("screen vectors: HKDF media keys and viewer tag match byte-for-byte",
          "[screen][vectors]") {
    REQUIRE(scr::initMediaCrypto());
    const auto viewerSaltBytes = fromHex(vec::kViewerSalt);
    scr::ViewerSalt viewerSalt;
    viewerSalt.copyFrom(viewerSaltBytes.data());

    const scr::ViewerTag tag = scr::viewerTagOf(viewerSalt);
    CHECK(toHex(tag.data(), tag.size()) == vec::kViewerTag);

    const scr::StreamKeys keys = deriveVectorKeys();
    CHECK(toHex(keys.up.data(), keys.up.size()) == vec::kUpKey);
    CHECK(toHex(keys.down.data(), keys.down.size()) == vec::kDownKey);
}

TEST_CASE("screen vectors: every sealed datagram matches under ChaCha20-Poly1305 and AES-256-GCM",
          "[screen][vectors]") {
    const scr::StreamKeys keys = deriveVectorKeys();
    for (const vec::Datagram& d : vec::kDatagrams) {
        INFO("vector: " << d.name << " aead=" << d.aead);
        scr::MediaCipher cipher = scr::MediaCipher::ChaCha20Poly1305;
        REQUIRE(scr::parseMediaCipher(d.aead, cipher));
        if (cipher == scr::MediaCipher::Aes256Gcm && !scr::hasHardwareAes()) { continue; }

        const auto inner = fromHex(d.inner);
        const auto expectedDatagram = fromHex(d.datagram);

        scr::MediaSeal seal;
        REQUIRE(seal.arm(cipher, d.up ? keys.up : keys.down, vec::kStreamId));

        // 1. Seal inner -> exact wire datagram.
        std::array<std::uint8_t, scr::kMediaDatagramMaxBytes> out{};
        const std::size_t sealedLen =
            seal.seal(d.packetNumber, inner.data(), inner.size(), out.data());
        REQUIRE(sealedLen == expectedDatagram.size());
        CHECK(toHex(out.data(), sealedLen) == d.datagram);

        // 2. Open wire datagram -> exact inner bytes.
        std::vector<std::uint8_t> wireCopy = expectedDatagram;
        std::uint64_t pktNo = 0ULL;
        REQUIRE(seal.readHeader(wireCopy.data(), wireCopy.size(), pktNo));
        CHECK(pktNo == d.packetNumber);
        const std::uint8_t* opened = nullptr;
        std::size_t openedLen = 0U;
        REQUIRE(seal.open(wireCopy.data(), wireCopy.size(), opened, openedLen));
        REQUIRE(openedLen == inner.size());
        CHECK(toHex(opened, openedLen) == d.inner);

        // 3. Round-trip every message codec (especially all 40-byte M7/M8 REPORT variants).
        std::array<std::uint8_t, scr::kMediaInnerMaxBytes> reencoded{};
        if (std::string_view(d.name).starts_with("report")) {
            scr::Report report{};
            REQUIRE(scr::decodeReport(opened, openedLen, report));
            const std::size_t reLen = scr::encodeReport(reencoded.data(), report);
            REQUIRE(reLen == inner.size());
            CHECK(toHex(reencoded.data(), reLen) == d.inner);
            if (std::string_view(d.name) == "report-nothing-to-echo") {
                CHECK(report.needKeyframe);
                CHECK(report.echoSendTimeUs == 0U);
                CHECK(report.echoArrivalUs == 0U);
                CHECK(report.holdUs == scr::kReportFieldSaturated);
            } else if (std::string_view(d.name) == "report-behind") {
                CHECK(report.behind);
                CHECK(report.decode10us == 2150U);
            } else if (std::string_view(d.name) == "report-slowest-decode") {
                CHECK(report.behind);
                CHECK(report.pipelineUs == scr::kReportFieldSaturated);
                CHECK(report.decode10us == scr::kReportFieldSaturated);
            } else if (std::string_view(d.name) == "report-gap-unseen") {
                CHECK(report.gap);
                CHECK(report.needKeyframe);
                CHECK(report.neededCount == 0U);
                CHECK(report.gapFrame == 1U);
            }
        } else if (std::string_view(d.name) == "ping") {
            const std::uint32_t seq = dish::bits::loadBe32(opened + 4);
            const std::uint64_t ts = dish::bits::loadBe64(opened + 8);
            const std::size_t reLen = scr::encodePing(reencoded.data(), seq, ts);
            REQUIRE(reLen == inner.size());
            CHECK(toHex(reencoded.data(), reLen) == d.inner);
        } else if (std::string_view(d.name) == "pong") {
            scr::Pong pong{};
            REQUIRE(scr::decodePong(opened, openedLen, pong));
            CHECK(pong.seq == 1U);
        } else if (std::string_view(d.name).starts_with("probe-ack")) {
            scr::Probe probe{};
            probe.probeId = dish::bits::loadBe16(opened + 2);
            const std::uint16_t dgramBytes = dish::bits::loadBe16(opened + 4);
            std::memcpy(probe.token.data(), opened + 6, scr::kProbeTokenBytes);
            const std::size_t reLen = scr::encodeProbeAck(reencoded.data(), probe, dgramBytes);
            REQUIRE(reLen == inner.size());
            CHECK(toHex(reencoded.data(), reLen) == d.inner);
        } else if (std::string_view(d.name).starts_with("probe-")) {
            scr::Probe probe{};
            REQUIRE(scr::decodeProbe(opened, openedLen, probe));
        } else if (std::string_view(d.name).starts_with("idle")) {
            scr::Idle idle{};
            REQUIRE(scr::decodeIdle(opened, openedLen, idle));
            CHECK(idle.cannotCapture == (std::string_view(d.name) == "idle-blocked"));
        } else if (std::string_view(d.name).starts_with("end")) {
            std::uint8_t reason = 0U;
            REQUIRE(scr::decodeEnd(opened, openedLen, reason));
            CHECK(reason == static_cast<std::uint8_t>(scr::EndReason::AppExited));
        } else if (std::string_view(d.name).starts_with("audio")) {
            scr::AudioHeader audio{};
            REQUIRE(scr::decodeAudio(opened, openedLen, audio));
            const bool expectRedundant = std::string_view(d.name) == "audio-redundant";
            CHECK((audio.previousBytes > 0U) == expectRedundant);
        }
    }
}

TEST_CASE("screen vectors: shard plans match contract table exactly", "[screen][vectors]") {
    for (const vec::Plan& p : vec::kPlans) {
        INFO("frameBytes=" << p.frameBytes << " shardLimit=" << p.shardLimit);
        scr::ShardPlan plan{};
        REQUIRE(scr::planFrameForLimit(p.frameBytes, p.shardLimit, plan));
        CHECK(plan.dataShards == p.dataShards);
        CHECK(plan.shardBytes == p.shardSize);
        CHECK(plan.blocks == p.blocks);
        REQUIRE(p.blockData.size() == plan.blocks);
        for (std::uint32_t b = 0; b < plan.blocks; ++b) {
            CHECK(plan.blockDataShards(b) == p.blockData[b]);
        }
    }
}

TEST_CASE("screen vectors: GF(256) Cauchy parity rows match byte-for-byte", "[screen][vectors]") {
    for (const vec::Parity& pv : vec::kParity) {
        INFO("k=" << pv.blockDataShards << " s=" << pv.shardSize);
        REQUIRE(pv.data.size() == pv.blockDataShards);
        std::vector<std::uint8_t> block(static_cast<std::size_t>(pv.blockDataShards) * pv.shardSize,
                                        0U);
        for (std::uint32_t i = 0; i < pv.blockDataShards; ++i) {
            const auto shard = fromHex(pv.data[i]);
            REQUIRE(shard.size() <= pv.shardSize);
            std::memcpy(block.data() + (static_cast<std::size_t>(i) * pv.shardSize), shard.data(),
                        shard.size());
        }
        std::vector<std::uint8_t> parityOut(pv.shardSize, 0U);
        for (const vec::ParityRow& row : pv.rows) {
            scr::computeParityRow(block.data(), pv.shardSize, pv.blockDataShards, pv.shardSize,
                                  static_cast<std::uint8_t>(row.row), parityOut.data());
            CHECK(toHex(parityOut.data(), parityOut.size()) == row.parity);
        }
    }
}

TEST_CASE("screen vectors: Cauchy Reed-Solomon rebuild recovers exact block SHA-256",
          "[screen][vectors]") {
    for (const vec::Rebuild& rv : vec::kRebuilds) {
        INFO("k=" << rv.blockDataShards << " s=" << rv.shardSize
                  << " lost=" << rv.lostPositions.size());
        const std::uint32_t totalBytes = rv.blockDataShards * rv.shardSize;
        std::vector<std::uint8_t> expected(totalBytes, 0U);
        for (std::uint32_t pos = 0; pos < rv.blockDataShards; ++pos) {
            const auto shard = makePattern(rv.shardSize, rv.seed + pos);
            std::memcpy(expected.data() + (static_cast<std::size_t>(pos) * rv.shardSize),
                        shard.data(), rv.shardSize);
        }
        REQUIRE(sha256Hex(expected.data(), expected.size()) == rv.dataSha256);

        std::vector<std::uint8_t> work = expected;
        scr::MissingShards missing{};
        REQUIRE(rv.lostPositions.size() == rv.parity.size());
        for (const std::uint16_t pos : rv.lostPositions) {
            std::memset(work.data() + (static_cast<std::size_t>(pos) * rv.shardSize), 0xA5,
                        rv.shardSize);
            missing.positions[missing.count++] = static_cast<std::uint8_t>(pos);
        }

        std::vector<std::uint8_t> parityBuf(rv.parity.size() * rv.shardSize, 0U);
        std::vector<std::uint8_t> parityRows(rv.parity.size(), 0U);
        for (std::size_t i = 0; i < rv.parity.size(); ++i) {
            const auto bytes = fromHex(rv.parity[i].parity);
            REQUIRE(bytes.size() == rv.shardSize);
            std::memcpy(parityBuf.data() + (i * rv.shardSize), bytes.data(), rv.shardSize);
            parityRows[i] = static_cast<std::uint8_t>(rv.parity[i].row);
        }

        scr::rebuildBlock(scr::BlockShards{work.data(), rv.shardSize, rv.blockDataShards,
                                           parityBuf.data(), rv.shardSize, parityRows.data(),
                                           rv.shardSize},
                          missing);
        CHECK(sha256Hex(work.data(), work.size()) == rv.dataSha256);
    }
}

TEST_CASE("screen vectors: VIDEO flights seal byte-exact and reassemble in FrameStore",
          "[screen][vectors]") {
    const scr::StreamKeys keys = deriveVectorKeys();
    for (const vec::Flight& f : vec::kFlights) {
        INFO("flight: " << f.name << " aead=" << f.aead);
        scr::MediaCipher cipher = scr::MediaCipher::ChaCha20Poly1305;
        REQUIRE(scr::parseMediaCipher(f.aead, cipher));
        if (cipher == scr::MediaCipher::Aes256Gcm && !scr::hasHardwareAes()) { continue; }

        scr::ShardPlan plan{};
        REQUIRE(scr::planFrameForLimit(f.frameBytes, f.shardLimit, plan));
        CHECK(plan.dataShards == f.dataShards);
        CHECK(plan.shardBytes == f.shardSize);
        CHECK(plan.blocks == f.blocks);

        const auto frameData = makePattern(f.frameBytes, f.seed);

        scr::MediaSeal seal;
        REQUIRE(seal.arm(cipher, keys.down, vec::kStreamId));

        scr::FrameStore store(f.frameBytes);
        std::array<std::uint8_t, scr::kMediaInnerMaxBytes> inner{};
        std::array<std::uint8_t, scr::kMediaDatagramMaxBytes> dgram{};
        crypto_hash_sha256_state shardsHash{};
        crypto_hash_sha256_state dgramsHash{};
        crypto_hash_sha256_init(&shardsHash);
        crypto_hash_sha256_init(&dgramsHash);

        // Prepare padded data shards for parity computation.
        std::vector<std::uint8_t> padded(
            static_cast<std::size_t>(plan.dataShards) * plan.shardBytes, 0U);
        for (std::uint32_t i = 0; i < plan.dataShards; ++i) {
            const std::uint32_t len = plan.dataShardBytes(i);
            std::memcpy(padded.data() + (static_cast<std::size_t>(i) * plan.shardBytes),
                        frameData.data() + (static_cast<std::size_t>(i) * plan.shardBytes), len);
        }

        const std::uint32_t totalShards = plan.dataShards + f.parityShards;
        std::vector<std::uint8_t> parityRow(plan.shardBytes, 0U);
        bool completed = false;
        for (std::uint32_t s = 0; s < totalShards; ++s) {
            scr::VideoHeader hdr{};
            hdr.keyframe = (f.flags & scr::kVideoFlagKeyframe) != 0U;
            hdr.repair = (f.flags & scr::kVideoFlagRepair) != 0U;
            hdr.frame = f.frame;
            hdr.refFrame = f.refFrame;
            hdr.frameBytes = f.frameBytes;
            hdr.dataShards = static_cast<std::uint16_t>(plan.dataShards);
            hdr.parityShards = static_cast<std::uint16_t>(f.parityShards);
            hdr.shard = static_cast<std::uint16_t>(s);
            hdr.sendTimeUs = f.sendTimeUsBase + (s * f.sendTimeUsStep);
            hdr.captureAgeUs = f.captureAgeUs;

            const std::size_t hdrLen = scr::encodeVideoHeader(inner.data(), hdr);
            std::size_t shardLen = 0U;
            if (s < plan.dataShards) {
                shardLen = plan.dataShardBytes(s);
                std::memcpy(inner.data() + hdrLen,
                            frameData.data() + (static_cast<std::size_t>(s) * plan.shardBytes),
                            shardLen);
            } else {
                const std::uint32_t p = s - plan.dataShards;
                const std::uint32_t block = p % plan.blocks;
                const std::uint32_t row = p / plan.blocks;
                scr::computeParityRow(padded.data() +
                                          (static_cast<std::size_t>(block) * plan.shardBytes),
                                      static_cast<std::size_t>(plan.blocks) * plan.shardBytes,
                                      plan.blockDataShards(block), plan.shardBytes,
                                      static_cast<std::uint8_t>(row), parityRow.data());
                shardLen = plan.shardBytes;
                std::memcpy(inner.data() + hdrLen, parityRow.data(), shardLen);
            }
            crypto_hash_sha256_update(&shardsHash, inner.data() + hdrLen, shardLen);

            const std::size_t sealedLen =
                seal.seal(f.firstPacketNumber + s, inner.data(), hdrLen + shardLen, dgram.data());
            REQUIRE(sealedLen > 0U);
            crypto_hash_sha256_update(&dgramsHash, dgram.data(), sealedLen);
            if (s == 0U) { CHECK(toHex(dgram.data(), sealedLen) == f.firstDatagram); }
            if (s + 1U == totalShards) { CHECK(toHex(dgram.data(), sealedLen) == f.lastDatagram); }

            // Feed through FrameStore after opening the sealed datagram.
            const std::uint8_t* opened = nullptr;
            std::size_t openedLen = 0U;
            REQUIRE(seal.open(dgram.data(), sealedLen, opened, openedLen));
            scr::VideoHeader decodedHdr{};
            const std::uint8_t* shardPtr = nullptr;
            std::size_t decodedShardLen = 0U;
            REQUIRE(scr::decodeVideo(opened, openedLen, decodedHdr, shardPtr, decodedShardLen));
            const scr::Placed placed =
                store.place(decodedHdr, shardPtr, decodedShardLen, 1000ULL + s);
            if (placed == scr::Placed::Completed) { completed = true; }
        }

        std::array<std::uint8_t, crypto_hash_sha256_BYTES> shardsDigest{};
        std::array<std::uint8_t, crypto_hash_sha256_BYTES> dgramsDigest{};
        crypto_hash_sha256_final(&shardsHash, shardsDigest.data());
        crypto_hash_sha256_final(&dgramsHash, dgramsDigest.data());
        CHECK(toHex(shardsDigest.data(), shardsDigest.size()) == f.shardsSha256);
        CHECK(toHex(dgramsDigest.data(), dgramsDigest.size()) == f.datagramsSha256);

        REQUIRE(completed);
        scr::ReadyFrame ready{};
        if ((f.flags & scr::kVideoFlagKeyframe) != 0U) {
            REQUIRE(store.nextReady(ready));
            REQUIRE(ready.len == frameData.size());
            CHECK(std::memcmp(ready.bytes, frameData.data(), ready.len) == 0);
        }
    }
}

TEST_CASE("screen vectors: REPAIR sequences decode and rebuild damaged frames",
          "[screen][vectors]") {
    const scr::StreamKeys keys = deriveVectorKeys();
    for (const vec::Repair& r : vec::kRepairs) {
        INFO("repair: " << r.name << " aead=" << r.aead);
        scr::MediaCipher cipher = scr::MediaCipher::ChaCha20Poly1305;
        REQUIRE(scr::parseMediaCipher(r.aead, cipher));
        if (cipher == scr::MediaCipher::Aes256Gcm && !scr::hasHardwareAes()) { continue; }

        scr::MediaSeal upSeal;
        scr::MediaSeal downSeal;
        REQUIRE(upSeal.arm(cipher, keys.up, vec::kStreamId));
        REQUIRE(downSeal.arm(cipher, keys.down, vec::kStreamId));

        // Verify the GAP report vector round-trips cleanly.
        auto reportWire = fromHex(r.reportDatagram);
        const std::uint8_t* reportInner = nullptr;
        std::size_t reportInnerLen = 0U;
        REQUIRE(upSeal.open(reportWire.data(), reportWire.size(), reportInner, reportInnerLen));
        CHECK(toHex(reportInner, reportInnerLen) == r.report);

        scr::Report report{};
        REQUIRE(scr::decodeReport(reportInner, reportInnerLen, report));
        REQUIRE(report.gap);

        // Find the referenced flight (frame geometry is cipher-independent).
        const vec::Flight* flight = nullptr;
        for (const vec::Flight& candidate : vec::kFlights) {
            if (std::string_view(candidate.name) == r.flight) {
                flight = &candidate;
                break;
            }
        }
        REQUIRE(flight != nullptr);

        scr::ShardPlan plan{};
        REQUIRE(scr::planFrameForLimit(flight->frameBytes, flight->shardLimit, plan));
        const auto frameData = makePattern(flight->frameBytes, flight->seed);
        scr::FrameStore store(flight->frameBytes);

        // Drop `report.needed[b]` data shards from each block b (or all shards when
        // neededCount==0).
        for (std::uint32_t b = 0; b < plan.blocks; ++b) {
            const std::uint32_t count = plan.blockDataShards(b);
            const std::uint32_t drop =
                report.neededCount == 0U ? count : (b < report.neededCount ? report.needed[b] : 0U);
            for (std::uint32_t pos = drop; pos < count; ++pos) {
                const std::uint32_t shardIdx = b + (pos * plan.blocks);
                scr::VideoHeader hdr{};
                hdr.keyframe = true;
                hdr.frame = flight->frame;
                hdr.refFrame = 0U;
                hdr.frameBytes = flight->frameBytes;
                hdr.dataShards = static_cast<std::uint16_t>(plan.dataShards);
                hdr.parityShards = static_cast<std::uint16_t>(flight->parityShards);
                hdr.shard = static_cast<std::uint16_t>(shardIdx);
                hdr.sendTimeUs = flight->sendTimeUsBase;
                hdr.captureAgeUs = flight->captureAgeUs;
                const std::uint32_t len = plan.dataShardBytes(shardIdx);
                const scr::Placed p = store.place(
                    hdr, frameData.data() + (static_cast<std::size_t>(shardIdx) * plan.shardBytes),
                    len, 1000ULL);
                CHECK(p != scr::Placed::Completed);
            }
        }

        // Feed the exact sealed REPAIR shards from the vector and verify full recovery.
        bool completed = false;
        for (const vec::RepairShard& rs : r.shards) {
            auto wire = fromHex(rs.datagram);
            const std::uint8_t* inner = nullptr;
            std::size_t innerLen = 0U;
            REQUIRE(downSeal.open(wire.data(), wire.size(), inner, innerLen));
            scr::VideoHeader hdr{};
            const std::uint8_t* shard = nullptr;
            std::size_t shardLen = 0U;
            REQUIRE(scr::decodeVideo(inner, innerLen, hdr, shard, shardLen));
            CHECK(hdr.repair);
            CHECK(hdr.shard == rs.shard);
            // Force keyframe so FrameStore hands out the frame regardless of refFrame.
            hdr.keyframe = true;
            hdr.refFrame = 0U;
            if (store.place(hdr, shard, shardLen, 5000ULL) == scr::Placed::Completed) {
                completed = true;
            }
        }
        REQUIRE(completed);
        CHECK(store.repaired() == 1ULL);
        scr::ReadyFrame ready{};
        REQUIRE(store.nextReady(ready));
        REQUIRE(ready.len == frameData.size());
        CHECK(std::memcmp(ready.bytes, frameData.data(), ready.len) == 0);
    }
}
