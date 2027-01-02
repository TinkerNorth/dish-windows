// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Deterministic parser fuzz corpus & mutation suite (103a §4.3).
// Runs under MSVC Debug, MSVC ASan (windows-ci.yml:asan), and Clang Coverage.
// Loads committed seeds from tests/fuzz/corpus/<target>/ and applies 5,000
// deterministic SplitMix64 bit-flip, byte-overwrite, splice, insert, delete,
// and truncation mutations per parser (50,000 total fuzz executions).

#include "PropGen.h"

#include "core/input/UsbHidLayout.h"
#include "core/input/UsbReportParsers.h"
#include "core/model/Protocol7Wire.h"
#include "core/moonlight/MoonlightAudioStream.h"
#include "core/moonlight/MoonlightRtsp.h"
#include "core/moonlight/MoonlightVideoStream.h"
#include "core/screen/ScreenWire.h"
#include "core/screen/ViewerLink.h"
#include "core/util/ImageCompleteness.h"
#include "core/wire/HttpFraming.h"
#include "core/wire/SessionCrypto.h"
#include "source/connection/MdnsPacket.h"
#include "source/net/DeepLinkCodec.h"
#include "source/net/HostAddressParser.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr int kMutationsPerTarget = 5000;
constexpr std::size_t kMaxMutatedSize = 2048U;

std::filesystem::path corpusDirFor(const char* target) {
    const std::filesystem::path here(__FILE__);
    return here.parent_path() / "corpus" / target;
}

std::vector<std::vector<std::uint8_t>> loadSeeds(const char* target) {
    const auto dir = corpusDirFor(target);
    REQUIRE(std::filesystem::exists(dir));
    std::vector<std::filesystem::path> paths;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        if (entry.is_regular_file()) { paths.push_back(entry.path()); }
    }
    std::sort(paths.begin(), paths.end());
    REQUIRE_FALSE(paths.empty());

    std::vector<std::vector<std::uint8_t>> seeds;
    seeds.reserve(paths.size());
    for (const auto& p : paths) {
        std::ifstream in(p, std::ios::binary);
        REQUIRE(in.good());
        seeds.emplace_back((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }
    return seeds;
}

std::vector<std::uint8_t> mutate(const std::vector<std::vector<std::uint8_t>>& seeds,
                                 dish::test::PropGen& rng) {
    std::vector<std::uint8_t> buf = seeds[rng.index(seeds.size())];
    const int ops = 1 + static_cast<int>(rng.index(4U));
    for (int op = 0; op < ops; ++op) {
        const auto kind = rng.index(6U);
        if (kind == 0U && !buf.empty()) {
            // Single bit flip.
            const std::size_t idx = rng.index(buf.size());
            buf[idx] ^= static_cast<std::uint8_t>(1U << rng.index(8U));
        } else if (kind == 1U && !buf.empty()) {
            // Random byte overwrite.
            const std::size_t idx = rng.index(buf.size());
            buf[idx] = static_cast<std::uint8_t>(rng.next() & 0xFFU);
        } else if (kind == 2U && !buf.empty()) {
            // Truncate to random prefix.
            buf.resize(rng.index(buf.size()));
        } else if (kind == 3U && buf.size() < kMaxMutatedSize) {
            // Splice random slice from another seed.
            const auto& other = seeds[rng.index(seeds.size())];
            if (!other.empty()) {
                const std::size_t start = rng.index(other.size());
                const std::size_t take = std::min<std::size_t>(1U + rng.index(other.size() - start),
                                                               kMaxMutatedSize - buf.size());
                const std::size_t at = buf.empty() ? 0U : rng.index(buf.size() + 1U);
                buf.insert(buf.begin() + static_cast<std::ptrdiff_t>(at),
                           other.begin() + static_cast<std::ptrdiff_t>(start),
                           other.begin() + static_cast<std::ptrdiff_t>(start + take));
            }
        } else if (kind == 4U && buf.size() > 1U) {
            // Delete a byte range.
            const std::size_t start = rng.index(buf.size());
            const std::size_t del = 1U + rng.index(std::min<std::size_t>(8U, buf.size() - start));
            buf.erase(buf.begin() + static_cast<std::ptrdiff_t>(start),
                      buf.begin() + static_cast<std::ptrdiff_t>(start + del));
        } else if (buf.size() < kMaxMutatedSize) {
            // Insert interesting boundary byte.
            static constexpr std::array<std::uint8_t, 12> kMagic{
                0x00, 0x01, 0x0A, 0x0D, 0x20, 0x25, 0x2F, 0x3A, 0x7F, 0x80, 0xC0, 0xFF};
            const std::size_t at = buf.empty() ? 0U : rng.index(buf.size() + 1U);
            buf.insert(buf.begin() + static_cast<std::ptrdiff_t>(at),
                       kMagic[rng.index(kMagic.size())]);
        }
    }
    return buf;
}

template <typename Fn> void runFuzzTarget(const char* target, std::uint64_t defaultSeed, Fn&& fn) {
    const auto seeds = loadSeeds(target);
    for (const auto& seed : seeds) { fn(seed); }

    dish::test::PropGen rng(dish::test::propSeed(defaultSeed));
    for (int i = 0; i < kMutationsPerTarget; ++i) {
        const auto mutated = mutate(seeds, rng);
        fn(mutated);
    }
    SUCCEED();
}

} // namespace

