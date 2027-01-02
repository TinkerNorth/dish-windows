// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Layer 3 cross-client golden-vector parity suite (103a §4.4):
//   1. D-115 FallbackArt 34-vector monogram contract loaded from
//      tests/fixtures/fallback-art-monogram.json (default + Turkish locale) + FNV-1a hashes.
//   2. HostAddressParser & DeepLinkCodec edge vectors (IPv4/IPv6/zone-ID/CRLF/
//      Tailscale CGNAT/octal/hex/port boundaries/QR params).
//   3. Moonlight RTSP / HTTP framing / mDNS 0xC0 0x0C pointer-loop & Y2050 ASN.1 cert.
//   4. Protocol v6 / v7 / v8 negative & boundary rejection vectors.

#include "Util/FallbackMonogram.h"
#include "core/library/FallbackArt.h"
#include "core/model/Protocol7Wire.h"
#include "core/moonlight/MoonlightCrypto.h"
#include "core/moonlight/MoonlightIdentity.h"
#include "core/moonlight/MoonlightRtsp.h"
#include "core/reducer/MultiStreamSessionReducer.h"
#include "core/screen/ScreenWire.h"
#include "core/wire/HttpFraming.h"
#include "source/connection/MdnsPacket.h"
#include "source/net/DeepLinkCodec.h"
#include "source/net/HostAddressParser.h"

#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>

#include <openssl/asn1.h>
#include <openssl/bio.h>
#include <openssl/pem.h>
#include <openssl/x509.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace {

std::filesystem::path fixturePath(const char* name) {
    const std::filesystem::path here(__FILE__);
    return here.parent_path() / "fixtures" / name;
}

} // namespace

// ── 1. D-115 Canonical 34-vector FallbackArt monogram contract ──────────────

TEST_CASE("golden D-115: all 34 monogram vectors from fixture JSON pass in root and Turkish locale",
          "[golden][d115][monogram]") {
    const auto path = fixturePath("fallback-art-monogram.json");
    QFile f(QString::fromStdWString(path.wstring()));
    REQUIRE(f.open(QIODevice::ReadOnly));
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    REQUIRE(doc.isObject());
    const QJsonObject root = doc.object();
    CHECK(root.value(QStringLiteral("decision")).toString() == QStringLiteral("D-115"));
    const QJsonArray vectors = root.value(QStringLiteral("vectors")).toArray();
    REQUIRE(vectors.size() == 34);

    const QLocale savedLocale;
    const auto runAll = [&] {
        for (const auto& entry : vectors) {
            const QJsonObject obj = entry.toObject();
            const int id = obj.value(QStringLiteral("id")).toInt();
            const QString title = obj.value(QStringLiteral("title")).toString();
            const QString expected = obj.value(QStringLiteral("monogram")).toString();
            CAPTURE(id, title.toStdString(), expected.toStdString());
            CHECK(dish::library::fallbackMonogram(title).toStdString() == expected.toStdString());
        }
    };

    runAll();
    QLocale::setDefault(QLocale(QLocale::Turkish, QLocale::Turkey));
    runAll();
    QLocale::setDefault(savedLocale);

    // Canonical FNV-1a 64-bit ASCII case-folding parity vectors.
    CHECK(dish::library::fnv1a64AppId("steam:1091500") ==
          dish::library::fnv1a64AppId("STEAM:1091500"));
    CHECK(dish::library::fnv1a64AppId("") == dish::library::kFnv1a64OffsetBasis);
    CHECK(dish::library::fallbackPaletteIndex("steam:1091500") ==
          dish::library::fallbackPaletteIndex("STEAM:1091500"));
}

// ── 2. HostAddressParser & DeepLinkCodec edge vectors ───────────────────────

