// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/screen/MediaCrypto.h"

#include "core/Bits.h"

#include <sodium.h>

#include <cstring>
#include <memory>

namespace dish::screen {

namespace {

static_assert(sizeof(crypto_aead_aes256gcm_state) <= 528U,
              "MediaSeal::kAesStateCapacity must hold crypto_aead_aes256gcm_state");
static_assert(alignof(crypto_aead_aes256gcm_state) <= 64U,
              "MediaSeal::kAesStateAlign must satisfy crypto_aead_aes256gcm_state");

void hmacSha256(const std::uint8_t* key, std::size_t keyLen, const std::uint8_t* msg,
                std::size_t msgLen, std::uint8_t out[crypto_auth_hmacsha256_BYTES]) noexcept {
    crypto_auth_hmacsha256_state st{};
    crypto_auth_hmacsha256_init(&st, key, keyLen);
    crypto_auth_hmacsha256_update(&st, msg, msgLen);
    crypto_auth_hmacsha256_final(&st, out);
}

void buildNonce(std::uint64_t packetNumber, std::uint8_t nonce[12]) noexcept {
    nonce[0] = 0U;
    nonce[1] = 0U;
    nonce[2] = 0U;
    nonce[3] = 0U;
    bits::storeBe64(nonce + 4, packetNumber);
}

void deriveOneKey(const std::uint8_t prk[crypto_auth_hmacsha256_BYTES], std::uint8_t direction,
                  std::uint32_t streamId, MediaKey& out) noexcept {
    static constexpr char kLabel[] = "satellite-media-v1";
    constexpr std::size_t kLabelLen = sizeof(kLabel) - 1U;
    std::array<std::uint8_t, kLabelLen + 1U + 4U + 1U> info{};
    std::memcpy(info.data(), kLabel, kLabelLen);
    info[kLabelLen] = direction;
    bits::storeBe32(info.data() + kLabelLen + 1U, streamId);
    info[kLabelLen + 5U] = 0x01U;

    std::uint8_t t1[crypto_auth_hmacsha256_BYTES]{};
    hmacSha256(prk, crypto_auth_hmacsha256_BYTES, info.data(), info.size(), t1);
    out.copyFrom(t1);
    sodium_memzero(t1, sizeof(t1));
}

} // namespace

bool initMediaCrypto() noexcept { return sodium_init() >= 0; }

bool hasHardwareAes() noexcept {
    if (!initMediaCrypto()) { return false; }
    return crypto_aead_aes256gcm_is_available() != 0;
}

ViewerTag viewerTagOf(const ViewerSalt& salt) noexcept {
    static constexpr char kPrefix[] = "satellite-viewer-tag";
    constexpr std::size_t kPrefixLen = sizeof(kPrefix) - 1U;
    crypto_hash_sha256_state st{};
    crypto_hash_sha256_init(&st);
    crypto_hash_sha256_update(&st, reinterpret_cast<const std::uint8_t*>(kPrefix), kPrefixLen);
    crypto_hash_sha256_update(&st, salt.data(), salt.size());
    std::uint8_t digest[crypto_hash_sha256_BYTES]{};
    crypto_hash_sha256_final(&st, digest);
    ViewerTag tag{};
    std::memcpy(tag.data(), digest, tag.size());
    sodium_memzero(digest, sizeof(digest));
    return tag;
}

void deriveMediaKeys(const std::uint8_t pairingKey[kMediaKeyBytes], const StreamSalt& streamSalt,
                     const ViewerSalt& viewerSalt, std::uint32_t streamId,
                     StreamKeys& out) noexcept {
    std::array<std::uint8_t, kMediaSaltBytes * 2U> combinedSalt{};
    std::memcpy(combinedSalt.data(), streamSalt.data(), kMediaSaltBytes);
    std::memcpy(combinedSalt.data() + kMediaSaltBytes, viewerSalt.data(), kMediaSaltBytes);

    std::uint8_t prk[crypto_auth_hmacsha256_BYTES]{};
    hmacSha256(combinedSalt.data(), combinedSalt.size(), pairingKey, kMediaKeyBytes, prk);
    deriveOneKey(prk, kMediaDirUp, streamId, out.up);
    deriveOneKey(prk, kMediaDirDown, streamId, out.down);

    sodium_memzero(prk, sizeof(prk));
    sodium_memzero(combinedSalt.data(), combinedSalt.size());
}

bool MediaSeal::arm(MediaCipher cipher, const MediaKey& key, std::uint32_t streamId) noexcept {
    disarm();
    if (!initMediaCrypto()) { return false; }
    if (cipher == MediaCipher::Aes256Gcm) {
        if (!hasHardwareAes()) { return false; }
        void* ptr = aesStateStorage_.data();
        std::size_t space = aesStateStorage_.size();
        void* aligned = std::align(alignof(crypto_aead_aes256gcm_state),
                                   sizeof(crypto_aead_aes256gcm_state), ptr, space);
        if (aligned == nullptr) { return false; }
        aesStateOffset_ = static_cast<std::size_t>(static_cast<const std::uint8_t*>(aligned) -
                                                   aesStateStorage_.data());
        auto* state = static_cast<crypto_aead_aes256gcm_state*>(aligned);
        if (crypto_aead_aes256gcm_beforenm(state, key.data()) != 0) {
            aesStateOffset_ = 0U;
            sodium_memzero(aesStateStorage_.data(), aesStateStorage_.size());
            return false;
        }
        hasAesState_ = true;
    }
    cipher_ = cipher;
    streamId_ = streamId;
    key_.copyFrom(key.data());
    armed_ = true;
    return true;
}

void MediaSeal::disarm() noexcept {
    armed_ = false;
    hasAesState_ = false;
    streamId_ = 0U;
    aesStateOffset_ = 0U;
    key_.wipe();
    sodium_memzero(aesStateStorage_.data(), aesStateStorage_.size());
}

std::size_t MediaSeal::seal(std::uint64_t packetNumber, const std::uint8_t* inner,
                            std::size_t innerLen, std::uint8_t* out) const noexcept {
    if (!armed_ || inner == nullptr || out == nullptr || innerLen == 0U ||
        innerLen > kMediaInnerMaxBytes) {
        return 0U;
    }
    bits::storeBe32(out, streamId_);
    bits::storeBe64(out + 4, packetNumber);
    std::uint8_t nonce[12]{};
    buildNonce(packetNumber, nonce);
    unsigned long long ctLen = 0ULL;
    int rc = -1;
    if (cipher_ == MediaCipher::Aes256Gcm) {
        if (!hasAesState_) { return 0U; }
        const auto* state = reinterpret_cast<const crypto_aead_aes256gcm_state*>(
            aesStateStorage_.data() + aesStateOffset_);
        rc = crypto_aead_aes256gcm_encrypt_afternm(out + kMediaClearHeaderBytes, &ctLen, inner,
                                                   innerLen, out, kMediaClearHeaderBytes, nullptr,
                                                   nonce, state);
    } else {
        rc = crypto_aead_chacha20poly1305_ietf_encrypt(out + kMediaClearHeaderBytes, &ctLen, inner,
                                                       innerLen, out, kMediaClearHeaderBytes,
                                                       nullptr, nonce, key_.data());
    }
    if (rc != 0) { return 0U; }
    return kMediaClearHeaderBytes + static_cast<std::size_t>(ctLen);
}

bool MediaSeal::readHeader(const std::uint8_t* datagram, std::size_t len,
                           std::uint64_t& packetNumber) const noexcept {
    if (!armed_ || datagram == nullptr || len <= kMediaOverheadBytes ||
        len > kMediaDatagramMaxBytes) {
        return false;
    }
    if (bits::loadBe32(datagram) != streamId_) { return false; }
    packetNumber = bits::loadBe64(datagram + 4);
    return true;
}

bool MediaSeal::open(std::uint8_t* datagram, std::size_t len, const std::uint8_t*& inner,
                     std::size_t& innerLen) const noexcept {
    std::uint64_t packetNumber = 0ULL;
    if (!readHeader(datagram, len, packetNumber)) { return false; }
    std::uint8_t nonce[12]{};
    buildNonce(packetNumber, nonce);
    unsigned long long ptLen = 0ULL;
    int rc = -1;
    if (cipher_ == MediaCipher::Aes256Gcm) {
        if (!hasAesState_) { return false; }
        const auto* state = reinterpret_cast<const crypto_aead_aes256gcm_state*>(
            aesStateStorage_.data() + aesStateOffset_);
        rc = crypto_aead_aes256gcm_decrypt_afternm(
            datagram + kMediaClearHeaderBytes, &ptLen, nullptr, datagram + kMediaClearHeaderBytes,
            len - kMediaClearHeaderBytes, datagram, kMediaClearHeaderBytes, nonce, state);
    } else {
        rc = crypto_aead_chacha20poly1305_ietf_decrypt(
            datagram + kMediaClearHeaderBytes, &ptLen, nullptr, datagram + kMediaClearHeaderBytes,
            len - kMediaClearHeaderBytes, datagram, kMediaClearHeaderBytes, nonce, key_.data());
    }
    if (rc != 0 || ptLen == 0ULL) { return false; }
    inner = datagram + kMediaClearHeaderBytes;
    innerLen = static_cast<std::size_t>(ptLen);
    return true;
}

} // namespace dish::screen
