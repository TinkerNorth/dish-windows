// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/update/UpdateVersion.h"

#include <limits>

namespace dish::update {

namespace {

// One dotted component: nonempty, ASCII digits only, fits a non-negative int.
std::optional<int> parseComponent(std::string_view part) noexcept {
    if (part.empty()) { return std::nullopt; }
    int value = 0;
    constexpr int kMaxDiv10 = std::numeric_limits<int>::max() / 10;
    constexpr int kMaxMod10 = std::numeric_limits<int>::max() % 10;
    for (const char ch : part) {
        if (ch < '0' || ch > '9') { return std::nullopt; }
        const int digit = ch - '0';
        if (value > kMaxDiv10 || (value == kMaxDiv10 && digit > kMaxMod10)) { return std::nullopt; }
        value = value * 10 + digit;
    }
    return value;
}

} // namespace

std::optional<UpdateVersion> UpdateVersion::parse(std::string_view text) noexcept {
    const std::size_t firstDot = text.find('.');
    if (firstDot == std::string_view::npos) { return std::nullopt; }
    const std::size_t secondDot = text.find('.', firstDot + 1);
    if (secondDot == std::string_view::npos) { return std::nullopt; }
    if (text.find('.', secondDot + 1) != std::string_view::npos) { return std::nullopt; }

    const auto major = parseComponent(text.substr(0, firstDot));
    const auto minor = parseComponent(text.substr(firstDot + 1, secondDot - firstDot - 1));
    const auto patch = parseComponent(text.substr(secondDot + 1));
    if (!major || !minor || !patch) { return std::nullopt; }
    return UpdateVersion{*major, *minor, *patch};
}

bool isValidVersion(std::string_view text) noexcept {
    return UpdateVersion::parse(text).has_value();
}

std::optional<int> compareVersions(std::string_view a, std::string_view b) noexcept {
    const auto va = UpdateVersion::parse(a);
    const auto vb = UpdateVersion::parse(b);
    if (!va || !vb) { return std::nullopt; }
    if (*va < *vb) { return -1; }
    if (*vb < *va) { return 1; }
    return 0;
}

bool isStrictlyNewer(std::string_view candidate, std::string_view baseline) noexcept {
    const auto cmp = compareVersions(candidate, baseline);
    return cmp.has_value() && *cmp > 0;
}

} // namespace dish::update
