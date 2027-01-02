// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/moonlight/MoonlightCrypto.h"

#include "core/Bits.h"
#include "core/util/Hex.h"

#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <sodium.h>

#include <cstring>
#include <memory>

namespace dish::moonlight::crypto {

namespace {

using CipherCtx = std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)>;
using MdCtx = std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)>;
using PkeyPtr = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
using BioPtr = std::unique_ptr<BIO, decltype(&BIO_free)>;

constexpr std::size_t kMaxControlCipherPlaintext = 1024U;

CipherCtx newCipherCtx() { return {EVP_CIPHER_CTX_new(), &EVP_CIPHER_CTX_free}; }

// The 16-byte control-stream IV: all zero except byte[0] = low byte of seq. This
// matches Wolf's construction (iv_data[0] = native_to_little(seq)); the byte
// vectors in the test suite depend on it.
std::array<std::uint8_t, 16> controlIv(std::uint32_t seq) {
    std::array<std::uint8_t, 16> iv{};
    iv[0] = bits::lowByte(seq);
    return iv;
}

std::array<std::uint8_t, 12> videoIv(std::uint32_t rikeyId, std::uint32_t packetIndex) noexcept {
    std::array<std::uint8_t, 12> iv{};
    bits::storeLe32(iv.data() + 0, packetIndex);
    bits::storeLe32(iv.data() + 4, rikeyId);
    return iv;
}

std::array<std::uint8_t, 16> audioIv(std::uint32_t rikeyId, std::uint16_t rtpSeq) noexcept {
    std::array<std::uint8_t, 16> iv{};
    bits::storeBe32(iv.data() + 0, rikeyId + static_cast<std::uint32_t>(rtpSeq));
    return iv;
}

PkeyPtr loadPrivateKey(const std::string& pem) {
    BioPtr bio(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())), &BIO_free);
    if (!bio) { return {nullptr, &EVP_PKEY_free}; }
    EVP_PKEY* key = PEM_read_bio_PrivateKey(bio.get(), nullptr, nullptr, nullptr);
    return {key, &EVP_PKEY_free};
}

PkeyPtr loadPublicKey(const std::string& pem) {
    BioPtr bio(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())), &BIO_free);
    if (!bio) { return {nullptr, &EVP_PKEY_free}; }
    EVP_PKEY* key = PEM_read_bio_PUBKEY(bio.get(), nullptr, nullptr, nullptr);
    return {key, &EVP_PKEY_free};
}

} // namespace

std::array<std::uint8_t, kSha256Len> sha256(const std::uint8_t* data, std::size_t len) {
    std::array<std::uint8_t, kSha256Len> out{};
    unsigned int mdLen = 0;
    MdCtx ctx(EVP_MD_CTX_new(), &EVP_MD_CTX_free);
    if (ctx && EVP_DigestInit_ex(ctx.get(), EVP_sha256(), nullptr) == 1 &&
        EVP_DigestUpdate(ctx.get(), data, len) == 1 &&
        EVP_DigestFinal_ex(ctx.get(), out.data(), &mdLen) == 1) {
        return out;
    }
    out.fill(0);
    return out;
}

std::array<std::uint8_t, kSha256Len> sha256(const Bytes& data) {
    return sha256(data.data(), data.size());
}

std::array<std::uint8_t, kAesKey128> genAesKey(const std::uint8_t* salt, std::size_t saltLen,
                                               const std::string& pin) {
    Bytes buf;
    buf.reserve(saltLen + pin.size());
    buf.insert(buf.end(), salt, salt + saltLen);
    buf.insert(buf.end(), pin.begin(), pin.end());
    const auto digest = sha256(buf);
    std::array<std::uint8_t, kAesKey128> key{};
    std::memcpy(key.data(), digest.data(), kAesKey128);
    return key;
}

