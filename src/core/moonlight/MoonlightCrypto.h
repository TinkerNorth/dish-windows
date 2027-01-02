// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Moonlight cryptographic primitives, built on OpenSSL's EVP layer.
//
// The Satellite protocol-1 path uses libsodium (ChaCha20-Poly1305, HKDF,
// HMAC-SHA256) in core/wire/SessionCrypto and is untouched. The Moonlight
// (GameStream) path needs primitives libsodium does not offer — AES-128-ECB,
// AES-128-GCM with a 16-byte IV, RSA-2048 sign/verify, and X.509 generation — so
// this module links OpenSSL, exactly as the MIT-licensed Wolf reference does.
// The algorithm choices and the control-stream IV construction are adapted from
// Wolf (src/moonlight-protocol/crypto); see THIRD_PARTY.md.
//
// Everything here is deterministic given its inputs and unit-tested against the
// byte-exact vectors published in Wolf's docs and testControl.cpp.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// OpenSSL's EVP_CIPHER_CTX without pulling evp.h into every includer.
struct evp_cipher_ctx_st;

namespace dish::moonlight::crypto {

inline constexpr std::size_t kAesBlock = 16;
inline constexpr std::size_t kGcmTagSize = 16;
inline constexpr std::size_t kAesKey128 = 16;
inline constexpr std::size_t kSha256Len = 32;

using Bytes = std::vector<std::uint8_t>;

// SHA-256 of `data`, 32 raw bytes.
std::array<std::uint8_t, kSha256Len> sha256(const std::uint8_t* data, std::size_t len);
std::array<std::uint8_t, kSha256Len> sha256(const Bytes& data);

// The pairing AES key: first 16 bytes of SHA-256(salt || pin). `salt` is the raw
// salt bytes the client generated; `pin` is the ASCII PIN string.
std::array<std::uint8_t, kAesKey128> genAesKey(const std::uint8_t* salt, std::size_t saltLen,
                                               const std::string& pin);

// AES-128-ECB, no padding. `data` length must be a multiple of 16. Returns
// nullopt on a bad length or an OpenSSL failure.
std::optional<Bytes> aesEcbEncrypt(const std::array<std::uint8_t, kAesKey128>& key,
                                   const Bytes& data);
std::optional<Bytes> aesEcbDecrypt(const std::array<std::uint8_t, kAesKey128>& key,
                                   const Bytes& data);

// ── Control-stream AEAD (AES-128-GCM) ────────────────────────────────────────
// Wolf's control packets use a 16-byte IV whose only non-zero byte is the low
// byte of the sequence number. This is faithfully reproduced so the wire format
// interoperates and the published vectors pass.

// Seal a plaintext control payload into a full on-the-wire ENCRYPTED packet:
//   [0x0001 LE][len LE][seq LE u32][GCM tag 16][ciphertext]
// `key` is the 16 raw bytes decoded from the launch rikey hex. Returns nullopt
// on OpenSSL failure.
std::optional<Bytes> sealControl(const std::array<std::uint8_t, kAesKey128>& key, std::uint32_t seq,
                                 const std::uint8_t* plaintext, std::size_t len);

// Open a full ENCRYPTED packet back to its plaintext, verifying the GCM tag.
// Returns nullopt on a malformed packet, a wrong type, or a tag mismatch
// (tamper). The sequence number is read from the packet, not supplied.
std::optional<Bytes> openControl(const std::array<std::uint8_t, kAesKey128>& key,
                                 const std::uint8_t* packet, std::size_t len);

// Bidirectional AES-128-GCM control cipher with independent encrypt (encCtx_)
// and decrypt (decCtx_) OpenSSL contexts so outbound sealing (serialized under
// TurnQueue's turn) and inbound opening (MoonlightRx, strictly outside the
// turn) run concurrently with zero locks and zero steady-state allocations.
class ControlCipher {
  public:
    static constexpr std::size_t kHeaderSize = 4U; // type + len
    static constexpr std::size_t kSeqSize = 4U;
    static constexpr std::size_t kTagSize = kGcmTagSize;
    static constexpr std::size_t kOverhead = kHeaderSize + kSeqSize + kTagSize;