TEST_CASE("golden: HostAddressParser enforces IPv4/IPv6/Tailscale/octal/hex/zone-ID/CRLF rules",
          "[golden][host-address]") {
    using dish::net::isIpLiteral;
    using dish::net::isPrivateHostLiteral;
    using dish::net::parseAddressTarget;
    using dish::net::parseHostPort;

    // Private IPv4 including Tailscale CGNAT (100.64.0.0/10) boundaries.
    CHECK(isPrivateHostLiteral("10.0.0.1"));
    CHECK(isPrivateHostLiteral("172.16.0.1"));
    CHECK(isPrivateHostLiteral("192.168.1.50"));
    CHECK(isPrivateHostLiteral("127.0.0.1"));
    CHECK(isPrivateHostLiteral("169.254.1.1"));
    CHECK(isPrivateHostLiteral("100.64.0.1"));
    CHECK(isPrivateHostLiteral("100.127.255.254"));
    CHECK_FALSE(isPrivateHostLiteral("100.63.255.254"));
    CHECK_FALSE(isPrivateHostLiteral("100.128.0.1"));
    CHECK_FALSE(isPrivateHostLiteral("8.8.8.8"));

    // IPv6 valid private & public, bracketed & bare.
    CHECK(isPrivateHostLiteral("::1"));
    CHECK(isPrivateHostLiteral("[::1]"));
    CHECK(isPrivateHostLiteral("fd12:3456:789a::1"));
    CHECK(isPrivateHostLiteral("fe80::1"));
    CHECK_FALSE(isPrivateHostLiteral("2001:db8::1"));
    CHECK_FALSE(isPrivateHostLiteral("::ffff:10.0.0.1"));

    const auto v6BracketPort = parseHostPort("[fd00::1]:47989", 9876);
    REQUIRE(v6BracketPort.has_value());
    CHECK(v6BracketPort->host == "fd00::1");
    CHECK(v6BracketPort->port == 47989);
    CHECK(v6BracketPort->explicitPort);

    const auto v6Bare = parseHostPort("fd00::1", 9876);
    REQUIRE(v6Bare.has_value());
    CHECK(v6Bare->host == "fd00::1");
    CHECK(v6Bare->port == 9876);
    CHECK_FALSE(v6Bare->explicitPort);

    // Malformed IPv6 (8 groups with ::), zone-IDs, CRLF, octal, hex, mixed-radix,
    // percent-encoded hosts, trailing/leading dots, +port, and decimal IPv4.
    const std::array<const char*, 31> rejectedHosts{
        "fe80::1%eth0",
        "fe80::1%",
        "[fe80::1%]",
        "fe80::1%eth0:9443",
        "[fe80::1%eth0]:9876",
        "[fe80::1%25eth0]:9876",
        "1:2:3:4:5:6:7::8",
        "010.0.0.1",
        "0177.0.0.1",
        "100.064.0.1",
        "0x7f.0.0.1",
        "0x7f000001",
        "0X7F000001",
        "192.168.1.0x1",
        "0177.0.0.0x1",
        "127.0.0.%31",
        "foo%20bar",
        "host.local.",
        ".host.local",
        "2130706433",
        "10.0.0.1\r\nX-Inject: 1",
        "fe80::1%eth0\r\n",
        "10.0.0.1:0",
        "10.0.0.1:65536",
        "10.0.0.1:-1",
        "10.0.0.1:+80",
        "[::1]:+80",
        "user@10.0.0.1",
        "10.0.0.1?k=v",
        "10.0.0.1#frag",
        "http://10.0.0.1",
    };
    for (const char* bad : rejectedHosts) {
        CAPTURE(bad);
        CHECK_FALSE(isIpLiteral(bad));
        CHECK_FALSE(isPrivateHostLiteral(bad));
        CHECK_FALSE(parseHostPort(bad, 9876).has_value());
        if (std::string_view(bad) != "http://10.0.0.1") {
            CHECK_FALSE(parseAddressTarget(bad).valid);
        }
    }
    // Embedded NUL byte must also be rejected cleanly.
    const std::string_view embeddedNul("10.0.0.1\0x", 10U);
    CHECK_FALSE(parseHostPort(embeddedNul, 9876).has_value());
    CHECK_FALSE(parseAddressTarget(embeddedNul).valid);

    // Valid DNS/mDNS hostnames (including non-hex "0xzz" labels) remain accepted.
    CHECK(parseHostPort("den-pc.local", 9876).has_value());
    CHECK(parseHostPort("0xzz.local", 9876).has_value());
    CHECK(parseHostPort("localhost:47989", 9876).has_value());

    // parseAddressTarget strips http(s):// and classifies Tailscale as LAN.
    const auto tsTarget = parseAddressTarget("https://100.100.10.5:47989/api");
    CHECK(tsTarget.valid);
    CHECK(tsTarget.host == "100.100.10.5");
    CHECK(tsTarget.explicitPort == 47989);
    CHECK(tsTarget.isLan);

    // DeepLinkCodec QR/relay param safety: rejects CRLF, userinfo, oversized URI.
    CHECK_FALSE(dish::net::parseDishDeepLink("dish://pair-relay?code=1234%0d%0a&host=10.0.0.1")
                    .has_value());
    CHECK_FALSE(dish::net::parseDishDeepLink("dish://user@connect?address=10.0.0.1").has_value());
    CHECK_FALSE(dish::net::parseDishDeepLink("dish://connect?address=" + std::string(600, 'a'))
                    .has_value());
}