std::optional<Bytes> aesEcbEncrypt(const std::array<std::uint8_t, kAesKey128>& key,
                                   const Bytes& data) {
    if (data.empty() || (data.size() % kAesBlock) != 0) { return std::nullopt; }
    CipherCtx ctx = newCipherCtx();
    if (!ctx) { return std::nullopt; }
    if (EVP_EncryptInit_ex(ctx.get(), EVP_aes_128_ecb(), nullptr, key.data(), nullptr) != 1) {
        return std::nullopt;
    }
    EVP_CIPHER_CTX_set_padding(ctx.get(), 0);
    Bytes out(data.size() + kAesBlock);
    int outLen = 0;
    if (EVP_EncryptUpdate(ctx.get(), out.data(), &outLen, data.data(),
                          static_cast<int>(data.size())) != 1) {
        return std::nullopt;
    }
    int finalLen = 0;
    if (EVP_EncryptFinal_ex(ctx.get(), out.data() + outLen, &finalLen) != 1) {
        return std::nullopt;
    }
    out.resize(static_cast<std::size_t>(outLen) + static_cast<std::size_t>(finalLen));
    return out;
}

std::optional<Bytes> aesEcbDecrypt(const std::array<std::uint8_t, kAesKey128>& key,
                                   const Bytes& data) {
    if (data.empty() || (data.size() % kAesBlock) != 0) { return std::nullopt; }
    CipherCtx ctx = newCipherCtx();
    if (!ctx) { return std::nullopt; }
    if (EVP_DecryptInit_ex(ctx.get(), EVP_aes_128_ecb(), nullptr, key.data(), nullptr) != 1) {
        return std::nullopt;
    }
    EVP_CIPHER_CTX_set_padding(ctx.get(), 0);
    Bytes out(data.size() + kAesBlock);
    int outLen = 0;
    if (EVP_DecryptUpdate(ctx.get(), out.data(), &outLen, data.data(),
                          static_cast<int>(data.size())) != 1) {
        return std::nullopt;
    }
    int finalLen = 0;
    if (EVP_DecryptFinal_ex(ctx.get(), out.data() + outLen, &finalLen) != 1) {
        return std::nullopt;
    }
    out.resize(static_cast<std::size_t>(outLen) + static_cast<std::size_t>(finalLen));
    return out;
}

std::optional<Bytes> sealControl(const std::array<std::uint8_t, kAesKey128>& key, std::uint32_t seq,
                                 const std::uint8_t* plaintext, std::size_t len) {
    CipherCtx ctx = newCipherCtx();
    if (!ctx) { return std::nullopt; }
    const auto iv = controlIv(seq);
    if (EVP_EncryptInit_ex(ctx.get(), EVP_aes_128_gcm(), nullptr, nullptr, nullptr) != 1) {
        return std::nullopt;
    }
    if (EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_IVLEN, static_cast<int>(iv.size()),
                            nullptr) != 1) {
        return std::nullopt;
    }
    if (EVP_EncryptInit_ex(ctx.get(), nullptr, nullptr, key.data(), iv.data()) != 1) {
        return std::nullopt;
    }
    EVP_CIPHER_CTX_set_padding(ctx.get(), 0);

    Bytes cipher(len);
    int outLen = 0;
    if (len > 0 && EVP_EncryptUpdate(ctx.get(), cipher.data(), &outLen, plaintext,
                                     static_cast<int>(len)) != 1) {
        return std::nullopt;
    }
    int finalLen = 0;
    if (EVP_EncryptFinal_ex(ctx.get(), cipher.data() + outLen, &finalLen) != 1) {
        return std::nullopt;
    }
    cipher.resize(static_cast<std::size_t>(outLen) + static_cast<std::size_t>(finalLen));

    std::array<std::uint8_t, kGcmTagSize> tag{};
    if (EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_GET_TAG, static_cast<int>(tag.size()),
                            tag.data()) != 1) {
        return std::nullopt;
    }

    // [type LE][len LE][seq LE][tag][ciphertext]. len = seq(4) + tag(16) + ct.
    const auto pktLen = static_cast<std::uint16_t>(4 + kGcmTagSize + cipher.size());
    Bytes out(4 + 4 + kGcmTagSize + cipher.size());
    bits::storeLe16(out.data() + 0, 0x0001);
    bits::storeLe16(out.data() + 2, pktLen);
    bits::storeLe32(out.data() + 4, seq);
    std::memcpy(out.data() + 8, tag.data(), kGcmTagSize);
    if (!cipher.empty()) {
        std::memcpy(out.data() + 8 + kGcmTagSize, cipher.data(), cipher.size());
    }
    return out;
}

