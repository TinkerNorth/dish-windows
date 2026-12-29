// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure C++20 (zero-Qt) catalog value types consumed by dish_pure_core reducers
// and translators. Adapted from/to Qt models::CatalogDto at the dish_io edge
// (Models/CoreAdapters.h).

#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace dish::catalog {

struct CatalogFeatureFact {
    bool supported = false;
    std::vector<std::string> modes;
    bool operator==(const CatalogFeatureFact&) const = default;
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
    std::map<std::string, CatalogFeatureFact> features;
    std::optional<CatalogEmulatesFact> emulates;
    bool operator==(const CatalogTypeFact&) const = default;
};

struct CatalogHostFeatureFact {
    bool supported = false;
    bool operator==(const CatalogHostFeatureFact&) const = default;
};

struct CatalogFact {
    int catalogVersion = 0;
    std::vector<CatalogTypeFact> controllerTypes;
    std::map<std::string, CatalogHostFeatureFact> hostFeatures;
    bool operator==(const CatalogFact&) const = default;
};

} // namespace dish::catalog
