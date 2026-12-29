// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure C++20 (zero-Qt) catalog-version to canonical mapping. Qt CatalogDto
// adaptation lives in Models/CoreAdapters.h (dish_io).

#pragma once

#include "core/catalog/BundledCatalog.h"
#include "core/catalog/CatalogTypes.h"
#include "core/model/Protocol.h"

#include <string>
#include <string_view>
#include <vector>

namespace dish::catalog {

inline constexpr int kCatalogVersionCurrent = 2;
inline constexpr int kCatalogVersionLegacyV1 = 1;

namespace detail {

inline std::vector<CatalogFeatureEntry> legacyFeatures(std::string_view slug) {
    std::vector<CatalogFeatureEntry> out;
    const auto slugs = typeFeatureSlugs(slug);
    if (!slugs) { return out; }
    for (const auto featureSlug : *slugs) {
        CatalogFeatureFact feature;
        feature.supported = true;
        if (featureSlug == kFeatureTouchpad) {
            const auto ds4 = proto::touchpadModeName(proto::kTouchpadModeDs4);
            feature.modes.emplace_back(ds4.data(), ds4.size());
        }
        out.push_back(CatalogFeatureEntry{std::string(featureSlug), std::move(feature)});
    }
    return out;
}

inline CatalogTypeFact legacyType(int id, std::string_view slug, std::string_view name,
                                  std::string_view shortName) {
    CatalogTypeFact type;
    type.id = id;
    type.slug = std::string(slug);
    type.name = std::string(name);
    type.shortName = std::string(shortName);
    type.features = legacyFeatures(slug);
    return type;
}

inline CatalogFact legacyV1(const CatalogFact& fetched) {
    CatalogFact out = fetched;
    out.catalogVersion = kCatalogVersionLegacyV1;
    out.controllerTypes = {
        legacyType(proto::kControllerTypeXbox, kSlugXbox360, "Xbox 360 Controller", "Xbox"),
        legacyType(proto::kControllerTypePlayStation, kSlugDs4, "DualShock 4", "PlayStation"),
    };
    return out;
}

} // namespace detail

inline CatalogFact normalizeCatalogFact(const CatalogFact& fetched) {
    if (fetched.catalogVersion >= kCatalogVersionCurrent) { return fetched; }
    return detail::legacyV1(fetched);
}

} // namespace dish::catalog