std::optional<Bytes> openControl(const std::array<std::uint8_t, kAesKey128>& key,
                                 const std::uint8_t* packet, std::size_t len) {
    // Minimum: type(2)+len(2)+seq(4)+tag(16) = 24.
    if (packet == nullptr || len < 24) { return std::nullopt; }
    if (bits::loadLe16(packet) != 0x0001) { return std::nullopt; }
    const std::uint16_t pktLen = bits::loadLe16(packet + 2);
    if (static_cast<std::size_t>(pktLen) + 4 > len) { return std::nullopt; }
    if (pktLen < 4 + kGcmTagSize) { return std::nullopt; }
    const std::uint32_t seq = bits::loadLe32(packet + 4);
    const std::uint8_t* tag = packet + 8;
    const std::uint8_t* cipher = packet + 8 + kGcmTagSize;
    const std::size_t cipherLen = pktLen - 4 - kGcmTagSize;

    CipherCtx ctx = newCipherCtx();
    if (!ctx) { return std::nullopt; }
    const auto iv = controlIv(seq);
    if (EVP_DecryptInit_ex(ctx.get(), EVP_aes_128_gcm(), nullptr, nullptr, nullptr) != 1) {
        return std::nullopt;
    }
    if (EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_IVLEN, static_cast<int>(iv.size()),
                            nullptr) != 1) {
        return std::nullopt;
    }
    if (EVP_DecryptInit_ex(ctx.get(), nullptr, nullptr, key.data(), iv.data()) != 1) {
        return std::nullopt;
    }
    EVP_CIPHER_CTX_set_padding(ctx.get(), 0);

    Bytes plain(cipherLen);
    int outLen = 0;
    if (cipherLen > 0 && EVP_DecryptUpdate(ctx.get(), plain.data(), &outLen, cipher,
                                           static_cast<int>(cipherLen)) != 1) {
        return std::nullopt;
    }
    if (EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_TAG, static_cast<int>(kGcmTagSize),
                            const_cast<std::uint8_t*>(tag)) != 1) {
        return std::nullopt;
    }
    int finalLen = 0;
    // Non-1 here means the tag did not verify: tampered or wrong key.
    if (EVP_DecryptFinal_ex(ctx.get(), plain.data() + outLen, &finalLen) != 1) {
        return std::nullopt;
    }
    plain.resize(static_cast<std::size_t>(outLen) + static_cast<std::size_t>(finalLen));
    return plain;
}

ControlCipher::ControlCipher() = default;

ControlCipher::~ControlCipher() {
    clearKey();
    if (encCtx_ != nullptr) { EVP_CIPHER_CTX_free(encCtx_); }
    if (decCtx_ != nullptr) { EVP_CIPHER_CTX_free(decCtx_); }
}

void ControlCipher::clearKey() noexcept {
    keySet_ = false;
    if (encCtx_ != nullptr) { EVP_CIPHER_CTX_reset(encCtx_); }
    if (decCtx_ != nullptr) { EVP_CIPHER_CTX_reset(decCtx_); }
}