TEST_CASE("fuzz: ScreenWire decoders survive corpus and 5,000 mutations", "[fuzz][screen-wire]") {
    runFuzzTarget("screen_wire", 0xF001ULL, [](const std::vector<std::uint8_t>& buf) {
        const std::uint8_t* p = buf.empty() ? nullptr : buf.data();
        const std::size_t n = buf.size();
        dish::screen::VideoHeader vh{};
        const std::uint8_t* shard = nullptr;
        std::size_t shardLen = 0U;
        (void)dish::screen::decodeVideo(p, n, vh, shard, shardLen);
        dish::screen::AudioHeader ah{};
        (void)dish::screen::decodeAudio(p, n, ah);
        dish::screen::CursorHeader ch{};
        (void)dish::screen::decodeCursor(p, n, ch);
        dish::screen::Probe pr{};
        (void)dish::screen::decodeProbe(p, n, pr);
        dish::screen::Pong pg{};
        (void)dish::screen::decodePong(p, n, pg);
        dish::screen::Idle id{};
        (void)dish::screen::decodeIdle(p, n, id);
        std::uint8_t endReason = 0U;
        (void)dish::screen::decodeEnd(p, n, endReason);
        dish::screen::Report rep{};
        (void)dish::screen::decodeReport(p, n, rep);
        if (n >= 8U) {
            const std::uint32_t frameBytes = dish::bits::loadBe32(p);
            const std::uint32_t shardLimit = dish::bits::loadBe32(p + 4U);
            dish::screen::ShardPlan plan{};
            (void)dish::screen::planFrameForLimit(frameBytes, shardLimit, plan);
        }
    });
}

TEST_CASE("fuzz: SessionCrypto AEAD open & HMAC verify survive corpus and 5,000 mutations",
          "[fuzz][session-crypto]") {
    const std::array<std::uint8_t, dish::wire::kCryptoKeySize> key{
        1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16,
        17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32};
    std::array<std::uint8_t, kMaxMutatedSize + 64U> plain{};
    runFuzzTarget("session_crypto", 0xF002ULL, [&](const std::vector<std::uint8_t>& buf) {
        unsigned long long ptLen = 0ULL;
        const std::uint8_t* p = buf.empty() ? nullptr : buf.data();
        (void)dish::wire::decryptPacket(key.data(), dish::wire::kDirServerToClient, 1U, 0x12345678U,
                                        p, buf.size(), plain.data(), &ptLen);
        const std::string asStr(reinterpret_cast<const char*>(buf.data()), buf.size());
        (void)dish::wire::verifyHmacProof(key.data(), "dev-fuzz", asStr);
    });
}

TEST_CASE("fuzz: HttpFraming survives corpus and 5,000 mutations", "[fuzz][http-framing]") {
    runFuzzTarget("http_framing", 0xF003ULL, [](const std::vector<std::uint8_t>& buf) {
        const std::string_view sv(reinterpret_cast<const char*>(buf.data()), buf.size());
        (void)dish::wire::parseHttpResponse(sv, false, 4096U);
        (void)dish::wire::parseHttpResponse(sv, true, 4096U);
    });
}

TEST_CASE("fuzz: MoonlightRtsp parser survives corpus and 5,000 mutations",
          "[fuzz][moonlight-rtsp]") {
    runFuzzTarget("moonlight_rtsp", 0xF004ULL, [](const std::vector<std::uint8_t>& buf) {
        const std::string s(reinterpret_cast<const char*>(buf.data()), buf.size());
        (void)dish::moonlight::rtspContentLength(s);
        (void)dish::moonlight::rtspResponseComplete(s);
        if (const auto resp = dish::moonlight::parseRtspResponse(s)) {
            (void)dish::moonlight::setupServerPort(*resp);
            (void)dish::moonlight::setupConnectData(*resp);
            (void)dish::moonlight::setupPingPayload(*resp);
            const auto enc = dish::moonlight::parseDescribeEncryption(*resp);
            (void)dish::moonlight::negotiateEncryptionFlags(enc);
        }
        (void)dish::moonlight::serverPortFromTransport(s);
    });
}

