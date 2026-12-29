// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Qt JSON/URL parser for latest.json (schema 1), delegating all semantic
// validation to pure dish_pure_core (core/update/UpdateManifest).

#pragma once

#include "core/update/UpdateManifest.h"

#include <QByteArray>

#include <variant>

namespace dish::update {

// Parses latest.json bytes and validates via validateUpdateManifest().
std::variant<UpdateManifest, ManifestError> parseUpdateManifestJson(const QByteArray& body);

} // namespace dish::update