// ── 3. Moonlight RTSP / HTTP / mDNS 0xC0 0x0C loop / Y2050 ASN.1 cert ───────

TEST_CASE("golden: mDNS rejects 0xC0 0x0C self-pointer and mutual compression loops cleanly",
          "[golden][mdns]") {
    // 12-byte DNS header with 1 answer whose owner name is a self-pointer to offset 12 (0xC0 0x0C).
    const std::array<std::uint8_t, 24> selfLoop{
        0x00, 0x00, 0x84, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00,
        0xC0, 0x0C, 0x00, 0x0C, 0x00, 0x01, 0x00, 0x00, 0x00, 0x78, 0x00, 0x00,
    };
    CHECK(dish::net::skipMdnsName(selfLoop.data(), selfLoop.size(), 12U) == 0U);
    std::string decoded;
    CHECK_FALSE(dish::net::readMdnsName(selfLoop.data(), selfLoop.size(), 12U, decoded));
    CHECK_FALSE(dish::net::parseMdnsServices(selfLoop.data(), selfLoop.size()).has_value());

    // Mutual 2-hop loop: offset 12 -> 14 (0xC0 0x0E) and offset 14 -> 12 (0xC0 0x0C).
    const std::array<std::uint8_t, 16> mutualLoop{
        0x00, 0x00, 0x84, 0x00, 0x00, 0x00, 0x00, 0x01,
        0x00, 0x00, 0x00, 0x00, 0xC0, 0x0E, 0xC0, 0x0C,
    };
    CHECK(dish::net::skipMdnsName(mutualLoop.data(), mutualLoop.size(), 12U) == 0U);
    CHECK_FALSE(dish::net::readMdnsName(mutualLoop.data(), mutualLoop.size(), 12U, decoded));
}