TEST_CASE("fuzz: Moonlight RTP video & audio receivers survive corpus and 5,000 mutations",
          "[fuzz][moonlight-rtp]") {
    dish::screen::DecoderLink decoderLink;
    dish::screen::ViewerCounters counters;
    dish::moonlight::MoonlightVideoStream videoStream(decoderLink, counters, 64U * 1024U);
    dish::screen::SoundLink soundLink;
    dish::moonlight::MoonlightAudioStream audioStream(soundLink, 2U);
    std::uint64_t nowUs = 1000ULL;

    runFuzzTarget("moonlight_rtp", 0xF005ULL, [&](const std::vector<std::uint8_t>& buf) {
        nowUs += 500ULL;
        const std::uint8_t* p = buf.empty() ? nullptr : buf.data();
        dish::moonlight::ParsedVideoPacket pkt{};
        (void)dish::moonlight::parseVideoDatagram(p, buf.size(), pkt);
        dish::moonlight::VideoFeedbackAction fb{};
        videoStream.onDatagram(p, buf.size(), nowUs, fb);
        videoStream.reclaimDecoderSlots();
        audioStream.onDatagram(p, buf.size(), nowUs);
    });
}

TEST_CASE("fuzz: UsbHidLayout & UsbReportParsers survive corpus and 5,000 mutations",
          "[fuzz][usb-hid]") {
    dish::input::usbparse::StickAutoRangeState sticks{};
    dish::input::usbparse::MicMuteLatch micMute{};
    runFuzzTarget("usb_hid_layout", 0xF006ULL, [&](const std::vector<std::uint8_t>& buf) {
        const std::uint8_t* p = buf.empty() ? nullptr : buf.data();
        dish::input::usbhid::HidLayout layout{};
        if (dish::input::usbhid::parseReportDescriptor(p, buf.size(), layout)) {
            dish::input::usbparse::ParsedReport out{};
            (void)dish::input::usbhid::decodeFromLayout(p, buf.size(), out, layout);
        }
        dish::input::usbparse::ParsedReport parsed{};
        for (const auto parser : {dish::input::usbparse::HidParser::DualSense,
                                  dish::input::usbparse::HidParser::DualShock4,
                                  dish::input::usbparse::HidParser::SwitchProUsb,
                                  dish::input::usbparse::HidParser::SteamController,
                                  dish::input::usbparse::HidParser::SteamTriton,
                                  dish::input::usbparse::HidParser::GenericHid}) {
            (void)dish::input::usbparse::decodeReport(parser, p, buf.size(), parsed, sticks,
                                                      &micMute);
        }
    });
}

TEST_CASE("fuzz: MdnsPacket parser survives corpus, loops, and 5,000 mutations", "[fuzz][mdns]") {
    runFuzzTarget("mdns_packet", 0xF007ULL, [](const std::vector<std::uint8_t>& buf) {
        const std::uint8_t* p = buf.empty() ? nullptr : buf.data();
        (void)dish::net::skipMdnsName(p, buf.size(), 12U);
        std::string name;
        (void)dish::net::readMdnsName(p, buf.size(), 12U, name);
        (void)dish::net::parseMdnsServices(p, buf.size());
        (void)dish::net::parseMdnsServices(p, buf.size(), "_satellite._udp.local");
    });
}

TEST_CASE("fuzz: HostAddressParser survives corpus and 5,000 mutations", "[fuzz][host-address]") {
    runFuzzTarget("host_address_parser", 0xF008ULL, [](const std::vector<std::uint8_t>& buf) {
        const std::string s(reinterpret_cast<const char*>(buf.data()), buf.size());
        (void)dish::net::isIpLiteral(s);
        (void)dish::net::isPrivateHostLiteral(s);
        (void)dish::net::classifySatelliteHost(s);
        (void)dish::net::parseHostPort(s, 9876);
        (void)dish::net::parseAddressTarget(s);
    });
}

TEST_CASE("fuzz: ImageCompleteness survives corpus and 5,000 mutations",
          "[fuzz][image-completeness]") {
    runFuzzTarget("image_completeness", 0xF009ULL, [](const std::vector<std::uint8_t>& buf) {
        (void)dish::util::isCompleteImagePayload(
            std::span<const std::uint8_t>(buf.data(), buf.size()));
    });
}

TEST_CASE("fuzz: DeepLinkCodec & Protocol7Wire survive corpus and 5,000 mutations",
          "[fuzz][deeplink][proto7]") {
    runFuzzTarget("deep_link_codec", 0xF00AULL, [](const std::vector<std::uint8_t>& buf) {
        const std::string_view sv(reinterpret_cast<const char*>(buf.data()), buf.size());
        if (const auto parsed = dish::net::parseDishDeepLink(sv)) {
            (void)dish::net::formatDishDeepLink(*parsed);
        }
        const std::uint8_t* p = buf.empty() ? nullptr : buf.data();
        (void)dish::proto7::decodeKeyboard(p, buf.size());
        (void)dish::proto7::decodePointerAbs(p, buf.size());
        (void)dish::proto7::decodePointerRel(p, buf.size());
        (void)dish::proto7::decodeClipboardChunk(p, buf.size());
        (void)dish::proto7::decodeSessionMode(p, buf.size());
    });
}