    ControlCipher();
    ~ControlCipher();

    ControlCipher(const ControlCipher&) = delete;
    ControlCipher& operator=(const ControlCipher&) = delete;
    ControlCipher(ControlCipher&&) = delete;
    ControlCipher& operator=(ControlCipher&&) = delete;

    // Installs the 16-byte rikey and prepares both directions. Must succeed
    // before seal/open; returns false on an OpenSSL failure.
    bool setKey(const std::array<std::uint8_t, kAesKey128>& key);
    // Wipes the key material and resets both EVP contexts so subsequent
    // seal/open calls are rejected until the next setKey().
    void clearKey() noexcept;
    bool hasKey() const noexcept { return keySet_; }

    // Seals `plaintext` directly into `out` (capacity >= ptLen + kOverhead).
    // Returns total sealed packet length, or 0 on failure (no key, invalid
    // length, or OpenSSL error).
    std::size_t seal(std::uint32_t seq, const std::uint8_t* plaintext, std::size_t ptLen,
                     std::uint8_t* out) noexcept;

    // Opens a full ENCRYPTED packet into `out` (capacity `outCap`), verifying
    // the GCM tag. Returns plaintext length or std::nullopt on failure.
    std::optional<std::size_t> open(const std::uint8_t* packet, std::size_t len, std::uint8_t* out,
                                    std::size_t outCap) noexcept;

  private:
    evp_cipher_ctx_st* encCtx_ = nullptr;
    evp_cipher_ctx_st* decCtx_ = nullptr;
    bool keySet_ = false;
};

// The hot-path sealer: one OpenSSL cipher context and one output buffer, reused
// across every packet, so a per-report send does zero heap allocation and never
// rebuilds the AES key schedule. Not thread-safe: one sealer per sending thread.
// It produces the SAME bytes as sealControl (verified in the test suite).
class ControlSealer {
  public:
    explicit ControlSealer(const std::array<std::uint8_t, kAesKey128>& key);
    ~ControlSealer();

    ControlSealer(const ControlSealer&) = delete;
    ControlSealer& operator=(const ControlSealer&) = delete;
    ControlSealer(ControlSealer&&) = delete;
    ControlSealer& operator=(ControlSealer&&) = delete;

    // Seal `plaintext` under `seq` into the internal buffer. Returns a pointer to
    // the full on-the-wire ENCRYPTED packet and writes its length to `outLen`, or
    // nullptr on failure. The pointer is valid until the next seal() call.
    const std::uint8_t* seal(std::uint32_t seq, const std::uint8_t* plaintext, std::size_t len,
                             std::size_t* outLen) noexcept;

    bool ok() const noexcept { return ctx_ != nullptr; }

  private:
    void* ctx_ = nullptr; // EVP_CIPHER_CTX*, opaque to keep OpenSSL out of the header
    std::vector<std::uint8_t> buffer_;
};

// The hot-path opener: mirrors ControlSealer by reusing one OpenSSL cipher
// context and one plaintext buffer across every inbound packet, so MoonlightRx
// performs zero heap allocation and never rebuilds the AES key schedule.
// Not thread-safe: one opener per receiving thread.
class ControlOpener {
  public:
    explicit ControlOpener(const std::array<std::uint8_t, kAesKey128>& key);
    ~ControlOpener();

    ControlOpener(const ControlOpener&) = delete;
    ControlOpener& operator=(const ControlOpener&) = delete;
    ControlOpener(ControlOpener&&) = delete;
    ControlOpener& operator=(ControlOpener&&) = delete;

    // Open a full on-the-wire ENCRYPTED packet into the internal buffer,
    // verifying the GCM tag. Returns a pointer to the plaintext and writes its
    // length to `outLen`, or nullptr on malformed input or tag mismatch.
    // Valid until the next open() call.
    const std::uint8_t* open(const std::uint8_t* packet, std::size_t len,
                             std::size_t* outLen) noexcept;

    bool ok() const noexcept { return ctx_ != nullptr; }

