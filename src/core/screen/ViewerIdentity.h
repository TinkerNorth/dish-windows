// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Per-viewer random salt (in memory only) and at-most-once stream key derivation
// (satellite/docs/contract.md §Keys).

#pragma once

#include "core/screen/MediaCrypto.h"

#include <array>
#include <cstdint>
#include <string>
#include <unordered_set>

namespace dish::screen {

class ViewerIdentity {
  public:
    ViewerIdentity();
    explicit ViewerIdentity(const std::array<std::uint8_t, kMediaSaltBytes>& fixedSalt);

    ViewerIdentity(const ViewerIdentity&) = delete;
    ViewerIdentity& operator=(const ViewerIdentity&) = delete;

    const ViewerSalt& salt() const noexcept { return salt_; }
    const ViewerTag& tag() const noexcept { return tag_; }

    // Lowercase hex encodings for REST viewer.salt (32 hex) and tag comparison (16 hex).
    std::string saltHex() const;
    std::string tagHex() const;

    // Derives media keys for `streamId` ONLY when `offeredTag == tag_` and this
    // viewer has never opened `streamId` before.
    bool deriveOnce(std::uint32_t streamId,
                    const std::array<std::uint8_t, kMediaKeyBytes>& pairingKey,
                    const StreamSalt& streamSalt, const ViewerTag& offeredTag,
                    StreamKeys& out) noexcept;

    bool hasOpened(std::uint32_t streamId) const noexcept;

  private:
    ViewerSalt salt_;
    ViewerTag tag_{};
    std::unordered_set<std::uint32_t> opened_;
};

} // namespace dish::screen
