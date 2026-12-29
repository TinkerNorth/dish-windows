// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/update/UpdateManifest.h"

namespace dish::update {

bool isLowercaseHex64(std::string_view s) noexcept {
    if (s.size() != 64U) { return false; }
    for (const char ch : s) {
        const bool digit = ch >= '0' && ch <= '9';
        const bool lowerHex = ch >= 'a' && ch <= 'f';
        if (!digit && !lowerHex) { return false; }
    }
    return true;
}

std::optional<ManifestError> validateUpdateManifest(const UpdateManifest& m,
                                                    bool hasSetupAsset) noexcept {
    if (m.schema != 1) { return ManifestError::UnsupportedSchema; }
    if (m.product != "dish-windows") { return ManifestError::WrongProduct; }
    if (m.channel != "stable") { return ManifestError::WrongChannel; }
    if (!isValidVersion(m.version)) { return ManifestError::BadVersion; }
    if (!isValidVersion(m.minimumSupportedVersion) ||
        isStrictlyNewer(m.minimumSupportedVersion, m.version)) {
        return ManifestError::BadMinimum;
    }
    if (!hasSetupAsset) { return ManifestError::MissingSetupAsset; }
    const std::string_view prefix(kAssetUrlPrefix);
    if (m.setupAsset.url.size() < prefix.size() ||
        m.setupAsset.url.compare(0, prefix.size(), prefix) != 0) {
        return ManifestError::BadAssetUrl;
    }
    if (!isLowercaseHex64(m.setupAsset.sha256)) { return ManifestError::BadSha; }
    if (m.setupAsset.size <= 0 || m.setupAsset.size >= kAssetMaxBytes) {
        return ManifestError::BadSize;
    }
    return std::nullopt;
}

} // namespace dish::update