bool ControlCipher::setKey(const std::array<std::uint8_t, kAesKey128>& key) {
    clearKey();
    if (encCtx_ == nullptr) { encCtx_ = EVP_CIPHER_CTX_new(); }
    if (decCtx_ == nullptr) { decCtx_ = EVP_CIPHER_CTX_new(); }
    if (encCtx_ == nullptr || decCtx_ == nullptr) { return false; }

    constexpr int kIvLen = 16;
    if (EVP_EncryptInit_ex(encCtx_, EVP_aes_128_gcm(), nullptr, nullptr, nullptr) != 1 ||
        EVP_CIPHER_CTX_ctrl(encCtx_, EVP_CTRL_GCM_SET_IVLEN, kIvLen, nullptr) != 1 ||
        EVP_EncryptInit_ex(encCtx_, nullptr, nullptr, key.data(), nullptr) != 1 ||
        EVP_CIPHER_CTX_set_padding(encCtx_, 0) != 1) {
        clearKey();
        return false;
    }
    if (EVP_DecryptInit_ex(decCtx_, EVP_aes_128_gcm(), nullptr, nullptr, nullptr) != 1 ||
        EVP_CIPHER_CTX_ctrl(decCtx_, EVP_CTRL_GCM_SET_IVLEN, kIvLen, nullptr) != 1 ||
        EVP_DecryptInit_ex(decCtx_, nullptr, nullptr, key.data(), nullptr) != 1 ||
        EVP_CIPHER_CTX_set_padding(decCtx_, 0) != 1) {
        clearKey();
        return false;
    }
    keySet_ = true;
    return true;
}

std::size_t ControlCipher::seal(std::uint32_t seq, const std::uint8_t* plaintext, std::size_t ptLen,
                                std::uint8_t* out) noexcept {
    if (!keySet_ || encCtx_ == nullptr || plaintext == nullptr || out == nullptr || ptLen == 0U ||
        ptLen > kMaxControlCipherPlaintext) {
        return 0U;
    }

    const auto iv = controlIv(seq);
    if (EVP_EncryptInit_ex(encCtx_, nullptr, nullptr, nullptr, iv.data()) != 1) { return 0U; }

    std::uint8_t* ct = out + kOverhead;
    int ctLen = 0;
    if (EVP_EncryptUpdate(encCtx_, ct, &ctLen, plaintext, static_cast<int>(ptLen)) != 1) {
        return 0U;
    }
    int finalLen = 0;
    if (EVP_EncryptFinal_ex(encCtx_, ct + ctLen, &finalLen) != 1) { return 0U; }
    const auto cipherLen = static_cast<std::size_t>(ctLen) + static_cast<std::size_t>(finalLen);
    if (EVP_CIPHER_CTX_ctrl(encCtx_, EVP_CTRL_GCM_GET_TAG, static_cast<int>(kTagSize),
                            out + kHeaderSize + kSeqSize) != 1) {
        return 0U;
    }

    bits::storeLe16(out, 0x0001U);
    bits::storeLe16(out + 2, static_cast<std::uint16_t>(kSeqSize + kTagSize + cipherLen));
    bits::storeLe32(out + kHeaderSize, seq);
    return kOverhead + cipherLen;
}

std::optional<std::size_t> ControlCipher::open(const std::uint8_t* packet, std::size_t len,
                                               std::uint8_t* out, std::size_t outCap) noexcept {
    if (!keySet_ || decCtx_ == nullptr || packet == nullptr || out == nullptr || len < kOverhead) {
        return std::nullopt;
    }
    if (bits::loadLe16(packet) != 0x0001U) { return std::nullopt; }
    const std::size_t declared = bits::loadLe16(packet + 2);
    if (declared < kSeqSize + kTagSize || declared + kHeaderSize > len) { return std::nullopt; }
    const std::uint32_t seq = bits::loadLe32(packet + kHeaderSize);
    const std::uint8_t* tag = packet + kHeaderSize + kSeqSize;
    const std::uint8_t* ct = tag + kTagSize;
    const std::size_t ctLen = declared - kSeqSize - kTagSize;
    if (ctLen > outCap) { return std::nullopt; }

    const auto iv = controlIv(seq);
    if (EVP_DecryptInit_ex(decCtx_, nullptr, nullptr, nullptr, iv.data()) != 1) {
        return std::nullopt;
    }
    int ptLen = 0;
    if (ctLen > 0U && EVP_DecryptUpdate(decCtx_, out, &ptLen, ct, static_cast<int>(ctLen)) != 1) {
        return std::nullopt;
    }
    std::array<std::uint8_t, kTagSize> tagCopy{};
    std::memcpy(tagCopy.data(), tag, kTagSize);
    if (EVP_CIPHER_CTX_ctrl(decCtx_, EVP_CTRL_GCM_SET_TAG, static_cast<int>(kTagSize),
                            tagCopy.data()) != 1) {
        return std::nullopt;
    }
    int finalLen = 0;
    if (EVP_DecryptFinal_ex(decCtx_, out + ptLen, &finalLen) != 1) { return std::nullopt; }
    return static_cast<std::size_t>(ptLen) + static_cast<std::size_t>(finalLen);
}