TEST_CASE(
    "golden: Moonlight X.509 identity handles RFC 5280 Y2050 ASN.1 GeneralizedTime & RSA sign",
    "[golden][moonlight][asn1]") {
    const auto id = dish::moonlight::generateIdentity();
    REQUIRE(id.has_value());

    const auto sig = dish::moonlight::certSignature(id->certPem);
    const auto pub = dish::moonlight::certPublicKeyPem(id->certPem);
    REQUIRE(sig.has_value());
    REQUIRE(pub.has_value());
    CHECK(sig->size() == 256U); // RSA-2048 signature is 256 bytes.

    // Round-trip RSA-SHA256 sign/verify with generated identity.
    const std::array<std::uint8_t, 16> msg{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    const auto signedMsg =
        dish::moonlight::crypto::rsaSign(id->privateKeyPem, msg.data(), msg.size());
    REQUIRE(signedMsg.has_value());
    CHECK(dish::moonlight::crypto::rsaVerify(*pub, msg.data(), msg.size(), signedMsg->data(),
                                             signedMsg->size()));

    // Verify OpenSSL ASN1_TIME RFC 5280 Y2050 GeneralizedTime encoding ("20510101000000Z")
    // and UTCTime ("491231235959Z") both parse and compare cleanly without Y2050 truncation.
    ASN1_TIME* t2049 = ASN1_TIME_new();
    ASN1_TIME* t2051 = ASN1_TIME_new();
    REQUIRE(t2049 != nullptr);
    REQUIRE(t2051 != nullptr);
    REQUIRE(ASN1_TIME_set_string_X509(t2049, "20491231235959Z") == 1);
    REQUIRE(ASN1_TIME_set_string_X509(t2051, "20510101000000Z") == 1);
    CHECK(ASN1_STRING_type(t2049) == V_ASN1_UTCTIME);
    CHECK(ASN1_STRING_type(t2051) == V_ASN1_GENERALIZEDTIME);
    int pday = 0;
    int psec = 0;
    REQUIRE(ASN1_TIME_diff(&pday, &psec, t2049, t2051) == 1);
    CHECK(pday == 365);
    CHECK(psec == 1);
    ASN1_TIME_free(t2049);
    ASN1_TIME_free(t2051);
}

TEST_CASE("golden: Moonlight RTSP & HTTP framing edge/negative vectors", "[golden][rtsp][http]") {
    // X-SS-Connect-Data > INT32_MAX (live Sunshine vector: 4270471497).
    const std::string setupResp = "RTSP/1.0 200 OK\r\n"
                                  "CSeq: 3\r\n"
                                  "Transport: unicast;server_port=47999\r\n"
                                  "X-SS-Connect-Data: 4270471497\r\n"
                                  "X-SS-Ping-Payload: 0123456789ABCDEF\r\n\r\n";
    const auto parsed = dish::moonlight::parseRtspResponse(setupResp);
    REQUIRE(parsed.has_value());
    CHECK(dish::moonlight::setupServerPort(*parsed) == 47999);
    CHECK(dish::moonlight::setupConnectData(*parsed) == 4270471497U);
    CHECK(dish::moonlight::setupPingPayload(*parsed) == "0123456789ABCDEF");

    // SurroundAudioInfo golden constants.
    CHECK(dish::moonlight::surroundAudioInfoFor(2) == 196610U);
    CHECK(dish::moonlight::surroundAudioInfoFor(6) == 4128774U);
    CHECK(dish::moonlight::surroundAudioInfoFor(8) == 104792072U);

    // HTTP framing: interim 100 Continue skipped, TooLarge rejected, malformed chunked rejected.
    const auto interim = dish::wire::parseHttpResponse(
        "HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok", false, 1024);
    CHECK(interim.state == dish::wire::HttpParse::State::Complete);
    CHECK(interim.response.status == 200);
    CHECK(interim.response.body == "ok");

    const auto tooBig = dish::wire::parseHttpResponse(
        "HTTP/1.1 200 OK\r\nContent-Length: 99999\r\n\r\nhi", false, 64);
    CHECK(tooBig.state == dish::wire::HttpParse::State::TooLarge);

    const auto badChunk = dish::wire::parseHttpResponse(
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nZZZZ\r\n", true, 1024);
    CHECK(badChunk.state == dish::wire::HttpParse::State::Malformed);
}

// ── 4. Protocol v6 / v7 / v8 negative & boundary rejection vectors ──────────

TEST_CASE("golden: Protocol v6/v7/v8 negative & boundary rejection vectors", "[golden][protocol]") {
    // Protocol v6 ScreenWire boundaries.
    dish::screen::ShardPlan badPlan{};
    CHECK_FALSE(dish::screen::planFrameForLimit(0U, 1140U, badPlan));
    CHECK_FALSE(
        dish::screen::planFrameForLimit(dish::screen::kMaxFrameBytesLimit + 1U, 1140U, badPlan));
    CHECK_FALSE(dish::screen::planFrameForLimit(1024U, 0U, badPlan));
    dish::screen::VideoHeader vhdr{};
    const std::uint8_t* shard = nullptr;
    std::size_t shardLen = 0U;
    std::array<std::uint8_t, dish::screen::kVideoHeaderBytes> shortVideo{};
    shortVideo[0] = dish::screen::kKindVideo;
    CHECK_FALSE(
        dish::screen::decodeVideo(shortVideo.data(), shortVideo.size(), vhdr, shard, shardLen));

    dish::screen::Report rep{};
    std::array<std::uint8_t, dish::screen::kReportFixedBytes> badRep{};
    badRep[0] = dish::screen::kKindReport;
    badRep[1] = 0U; // gap flag clear
    badRep[3] = 2U; // neededCount != 0 without gap flag -> invalid
    CHECK_FALSE(dish::screen::decodeReport(badRep.data(), badRep.size(), rep));

    // Protocol v7 negative & boundary rejections.
    std::array<std::uint8_t, 8> buf{};
    CHECK_FALSE(dish::proto7::decodeKeyboard(nullptr, 10U).has_value());
    CHECK_FALSE(dish::proto7::decodeKeyboard(buf.data(), 9U).has_value());
    CHECK_FALSE(dish::proto7::decodePointerAbs(buf.data(), 15U).has_value());
    CHECK_FALSE(dish::proto7::decodePointerRel(buf.data(), 13U).has_value());
    CHECK_FALSE(dish::proto7::decodeClipboardChunk(buf.data(), 9U).has_value());
    std::vector<std::uint8_t> hugeClip(10U + dish::proto::kClipboardMaxChunkBytes + 1U, 0U);
    CHECK_FALSE(dish::proto7::decodeClipboardChunk(hugeClip.data(), hugeClip.size()).has_value());

    std::array<std::uint8_t, dish::proto::kSessionModePayloadBytes> badMode{2U, 0U};
    CHECK_FALSE(dish::proto7::decodeSessionMode(badMode.data(), badMode.size()).has_value());
    std::array<std::uint8_t, dish::proto::kSessionModePayloadBytes> badReason{1U, 4U};
    CHECK_FALSE(dish::proto7::decodeSessionMode(badReason.data(), badReason.size()).has_value());

    std::array<std::uint8_t, 300> outBuf{};
    const std::array<std::uint8_t, 4> textBytes{'a', 'b', 'c', 'd'};
    CHECK(dish::proto7::encodeText(1U, textBytes.data(), 0U, outBuf.data(), outBuf.size()) == 0U);
    CHECK(dish::proto7::encodeText(1U, textBytes.data(), dish::proto::kTextMaxUtf8Bytes + 1U,
                                   outBuf.data(), outBuf.size()) == 0U);
    dish::proto7::TouchContact tc{};
    CHECK(dish::proto7::encodeTouch(&tc, 0U, 0U, outBuf.data(), outBuf.size()) == 0U);
    CHECK(dish::proto7::encodeTouch(&tc, dish::proto::kTouchMaxContacts + 1U, 0U, outBuf.data(),
                                    outBuf.size()) == 0U);

    // Protocol v8 error & least-privilege role boundaries.
    CHECK(dish::reducer::parseCallerRole("") == dish::reducer::CallerRole::Guest);
    CHECK(dish::reducer::parseCallerRole("ADMIN") == dish::reducer::CallerRole::Guest);
    CHECK(dish::reducer::parseCallerRole("admin") == dish::reducer::CallerRole::Admin);
    CHECK(dish::reducer::shouldRevokeScreenGrantForRestError(403, "SCREEN_NOT_GRANTED"));
    CHECK_FALSE(dish::reducer::shouldRevokeScreenGrantForRestError(403, "TAKEOVER_REQUIRES_ADMIN"));
    CHECK_FALSE(dish::reducer::shouldRevokeScreenGrantForRestError(403, "FORBIDDEN"));
    CHECK_FALSE(dish::reducer::shouldRevokeScreenGrantForRestError(401, "SCREEN_NOT_GRANTED"));
}
