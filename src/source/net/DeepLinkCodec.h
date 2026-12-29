// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Allowlist codec for dish:// deep links (N-12), backed by QUrl::StrictMode
// and QUrlQuery. Enforces the cross-fleet 512-byte cap, rejects authority
// userinfo ('@') and ports (':'), and forbids control chars before and after
// percent-decoding.

#pragma once

#include "core/net/DishDeepLink.h"

#include <optional>
#include <string>
#include <string_view>

namespace dish::net {

std::optional<DishDeepLink> parseDishDeepLink(std::string_view raw);
std::string formatDishDeepLink(const DishDeepLink& link);

} // namespace dish::net