ControlSealer::ControlSealer(const std::array<std::uint8_t, kAesKey128>& key) {
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (ctx == nullptr) { return; }
    const auto iv = controlIv(0);
    // Cipher + IV length + key are configured ONCE; per-packet seals only swap
    // the IV, so the AES key schedule is built a single time.
    if (EVP_EncryptInit_ex(ctx, EVP_aes_128_gcm(), nullptr, nullptr, nullptr) != 1 ||
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, static_cast<int>(iv.size()), nullptr) !=
            1 ||
        EVP_EncryptInit_ex(ctx, nullptr, nullptr, key.data(), iv.data()) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        return;
    }
    EVP_CIPHER_CTX_set_padding(ctx, 0);
    ctx_ = ctx;
    // Sized once for the largest control payload we ever send (input packets are
    // tens of bytes); seal() never grows it, so the hot path never allocates.
    buffer_.resize(8 + kGcmTagSize + 256);
}

ControlSealer::~ControlSealer() {
    if (ctx_ != nullptr) { EVP_CIPHER_CTX_free(static_cast<EVP_CIPHER_CTX*>(ctx_)); }
}

const std::uint8_t* ControlSealer::seal(std::uint32_t seq, const std::uint8_t* plaintext,
                                        std::size_t len, std::size_t* outLen) noexcept {
    if (ctx_ == nullptr || outLen == nullptr || len + 8 + kGcmTagSize > buffer_.size()) {
        return nullptr;
    }
    auto* ctx = static_cast<EVP_CIPHER_CTX*>(ctx_);
    const auto iv = controlIv(seq);
    // Re-arm with the new IV only; cipher and key are retained from the ctor.
    if (EVP_EncryptInit_ex(ctx, nullptr, nullptr, nullptr, iv.data()) != 1) { return nullptr; }

    std::uint8_t* cipherOut = buffer_.data() + 8 + kGcmTagSize;
    int outBytes = 0;
    if (len > 0 &&
        EVP_EncryptUpdate(ctx, cipherOut, &outBytes, plaintext, static_cast<int>(len)) != 1) {
        return nullptr;
    }
    int finalBytes = 0;
    if (EVP_EncryptFinal_ex(ctx, cipherOut + outBytes, &finalBytes) != 1) { return nullptr; }
    const auto cipherLen =
        static_cast<std::size_t>(outBytes) + static_cast<std::size_t>(finalBytes);
    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, static_cast<int>(kGcmTagSize),
                            buffer_.data() + 8) != 1) {
        return nullptr;
    }
    bits::storeLe16(buffer_.data() + 0, 0x0001);
    bits::storeLe16(buffer_.data() + 2, static_cast<std::uint16_t>(4 + kGcmTagSize + cipherLen));
    bits::storeLe32(buffer_.data() + 4, seq);
    *outLen = 8 + kGcmTagSize + cipherLen;
    return buffer_.data();
}

ControlOpener::ControlOpener(const std::array<std::uint8_t, kAesKey128>& key) {
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (ctx == nullptr) { return; }
    const auto iv = controlIv(0);
    // Cipher + IV length + key are configured ONCE; per-packet opens only swap
    // the IV and tag, so the AES key schedule is built a single time.
    if (EVP_DecryptInit_ex(ctx, EVP_aes_128_gcm(), nullptr, nullptr, nullptr) != 1 ||
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, static_cast<int>(iv.size()), nullptr) !=
            1 ||
        EVP_DecryptInit_ex(ctx, nullptr, nullptr, key.data(), iv.data()) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        return;
    }
    EVP_CIPHER_CTX_set_padding(ctx, 0);
    ctx_ = ctx;
    // Sized once for any ENet MTU control packet; open() never reallocates.
    buffer_.resize(2048);
}

