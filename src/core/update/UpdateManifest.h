// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure C++20 (zero-Qt) release manifest model & validation rules. Qt JSON
// parsing lives in src/update/UpdateManifestJson.{h,cpp} (dish_io).

#pragma once

#include "core/update/UpdateVersion.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace dish::update {

inline constexpr const char* kLatestManifestUrl =
    "https://github.com/TinkerNorth/dish-windows/releases/latest/download/latest.json";
inline constexpr const char* kAssetUrlPrefix =
    "https://github.com/TinkerNorth/dish-windows/releases/download/";
inline constexpr const char* kSetupAssetName = "dish-setup.exe";

inline constexpr std::int64_t kManifestMaxBytes = static_cast<std::int64_t>(64) * 1024;
inline constexpr std::int64_t kAssetMaxBytes = static_cast<std::int64_t>(500) * 1024 * 1024;

enum class ManifestError : std::uint8_t {
    Oversize,          // body > 64 KiB before parsing
    BadJson,           // unparseable, or the root is not an object (portal HTML)
    UnsupportedSchema, // schema != 1 (greater = newer client required)
    WrongProduct,      // product != "dish-windows"
    WrongChannel,      // channel != "stable"
    BadVersion,        // version not strict M.m.p
    BadMinimum,        // minimumSupportedVersion malformed or > version
    MissingSetupAsset, // no assets["dish-setup.exe"] object
    BadAssetUrl,       // http://, lookalike host, or wrong path prefix
    BadSha,            // not 64 lowercase hex
    BadSize,           // outside (0, 500 MB)
};

struct UpdateAsset {
    std::string url;
    std::string sha256; // 64 lowercase hex
    std::int64_t size = 0;

    bool operator==(const UpdateAsset& o) const {
        return url == o.url && sha256 == o.sha256 && size == o.size;
    }
    bool operator!=(const UpdateAsset& o) const { return !(*this == o); }
};

struct UpdateManifest {
    int schema = 1;
    std::string product;
    std::string version;
    std::string channel;
    std::string publishedAt; // display only, NEVER ordering
    std::string minimumSupportedVersion;
    std::string releaseNotesUrl; // "" when absent or dropped (non-https / non-github.com)
    UpdateAsset setupAsset;      // the dish-setup.exe entry (required)

    bool operator==(const UpdateManifest& o) const {
        return schema == o.schema && product == o.product && version == o.version &&
               channel == o.channel && publishedAt == o.publishedAt &&
               minimumSupportedVersion == o.minimumSupportedVersion &&
               releaseNotesUrl == o.releaseNotesUrl && setupAsset == o.setupAsset;
    }
    bool operator!=(const UpdateManifest& o) const { return !(*this == o); }
};

bool isLowercaseHex64(std::string_view s) noexcept;

// Pure semantic validation of already-extracted manifest fields.
std::optional<ManifestError> validateUpdateManifest(const UpdateManifest& m,
                                                    bool hasSetupAsset) noexcept;

} // namespace dish::update
