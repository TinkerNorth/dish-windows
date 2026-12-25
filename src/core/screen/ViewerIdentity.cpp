// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/screen/ViewerIdentity.h"

#include <sodium.h>

#include <array>

namespace dish::screen {

namespace {

std::string toLowerHex(const std::uint8_t* bytes, std::size_t len) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.resize(len * 2U);
    for (std::size_t i = 0; i < len; ++i) {
        const auto value = static_cast<unsigned int>(bytes[i]);
        out[i * 2U] = kHex[(value >> 4U) & 0x0FU];
        out[(i * 2U) + 1U] = kHex[value & 0x0FU];
    }
    return out;
}

} // namespace

ViewerIdentity::ViewerIdentity() noexcept {
    initMediaCrypto();
    randombytes_buf(salt_.data(), salt_.size());
    tag_ = viewerTagOf(salt_);
}

ViewerIdentity::ViewerIdentity(
    const std::array<std::uint8_t, kMediaSaltBytes>& fixedSalt) noexcept {
    initMediaCrypto();
    salt_.copyFrom(fixedSalt.data());
    tag_ = viewerTagOf(salt_);
}

std::string ViewerIdentity::saltHex() const { return toLowerHex(salt_.data(), salt_.size()); }

std::string ViewerIdentity::tagHex() const { return toLowerHex(tag_.data(), tag_.size()); }

bool ViewerIdentity::deriveOnce(std::uint32_t streamId,
                                const std::uint8_t pairingKey[kMediaKeyBytes],
                                const StreamSalt& streamSalt, const ViewerTag& offeredTag,
                                StreamKeys& out) noexcept {
    if (streamId == 0U || pairingKey == nullptr) { return false; }
    if (sodium_memcmp(tag_.data(), offeredTag.data(), tag_.size()) != 0) { return false; }
    if (opened_.find(streamId) != opened_.end()) { return false; }
    try {
        opened_.insert(streamId);
    } catch (...) { return false; }
    deriveMediaKeys(pairingKey, streamSalt, salt_, streamId, out);
    return true;
}

bool ViewerIdentity::hasOpened(std::uint32_t streamId) const noexcept {
    return opened_.find(streamId) != opened_.end();
}

} // namespace dish::screen