ControlOpener::~ControlOpener() {
    if (ctx_ != nullptr) { EVP_CIPHER_CTX_free(static_cast<EVP_CIPHER_CTX*>(ctx_)); }
}

const std::uint8_t* ControlOpener::open(const std::uint8_t* packet, std::size_t len,
                                        std::size_t* outLen) noexcept {
    if (ctx_ == nullptr || outLen == nullptr || packet == nullptr || len < 24) { return nullptr; }
    if (bits::loadLe16(packet) != 0x0001) { return nullptr; }
    const std::uint16_t pktLen = bits::loadLe16(packet + 2);
    if (static_cast<std::size_t>(pktLen) + 4 > len) { return nullptr; }
    if (pktLen < 4 + kGcmTagSize) { return nullptr; }
    const std::uint32_t seq = bits::loadLe32(packet + 4);
    const std::uint8_t* tag = packet + 8;
    const std::uint8_t* cipher = packet + 8 + kGcmTagSize;
    const std::size_t cipherLen = pktLen - 4 - kGcmTagSize;
    if (cipherLen > buffer_.size()) { return nullptr; }

    auto* ctx = static_cast<EVP_CIPHER_CTX*>(ctx_);
    const auto iv = controlIv(seq);
    if (EVP_DecryptInit_ex(ctx, nullptr, nullptr, nullptr, iv.data()) != 1) { return nullptr; }

    int outBytes = 0;
    if (cipherLen > 0 && EVP_DecryptUpdate(ctx, buffer_.data(), &outBytes, cipher,
                                           static_cast<int>(cipherLen)) != 1) {
        return nullptr;
    }
    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, static_cast<int>(kGcmTagSize),
                            const_cast<std::uint8_t*>(tag)) != 1) {
        return nullptr;
    }
    int finalBytes = 0;
    if (EVP_DecryptFinal_ex(ctx, buffer_.data() + outBytes, &finalBytes) != 1) { return nullptr; }
    *outLen = static_cast<std::size_t>(outBytes) + static_cast<std::size_t>(finalBytes);
    return buffer_.data();
}

VideoAesGcmOpener::VideoAesGcmOpener(const std::array<std::uint8_t, kAesKey128>& key,
                                     std::uint32_t rikeyId)
    : rikeyId_(rikeyId) {
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (ctx == nullptr) { return; }
    const auto iv = videoIv(rikeyId_, 0U);
    if (EVP_DecryptInit_ex(ctx, EVP_aes_128_gcm(), nullptr, nullptr, nullptr) != 1 ||
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, static_cast<int>(iv.size()), nullptr) !=
            1 ||
        EVP_DecryptInit_ex(ctx, nullptr, nullptr, key.data(), iv.data()) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        return;
    }
    EVP_CIPHER_CTX_set_padding(ctx, 0);
    ctx_ = ctx;
    buffer_.resize(2048U);
}

VideoAesGcmOpener::~VideoAesGcmOpener() {
    if (ctx_ != nullptr) { EVP_CIPHER_CTX_free(static_cast<EVP_CIPHER_CTX*>(ctx_)); }
}

