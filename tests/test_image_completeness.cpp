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
    // GIF89a + 7-byte screen descriptor (2-color GCT: 6 bytes) + GCE extension (0x21 0xF9) +
    // Image Descriptor (0x2C) + LZW min code size + 3-byte sub-block containing 0x3B inside LZW
    // data (so prefix truncation at that byte proves we do NOT rely on bytes.back() == 0x3B) +
    // sub-block terminator 0x00 + trailer 0x3B.
    return {
        'G',  'I',  'F',  '8',  '9',  'a',              // Header
        1,    0,    1,    0,    0x80, 0,    0,          // LSD: 1x1, GCT flag + size=0 (2 colors)
        0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF,             // 2-entry GCT (6 bytes)
        0x21, 0xF9, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, // Graphic Control Extension
        0x2C, 0,    0,    0,    0,    1,    0,    1,    0, 0x00, // Image Descriptor (no LCT)
        0x02,                                                    // LZW min code size
        0x03, 0x4C, 0x3B, 0x01, // 3-byte LZW sub-block (contains 0x3B!)
        0x00,                   // sub-block terminator
        0x3B,                   // GIF trailer
    };
}

std::vector<std::uint8_t> minimalBmp() {
    // "BM" + bfSize=30 + reserved + bfOffBits=26 + 12-byte BITMAPCOREHEADER + 4 pixel bytes.
    return {
        'B', 'M', 30, 0, 0, 0, 0, 0, 0, 0, 26, 0, 0, 0, // 14-byte file header
        12,  0,   0,  0, 1, 0, 1, 0, 1, 0, 24, 0,       // 12-byte BITMAPCOREHEADER
        1,   2,   3,  4,                                // 4 pixel bytes
    };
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

    // PNG with IHDR + IEND but no IDAT image data (N2).
    const std::vector<std::uint8_t> noIdatPng{
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, // sig
        0x00, 0x00, 0x00, 0x0D, 'I',  'H',  'D',  'R',  // IHDR
        0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, // 1x1
        0x08, 0x02, 0x00, 0x00, 0x00, 0x90, 0x77, 0x53, 0xDE, 0x00, 0x00,
        0x00, 0x00, 'I',  'E',  'N',  'D',  0xAE, 0x42, 0x60, 0x82,
    };
    CHECK_FALSE(isCompleteImagePayload(noIdatPng));

    // GIF with trailing padding bytes after valid 0x3B trailer is accepted (B2).
    std::vector<std::uint8_t> paddedGif = minimalGif();
    paddedGif.push_back(0x00);
    paddedGif.push_back(0x00);
    CHECK(isCompleteImagePayload(paddedGif));

    // GIF with GCT and immediate 0x3B trailer but no image descriptor is rejected.
    const std::vector<std::uint8_t> emptyGif{
        'G', 'I', 'F', '8', '9', 'a', 1, 0, 1, 0, 0x00, 0, 0, 0x3B,
    };
    CHECK_FALSE(isCompleteImagePayload(emptyGif));

    // BMP with invalid DIB header size or pixel offset past file size is rejected (N2).
    auto badDibBmp = minimalBmp();
    badDibBmp[14] = 4; // dibSize < 12
    CHECK_FALSE(isCompleteImagePayload(badDibBmp));

    auto badOffBmp = minimalBmp();
    badOffBmp[10] = 40; // pixelOffset > fileSize (30)
    CHECK_FALSE(isCompleteImagePayload(badOffBmp));
}
