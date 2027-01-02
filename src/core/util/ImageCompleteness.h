// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure structural completeness validation for image containers (PNG, JPEG, WebP,
// GIF, BMP, ICO). Image decoders such as libjpeg/QImageReader silently decode
// truncated payloads as valid partial images; validating container termination
// before caching ensures partial HTTP replies never poison memory or disk art
// caches (X-13). Zero Qt, zero external dependencies.

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace dish::util {

namespace detail {

inline std::uint16_t readBe16(std::span<const std::uint8_t> b, std::size_t off) noexcept {
    return static_cast<std::uint16_t>((static_cast<unsigned>(b[off]) << 8U) | b[off + 1U]);
}

inline std::uint32_t readBe32(std::span<const std::uint8_t> b, std::size_t off) noexcept {
    return (static_cast<std::uint32_t>(b[off]) << 24U) |
           (static_cast<std::uint32_t>(b[off + 1U]) << 16U) |
           (static_cast<std::uint32_t>(b[off + 2U]) << 8U) |
           static_cast<std::uint32_t>(b[off + 3U]);
}

inline std::uint16_t readLe16(std::span<const std::uint8_t> b, std::size_t off) noexcept {
    return static_cast<std::uint16_t>(b[off] | (static_cast<unsigned>(b[off + 1U]) << 8U));
}

inline std::uint32_t readLe32(std::span<const std::uint8_t> b, std::size_t off) noexcept {
    return static_cast<std::uint32_t>(b[off]) | (static_cast<std::uint32_t>(b[off + 1U]) << 8U) |
           (static_cast<std::uint32_t>(b[off + 2U]) << 16U) |
           (static_cast<std::uint32_t>(b[off + 3U]) << 24U);
}

inline bool tagEquals(std::span<const std::uint8_t> b, std::size_t off,
                      const char tag[4]) noexcept {
    return b.size() >= off + 4U && std::memcmp(b.data() + off, tag, 4U) == 0;
}

} // namespace detail

// PNG: 8-byte signature followed by length+type+data+CRC chunks starting with IHDR (len 13),
// containing at least one IDAT chunk, and terminating at a complete IEND (len 0) chunk with its
// 4-byte CRC present.
inline bool isCompletePng(std::span<const std::uint8_t> bytes) noexcept {
    static constexpr std::uint8_t kSig[8] = {0x89U, 0x50U, 0x4EU, 0x47U,
                                             0x0DU, 0x0AU, 0x1AU, 0x0AU};
    if (bytes.size() < 33U || std::memcmp(bytes.data(), kSig, 8U) != 0) { return false; }

    std::size_t pos = 8U;
    bool first = true;
    bool sawIdat = false;
    while (pos < bytes.size()) {
        if (bytes.size() - pos < 12U) { return false; }
        const std::uint32_t len = detail::readBe32(bytes, pos);
        if (len > 0x7FFFFFFFU) { return false; }
        const std::size_t chunkTotal = 12U + static_cast<std::size_t>(len);
        if (bytes.size() - pos < chunkTotal) { return false; }

        if (first) {
            if (!detail::tagEquals(bytes, pos + 4U, "IHDR") || len != 13U) { return false; }
            first = false;
        }
        if (detail::tagEquals(bytes, pos + 4U, "IDAT")) { sawIdat = true; }
        if (detail::tagEquals(bytes, pos + 4U, "IEND")) { return len == 0U && sawIdat; }
        pos += chunkTotal;
    }
    return false;
}

// JPEG: starts with SOI (FF D8), walks length-bearing marker segments and entropy-coded SOS
// scans (skipping stuffed FF 00 and RST FF D0..D7), and requires at least one SOS followed by
// EOI (FF D9).
inline bool isCompleteJpeg(std::span<const std::uint8_t> bytes) noexcept {
    if (bytes.size() < 4U || bytes[0] != 0xFFU || bytes[1] != 0xD8U) { return false; }

    std::size_t pos = 2U;
    bool sawSos = false;
    while (pos < bytes.size()) {
        if (bytes[pos] != 0xFFU) { return false; }
        while (pos < bytes.size() && bytes[pos] == 0xFFU) { ++pos; }
        if (pos >= bytes.size()) { return false; }

        const std::uint8_t marker = bytes[pos++];
        if (marker == 0xD9U) { return sawSos; } // EOI
        if (marker == 0x00U || marker == 0xD8U) { return false; }
        if (marker == 0x01U || (marker >= 0xD0U && marker <= 0xD7U)) { continue; } // standalone

        if (bytes.size() - pos < 2U) { return false; }
        const std::uint16_t segLen = detail::readBe16(bytes, pos);
        if (segLen < 2U || bytes.size() - pos < segLen) { return false; }
        pos += segLen;

        if (marker == 0xDAU) { // SOS: scan entropy-coded data to next non-RST marker
            sawSos = true;
            while (pos < bytes.size()) {
                if (bytes[pos] != 0xFFU) {
                    ++pos;
                    continue;
                }
                std::size_t next = pos + 1U;
                while (next < bytes.size() && bytes[next] == 0xFFU) { ++next; }
                if (next >= bytes.size()) { return false; }
                const std::uint8_t code = bytes[next];
                if (code == 0x00U || (code >= 0xD0U && code <= 0xD7U)) {
                    pos = next + 1U;
                    continue;
                }
                pos = next - 1U; // position at 0xFF preceding the next marker
                break;
            }
        }
    }
    return false;
}

// WebP: RIFF header declaring total payload size, "WEBP" form type, valid even-padded sub-chunks
// fitting within the declared RIFF size, and at least one image chunk (VP8 / VP8L / VP8X).
inline bool isCompleteWebp(std::span<const std::uint8_t> bytes) noexcept {
    if (bytes.size() < 20U) { return false; }
    if (!detail::tagEquals(bytes, 0U, "RIFF") || !detail::tagEquals(bytes, 8U, "WEBP")) {
        return false;
    }
    const std::uint32_t riffSize = detail::readLe32(bytes, 4U);
    if (riffSize < 12U) { return false; }
    const std::uint64_t totalSize64 = std::uint64_t{8U} + riffSize;
    if (bytes.size() < totalSize64) { return false; }
    const auto totalSize = static_cast<std::size_t>(totalSize64);

    std::size_t pos = 12U;
    bool hasImageChunk = false;
    while (pos < totalSize) {
        if (totalSize - pos < 8U) { return false; }
        const std::uint32_t chunkSize = detail::readLe32(bytes, pos + 4U);
        const std::uint64_t paddedSize = std::uint64_t{chunkSize} + (chunkSize & 1U);
        const std::uint64_t entrySize = std::uint64_t{8U} + paddedSize;
        if (totalSize - pos < entrySize) { return false; }
        if (detail::tagEquals(bytes, pos, "VP8 ") || detail::tagEquals(bytes, pos, "VP8L") ||
            detail::tagEquals(bytes, pos, "VP8X")) {
            hasImageChunk = true;
        }
        pos += static_cast<std::size_t>(entrySize);
    }
    return hasImageChunk;
}

namespace detail {

inline bool skipGifSubBlocks(std::span<const std::uint8_t> bytes, std::size_t& pos) noexcept {
    for (;;) {
        if (pos >= bytes.size()) { return false; }
        const std::size_t blockSize = bytes[pos++];
        if (blockSize == 0U) { return true; }
        if (bytes.size() - pos < blockSize) { return false; }
        pos += blockSize;
    }
}

} // namespace detail

// GIF: GIF87a/GIF89a header + logical screen descriptor + optional GCT, then structural walk of
// extension (0x21) and image descriptor (0x2C, with optional LCT + LZW min code size + data
// sub-blocks) blocks through trailer 0x3B (allowing trailing padding after 0x3B).
inline bool isCompleteGif(std::span<const std::uint8_t> bytes) noexcept {
    if (bytes.size() < 14U) { return false; }
    if (std::memcmp(bytes.data(), "GIF87a", 6U) != 0 &&
        std::memcmp(bytes.data(), "GIF89a", 6U) != 0) {
        return false;
    }
    const std::uint8_t packed = bytes[10];
    std::size_t pos = 13U;
    if ((packed & 0x80U) != 0U) {
        const std::size_t gctBytes = (std::size_t{1U} << ((packed & 0x07U) + 1U)) * 3U;
        if (bytes.size() - pos < gctBytes) { return false; }
        pos += gctBytes;
    }

    bool sawImage = false;
    while (pos < bytes.size()) {
        const std::uint8_t introducer = bytes[pos++];
        if (introducer == 0x3BU) { return sawImage; }
        if (introducer == 0x2CU) { // Image Descriptor
            if (bytes.size() - pos < 9U) { return false; }
            const std::uint8_t imgPacked = bytes[pos + 8U];
            pos += 9U;
            if ((imgPacked & 0x80U) != 0U) {
                const std::size_t lctBytes = (std::size_t{1U} << ((imgPacked & 0x07U) + 1U)) * 3U;
                if (bytes.size() - pos < lctBytes) { return false; }
                pos += lctBytes;
            }
            if (pos >= bytes.size()) { return false; }
            ++pos; // LZW minimum code size
            if (!detail::skipGifSubBlocks(bytes, pos)) { return false; }
            sawImage = true;
            continue;
        }
        if (introducer == 0x21U) { // Extension block (label + sub-blocks)
            if (pos >= bytes.size()) { return false; }
            ++pos;
            if (!detail::skipGifSubBlocks(bytes, pos)) { return false; }
            continue;
        }
        return false;
    }
    return false;
}

// BMP: 14-byte BITMAPFILEHEADER + DIB header (>= 12 bytes) fitting within declared file size,
// valid pixel data offset, and all declared file bytes present.
inline bool isCompleteBmp(std::span<const std::uint8_t> bytes) noexcept {
    if (bytes.size() < 26U || bytes[0] != 'B' || bytes[1] != 'M') { return false; }
    const std::uint32_t fileSize = detail::readLe32(bytes, 2U);
    const std::uint32_t pixelOffset = detail::readLe32(bytes, 10U);
    const std::uint32_t dibSize = detail::readLe32(bytes, 14U);
    if (fileSize < 26U || dibSize < 12U) { return false; }
    const std::uint64_t headerEnd = std::uint64_t{14U} + dibSize;
    if (headerEnd > fileSize || pixelOffset < headerEnd || pixelOffset > fileSize) { return false; }
    return bytes.size() >= static_cast<std::size_t>(fileSize);
}

// ICO: ICONDIR header + count >= 1 directory entries whose image payloads fit in `bytes`.
inline bool isCompleteIco(std::span<const std::uint8_t> bytes) noexcept {
    if (bytes.size() < 22U) { return false; }
    if (bytes[0] != 0U || bytes[1] != 0U || bytes[2] != 1U || bytes[3] != 0U) { return false; }
    const std::uint16_t count = detail::readLe16(bytes, 4U);
    if (count == 0U) { return false; }
    const std::size_t dirEnd = 6U + static_cast<std::size_t>(count) * 16U;
    if (bytes.size() < dirEnd) { return false; }
    for (std::uint16_t i = 0; i < count; ++i) {
        const std::size_t entry = 6U + static_cast<std::size_t>(i) * 16U;
        const std::uint32_t bytesInRes = detail::readLe32(bytes, entry + 8U);
        const std::uint32_t imageOffset = detail::readLe32(bytes, entry + 12U);
        if (bytesInRes == 0U || imageOffset < dirEnd || imageOffset > bytes.size() ||
            bytes.size() - imageOffset < bytesInRes) {
            return false;
        }
    }
    return true;
}

inline bool isCompleteImagePayload(std::span<const std::uint8_t> bytes) noexcept {
    if (bytes.size() < 4U) { return false; }
    if (bytes[0] == 0x89U && bytes[1] == 0x50U && bytes[2] == 0x4EU && bytes[3] == 0x47U) {
        return isCompletePng(bytes);
    }
    if (bytes[0] == 0xFFU && bytes[1] == 0xD8U) { return isCompleteJpeg(bytes); }
    if (detail::tagEquals(bytes, 0U, "RIFF")) { return isCompleteWebp(bytes); }
    if (bytes[0] == 'G' && bytes[1] == 'I' && bytes[2] == 'F') { return isCompleteGif(bytes); }
    if (bytes[0] == 'B' && bytes[1] == 'M') { return isCompleteBmp(bytes); }
    if (bytes[0] == 0U && bytes[1] == 0U && bytes[2] == 1U && bytes[3] == 0U) {
        return isCompleteIco(bytes);
    }
    return false;
}

} // namespace dish::util