const std::uint8_t* VideoAesGcmOpener::open(std::uint32_t packetIndex, const std::uint8_t* tag,
                                            const std::uint8_t* ciphertext, std::size_t len,
                                            std::size_t* outLen) noexcept {
    if (ctx_ == nullptr || tag == nullptr || ciphertext == nullptr || outLen == nullptr ||
        len > buffer_.size()) {
        return nullptr;
    }
    auto* ctx = static_cast<EVP_CIPHER_CTX*>(ctx_);
    const auto iv = videoIv(rikeyId_, packetIndex);
    if (EVP_DecryptInit_ex(ctx, nullptr, nullptr, nullptr, iv.data()) != 1) { return nullptr; }
    int outBytes = 0;
    if (len > 0U &&
        EVP_DecryptUpdate(ctx, buffer_.data(), &outBytes, ciphertext, static_cast<int>(len)) != 1) {
        return nullptr;
    }
    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, static_cast<int>(kGcmTagSize),
                            const_cast<std::uint8_t*>(tag)) != 1) {
        return nullptr;
    }
    int finalBytes = 0;
    if (EVP_DecryptFinal_ex(ctx, buffer_.data() + outBytes, &finalBytes) != 1) { return nullptr; }
    *outLen = static_cast<std::size_t>(outBytes) + static_cast<std::size_t>(finalBytes);
    return buffer_.data();
}

std::optional<Bytes> sealVideoPacket(const std::array<std::uint8_t, kAesKey128>& key,
                                     std::uint32_t rikeyId, std::uint32_t packetIndex,
                                     const std::uint8_t* plaintext, std::size_t len,
                                     std::array<std::uint8_t, kGcmTagSize>& tagOut) {
    CipherCtx ctx = newCipherCtx();
    if (!ctx) { return std::nullopt; }
    const auto iv = videoIv(rikeyId, packetIndex);
    if (EVP_EncryptInit_ex(ctx.get(), EVP_aes_128_gcm(), nullptr, nullptr, nullptr) != 1 ||
        EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_IVLEN, static_cast<int>(iv.size()),
                            nullptr) != 1 ||
        EVP_EncryptInit_ex(ctx.get(), nullptr, nullptr, key.data(), iv.data()) != 1) {
        return std::nullopt;
    }
    EVP_CIPHER_CTX_set_padding(ctx.get(), 0);
    Bytes cipher(len);
    int outLen = 0;
    if (len > 0U && EVP_EncryptUpdate(ctx.get(), cipher.data(), &outLen, plaintext,
                                      static_cast<int>(len)) != 1) {
        return std::nullopt;
    }
    int finalLen = 0;
    if (EVP_EncryptFinal_ex(ctx.get(), cipher.data() + outLen, &finalLen) != 1) {
        return std::nullopt;
    }
    if (EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_GET_TAG, static_cast<int>(kGcmTagSize),
                            tagOut.data()) != 1) {
        return std::nullopt;
    }
    cipher.resize(static_cast<std::size_t>(outLen) + static_cast<std::size_t>(finalLen));
    return cipher;
}

AudioAesCbcOpener::AudioAesCbcOpener(const std::array<std::uint8_t, kAesKey128>& key,
                                     std::uint32_t rikeyId)
    : rikeyId_(rikeyId) {
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (ctx == nullptr) { return; }
    const auto iv = audioIv(rikeyId_, 0U);
    if (EVP_DecryptInit_ex(ctx, EVP_aes_128_cbc(), nullptr, key.data(), iv.data()) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        return;
    }
    EVP_CIPHER_CTX_set_padding(ctx, 1);
    ctx_ = ctx;
    buffer_.resize(2048U);
}

AudioAesCbcOpener::~AudioAesCbcOpener() {
    if (ctx_ != nullptr) { EVP_CIPHER_CTX_free(static_cast<EVP_CIPHER_CTX*>(ctx_)); }
}

const std::uint8_t* AudioAesCbcOpener::open(std::uint16_t rtpSeq, const std::uint8_t* ciphertext,
                                            std::size_t len, std::size_t* outLen) noexcept {
    if (ctx_ == nullptr || ciphertext == nullptr || outLen == nullptr || len == 0U ||
        (len % kAesBlock) != 0U || len + kAesBlock > buffer_.size()) {
        return nullptr;
    }
    auto* ctx = static_cast<EVP_CIPHER_CTX*>(ctx_);
    const auto iv = audioIv(rikeyId_, rtpSeq);
    if (EVP_DecryptInit_ex(ctx, nullptr, nullptr, nullptr, iv.data()) != 1) { return nullptr; }
    EVP_CIPHER_CTX_set_padding(ctx, 1);
    int outBytes = 0;
    if (EVP_DecryptUpdate(ctx, buffer_.data(), &outBytes, ciphertext, static_cast<int>(len)) != 1) {
        return nullptr;
    }
    int finalBytes = 0;
    if (EVP_DecryptFinal_ex(ctx, buffer_.data() + outBytes, &finalBytes) != 1) { return nullptr; }
    *outLen = static_cast<std::size_t>(outBytes) + static_cast<std::size_t>(finalBytes);
    return buffer_.data();
}