  private:
    void* ctx_ = nullptr; // EVP_CIPHER_CTX*, opaque to keep OpenSSL out of the header
    std::vector<std::uint8_t> buffer_;
};

// Hot-path RTP video AEAD opener for SS_ENC_VIDEO (AES-128-GCM, 12-byte IV).
// Reuses one EVP_CIPHER_CTX and one pre-allocated plaintext buffer so video
// packet decryption performs zero steady-state heap allocations.
class VideoAesGcmOpener {
  public:
    VideoAesGcmOpener(const std::array<std::uint8_t, kAesKey128>& key, std::uint32_t rikeyId);
    ~VideoAesGcmOpener();

    VideoAesGcmOpener(const VideoAesGcmOpener&) = delete;
    VideoAesGcmOpener& operator=(const VideoAesGcmOpener&) = delete;

    // Decrypts `ciphertext` with 16-byte `tag` using `packetIndex` into internal
    // buffer. Returns plaintext pointer + length or nullptr on authentication failure.
    const std::uint8_t* open(std::uint32_t packetIndex, const std::uint8_t* tag,
                             const std::uint8_t* ciphertext, std::size_t len,
                             std::size_t* outLen) noexcept;

    bool ok() const noexcept { return ctx_ != nullptr; }

  private:
    void* ctx_ = nullptr;
    std::uint32_t rikeyId_ = 0U;
    std::vector<std::uint8_t> buffer_;
};

// Companion SS_ENC_VIDEO sealer for clean-room round-trip verification.
std::optional<Bytes> sealVideoPacket(const std::array<std::uint8_t, kAesKey128>& key,
                                     std::uint32_t rikeyId, std::uint32_t packetIndex,
                                     const std::uint8_t* plaintext, std::size_t len,
                                     std::array<std::uint8_t, kGcmTagSize>& tagOut);

// Hot-path RTP audio cipher opener for SS_ENC_AUDIO (AES-128-CBC, IV derived
// from rikeyId + rtpSeq in big-endian bytes 0..3). Zero steady-state allocations.
class AudioAesCbcOpener {
  public:
    AudioAesCbcOpener(const std::array<std::uint8_t, kAesKey128>& key, std::uint32_t rikeyId);
    ~AudioAesCbcOpener();

    AudioAesCbcOpener(const AudioAesCbcOpener&) = delete;
    AudioAesCbcOpener& operator=(const AudioAesCbcOpener&) = delete;

    const std::uint8_t* open(std::uint16_t rtpSeq, const std::uint8_t* ciphertext, std::size_t len,
                             std::size_t* outLen) noexcept;

    bool ok() const noexcept { return ctx_ != nullptr; }

  private:
    void* ctx_ = nullptr;
    std::uint32_t rikeyId_ = 0U;
    std::vector<std::uint8_t> buffer_;
};

// Companion SS_ENC_AUDIO sealer for clean-room round-trip verification.
std::optional<Bytes> sealAudioPacket(const std::array<std::uint8_t, kAesKey128>& key,
                                     std::uint32_t rikeyId, std::uint16_t rtpSeq,
                                     const std::uint8_t* plaintext, std::size_t len);

// ── RSA-2048 sign / verify (PKCS#1 v1.5, SHA-256) ────────────────────────────
// `privateKeyPem` / `publicKeyPem` are PEM strings. Signatures are 256 bytes.
std::optional<Bytes> rsaSign(const std::string& privateKeyPem, const std::uint8_t* msg,
                             std::size_t len);
bool rsaVerify(const std::string& publicKeyPem, const std::uint8_t* msg, std::size_t msgLen,
               const std::uint8_t* sig, std::size_t sigLen);

// Cryptographically-secure random bytes (OpenSSL RAND_bytes).
Bytes randomBytes(std::size_t n);

// ── Hex helpers matching Moonlight's on-the-wire hex encoding ────────────────
// Uppercase, no separators. hexDecode is lenient about case and returns nullopt
// on an odd length or a non-hex character.
std::string hexEncode(const std::uint8_t* data, std::size_t len);
std::string hexEncode(const Bytes& data);
std::optional<Bytes> hexDecode(const std::string& hex);

} // namespace dish::moonlight::crypto
