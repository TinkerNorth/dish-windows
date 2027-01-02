// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Exhaustive structural completeness checks for PNG, JPEG, WebP, GIF, BMP, and
// ICO payloads so truncated network replies are never accepted or cached (X-13).

#include "core/util/ImageCompleteness.h"

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <vector>

using dish::util::isCompleteImagePayload;

namespace {

void requireEveryPrefixRejected(const std::vector<std::uint8_t>& whole) {
    REQUIRE(isCompleteImagePayload(whole));
    for (std::size_t cut = 0; cut < whole.size(); ++cut) {
        INFO("truncated at " << cut << " of " << whole.size() << " bytes");
        CHECK_FALSE(isCompleteImagePayload(std::span<const std::uint8_t>(whole.data(), cut)));
    }
}

std::vector<std::uint8_t> minimalPng() {
    // Signature + 13-byte IHDR + 1-byte IDAT + 0-byte IEND.
    return {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, // PNG sig
        0x00, 0x00, 0x00, 0x0D, 'I',  'H',  'D',  'R',  // IHDR len=13
        0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, // 1x1
        0x08, 0x02, 0x00, 0x00, 0x00,                   // 8-bit RGB
        0x90, 0x77, 0x53, 0xDE,                         // CRC
        0x00, 0x00, 0x00, 0x01, 'I',  'D',  'A',  'T',  // IDAT len=1
        0x00, 0x11, 0x22, 0x33, 0x44,                   // data + CRC
        0x00, 0x00, 0x00, 0x00, 'I',  'E',  'N',  'D',  // IEND len=0
        0xAE, 0x42, 0x60, 0x82,                         // CRC
    };
}

std::vector<std::uint8_t> minimalJpeg() {
    // SOI + APP0 + SOS + entropy bytes (including stuffed FF 00 and RST0 FF D0) + EOI.
    return {
        0xFF, 0xD8,                         // SOI
        0xFF, 0xE0, 0x00, 0x04, 0x4A, 0x46, // APP0 (len=4)
        0xFF, 0xDA, 0x00, 0x04, 0x01, 0x00, // SOS (len=4)
        0x12, 0xFF, 0x00, 0x34,             // entropy with byte-stuffed FF 00
        0xFF, 0xD0, 0x56,                   // RST0 + entropy
        0xFF, 0xD9,                         // EOI
    };
}

std::vector<std::uint8_t> minimalWebp() {
    // RIFF header (riffSize = 4 + 8 + 4 = 16) + "WEBP" + "VP8 " (chunkSize = 4) + 4 payload bytes.
    return {
        'R',  'I',  'F',  'F',  16, 0x00, 0x00, 0x00, // RIFF len=16
        'W',  'E',  'B',  'P',                        // WEBP
        'V',  'P',  '8',  ' ',  4,  0x00, 0x00, 0x00, // VP8  len=4
        0x9D, 0x01, 0x2A, 0x00,                       // payload
    };
}

std::vector<std::uint8_t> minimalGif() {
    // GIF89a + 7-byte screen descriptor (no GCT) + 1 byte + trailer 0x3B.
    return {'G', 'I', 'F', '8', '9', 'a', 1, 0, 1, 0, 0x00, 0, 0, 0x2C, 0x3B};
}

std::vector<std::uint8_t> minimalBmp() {
    // "BM" + bfSize=18 + 12 bytes.
    return {'B', 'M', 18, 0, 0, 0, 0, 0, 0, 0, 14, 0, 0, 0, 1, 2, 3, 4};
}

std::vector<std::uint8_t> minimalIco() {
    // ICONDIR (count=1) + 16-byte entry (bytesInRes=4, offset=22) + 4-byte payload.
    return {
        0,    0,    1,    0,    1, 0,                                 // ICONDIR
        1,    1,    0,    0,    1, 0, 32, 0, 4, 0, 0, 0, 22, 0, 0, 0, // entry
        0xDE, 0xAD, 0xBE, 0xEF,                                       // resource bytes
    };
}

} // namespace

TEST_CASE("ImageCompleteness rejects every truncated prefix of PNG, JPEG, WebP, GIF, BMP, ICO",
          "[util][image][x13]") {
    requireEveryPrefixRejected(minimalPng());
    requireEveryPrefixRejected(minimalJpeg());
    requireEveryPrefixRejected(minimalWebp());
    requireEveryPrefixRejected(minimalGif());
    requireEveryPrefixRejected(minimalBmp());
    requireEveryPrefixRejected(minimalIco());
}

TEST_CASE("ImageCompleteness rejects malformed containers and spoofed magic bytes",
          "[util][image][x13]") {
    // Empty & plain text.
    CHECK_FALSE(isCompleteImagePayload({}));
    const std::vector<std::uint8_t> html{'<', 'h', 't', 'm', 'l', '>'};
    CHECK_FALSE(isCompleteImagePayload(html));

    // JPEG with SOI + EOI but no SOS scan data.
    const std::vector<std::uint8_t> emptyJpeg{0xFF, 0xD8, 0xFF, 0xD9};
    CHECK_FALSE(isCompleteImagePayload(emptyJpeg));

    // JPEG whose entropy data contains a literal stuffed FF D9 (NOT an EOI!).
    const std::vector<std::uint8_t> spoofedJpeg{
        0xFF, 0xD8, 0xFF, 0xDA, 0x00, 0x04, 0x01, 0x00, 0xFF, 0x00, 0xD9,
    };
    CHECK_FALSE(isCompleteImagePayload(spoofedJpeg));

    // WebP with RIFF header but no VP8/VP8L/VP8X image chunk.
    const std::vector<std::uint8_t> wavLikeWebp{
        'R', 'I', 'F', 'F', 16, 0, 0, 0, 'W', 'E', 'B', 'P',
        'J', 'U', 'N', 'K', 4,  0, 0, 0, 1,   2,   3,   4,
    };
    CHECK_FALSE(isCompleteImagePayload(wavLikeWebp));

    // PNG with oversized length (overflow guard).
    const std::vector<std::uint8_t> hugePng{
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0xFF, 0xFF, 0xFF,
        0xFF, 'I',  'H',  'D',  'R',  0,    0,    0,    0,    0,    0,
        0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,
    };
    CHECK_FALSE(isCompleteImagePayload(hugePng));
}