std::optional<Bytes> sealAudioPacket(const std::array<std::uint8_t, kAesKey128>& key,
                                     std::uint32_t rikeyId, std::uint16_t rtpSeq,
                                     const std::uint8_t* plaintext, std::size_t len) {
    CipherCtx ctx = newCipherCtx();
    if (!ctx) { return std::nullopt; }
    const auto iv = audioIv(rikeyId, rtpSeq);
    if (EVP_EncryptInit_ex(ctx.get(), EVP_aes_128_cbc(), nullptr, key.data(), iv.data()) != 1) {
        return std::nullopt;
    }
    EVP_CIPHER_CTX_set_padding(ctx.get(), 1);
    Bytes cipher(len + kAesBlock);
    int outLen = 0;
    if (len > 0U && EVP_EncryptUpdate(ctx.get(), cipher.data(), &outLen, plaintext,
                                      static_cast<int>(len)) != 1) {
        return std::nullopt;
    }
    int finalLen = 0;
    if (EVP_EncryptFinal_ex(ctx.get(), cipher.data() + outLen, &finalLen) != 1) {
        return std::nullopt;
    }
    cipher.resize(static_cast<std::size_t>(outLen) + static_cast<std::size_t>(finalLen));
    return cipher;
}

std::optional<Bytes> rsaSign(const std::string& privateKeyPem, const std::uint8_t* msg,
                             std::size_t len) {
    PkeyPtr key = loadPrivateKey(privateKeyPem);
    if (!key) { return std::nullopt; }
    MdCtx ctx(EVP_MD_CTX_new(), &EVP_MD_CTX_free);
    if (!ctx) { return std::nullopt; }
    if (EVP_DigestSignInit(ctx.get(), nullptr, EVP_sha256(), nullptr, key.get()) != 1) {
        return std::nullopt;
    }
    if (EVP_DigestSignUpdate(ctx.get(), msg, len) != 1) { return std::nullopt; }
    std::size_t sigLen = 0;
    if (EVP_DigestSignFinal(ctx.get(), nullptr, &sigLen) != 1) { return std::nullopt; }
    Bytes sig(sigLen);
    if (EVP_DigestSignFinal(ctx.get(), sig.data(), &sigLen) != 1) { return std::nullopt; }
    sig.resize(sigLen);
    return sig;
}

bool rsaVerify(const std::string& publicKeyPem, const std::uint8_t* msg, std::size_t msgLen,
               const std::uint8_t* sig, std::size_t sigLen) {
    PkeyPtr key = loadPublicKey(publicKeyPem);
    if (!key) { return false; }
    MdCtx ctx(EVP_MD_CTX_new(), &EVP_MD_CTX_free);
    if (!ctx) { return false; }
    if (EVP_DigestVerifyInit(ctx.get(), nullptr, EVP_sha256(), nullptr, key.get()) != 1) {
        return false;
    }
    if (EVP_DigestVerifyUpdate(ctx.get(), msg, msgLen) != 1) { return false; }
    return EVP_DigestVerifyFinal(ctx.get(), sig, sigLen) == 1;
}

Bytes randomBytes(std::size_t n) {
    Bytes out(n);
    if (n > 0U) { randombytes_buf(out.data(), n); }
    return out;
}

std::string hexEncode(const std::uint8_t* data, std::size_t len) {
    return util::toHexUpper(data, len);
}

std::string hexEncode(const Bytes& data) { return util::toHexUpper(data); }

std::optional<Bytes> hexDecode(const std::string& hex) { return util::fromHex(hex); }

} // namespace dish::moonlight::crypto
