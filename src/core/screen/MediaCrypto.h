// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Protocol 6/7 media lane key derivation, viewer tag, and AEAD sealing/opening
// (pre-expanded AES-256-GCM beforenm/afternm and ChaCha20-Poly1305-IETF via libsodium).

#pragma once

#include "core/screen/ScreenWire.h"
#include "core/screen/Secret.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace dish::screen {

inline constexpr std::size_t kMediaKeyBytes = 32;
inline constexpr std::size_t kMediaSaltBytes = 16;
inline constexpr std::size_t kViewerTagBytes = 8;
inline constexpr std::uint8_t kMediaDirUp = 0x00;
inline constexpr std::uint8_t kMediaDirDown = 0x01;

using MediaKey = Secret<kMediaKeyBytes>;
using ViewerSalt = Secret<kMediaSaltBytes>;
using StreamSalt = std::array<std::uint8_t, kMediaSaltBytes>;
using ViewerTag = std::array<std::uint8_t, kViewerTagBytes>;

struct StreamKeys {
    MediaKey up;
    MediaKey down;
};

// Ensures libsodium is initialized (idempotent).
bool initMediaCrypto() noexcept;

// True when this CPU supports hardware AES-256-GCM via libsodium; viewer.aead
// lists "aes256gcm" only when true (contract §Write).
bool hasHardwareAes() noexcept;

// First 8 bytes of SHA-256("satellite-viewer-tag" || viewerSalt).
ViewerTag viewerTagOf(const ViewerSalt& salt) noexcept;

// mediaKey(dir) = HKDF-SHA256(ikm = pairingKey, salt = streamSalt || viewerSalt,
//                             info = "satellite-media-v1" || dir(1) || streamId(4 BE))
void deriveMediaKeys(const std::uint8_t pairingKey[kMediaKeyBytes], const StreamSalt& streamSalt,
                     const ViewerSalt& viewerSalt, std::uint32_t streamId,
                     StreamKeys& out) noexcept;

class MediaSeal {
  public:
    MediaSeal() noexcept = default;
    ~MediaSeal() noexcept { disarm(); }

    MediaSeal(const MediaSeal&) = delete;
    MediaSeal& operator=(const MediaSeal&) = delete;

    // Arms the seal and pre-expands the AES-256-GCM key schedule + GHASH table
    // ONCE (via crypto_aead_aes256gcm_beforenm) so steady-state seal/open do
    // zero per-packet key expansion and zero heap allocations.
    bool arm(MediaCipher cipher, const MediaKey& key, std::uint32_t streamId) noexcept;
    void disarm() noexcept;

    bool isArmed() const noexcept { return armed_; }
    MediaCipher cipher() const noexcept { return cipher_; }
    std::uint32_t streamId() const noexcept { return streamId_; }

    // Seals `inner[0..innerLen)` into `out` (which must hold `innerLen + kMediaOverheadBytes`).
    // Returns sealed datagram length, or 0 on error.
    std::size_t seal(std::uint64_t packetNumber, const std::uint8_t* inner, std::size_t innerLen,
                     std::uint8_t* out) const noexcept;

    // Checks datagram bounds and matching streamId, returning packetNumber.
    bool readHeader(const std::uint8_t* datagram, std::size_t len,
                    std::uint64_t& packetNumber) const noexcept;

    // Opens `datagram` in place; on success, `inner` points to `datagram + kMediaClearHeaderBytes`
    // and `innerLen` is `len - kMediaOverheadBytes`.
    bool open(std::uint8_t* datagram, std::size_t len, const std::uint8_t*& inner,
              std::size_t& innerLen) const noexcept;

  private:
    // Opaque inline storage for libsodium's crypto_aead_aes256gcm_state (512
    // bytes, 16-byte aligned). Alignment is computed once in arm() via
    // std::align so there is zero heap allocation AND no alignas() padding
    // warning (MSVC C4324).
    static constexpr std::size_t kAesStateCapacity = 528U;
    static constexpr std::size_t kAesStateAlign = 64U;

    bool armed_ = false;
    bool hasAesState_ = false;
    MediaCipher cipher_ = MediaCipher::ChaCha20Poly1305;
    std::uint32_t streamId_ = 0U;
    MediaKey key_;
    std::size_t aesStateOffset_ = 0U;
    std::array<std::uint8_t, kAesStateCapacity + kAesStateAlign> aesStateStorage_{};
};

} // namespace dish::screen
