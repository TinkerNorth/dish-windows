// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure C++20 (zero-Qt) catalog value types consumed by dish_pure_core reducers
// and translators. Adapted from/to Qt models::CatalogDto at the dish_io edge
// (Models/CoreAdapters.h).

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dish::catalog {

struct CatalogFeatureFact {
    bool supported = false;
    std::vector<std::string> modes;
    bool operator==(const CatalogFeatureFact&) const = default;
};

struct CatalogFeatureEntry {
    std::string key;
    CatalogFeatureFact value;
    bool operator==(const CatalogFeatureEntry&) const = default;
};

struct CatalogEmulatesFact {
    std::string sdlType;
    std::vector<std::string> usb;
    bool operator==(const CatalogEmulatesFact&) const = default;
};

struct CatalogTypeFact {
    int id = 0;
    std::string slug;
    std::string name;
    std::string shortName;
    std::vector<CatalogFeatureEntry> features;
    std::optional<CatalogEmulatesFact> emulates;
    bool operator==(const CatalogTypeFact&) const = default;

    const CatalogFeatureFact* findFeature(std::string_view key) const noexcept {
        for (const auto& entry : features) {
            if (entry.key == key) { return &entry.value; }
        }
        return nullptr;
    }
};

struct CatalogHostFeatureFact {
    bool supported = false;
    bool operator==(const CatalogHostFeatureFact&) const = default;
};

struct CatalogHostFeatureEntry {
    std::string key;
    CatalogHostFeatureFact value;
    bool operator==(const CatalogHostFeatureEntry&) const = default;
};

struct CatalogFact {
    int catalogVersion = 0;
    std::vector<CatalogTypeFact> controllerTypes;
    std::vector<CatalogHostFeatureEntry> hostFeatures;
    bool operator==(const CatalogFact&) const = default;

    const CatalogHostFeatureFact* findHostFeature(std::string_view key) const noexcept {
        for (const auto& entry : hostFeatures) {
            if (entry.key == key) { return &entry.value; }
        }
        return nullptr;
    }
};

} // namespace dish::catalog
