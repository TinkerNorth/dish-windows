// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// RAII fixed-size secret buffer wiped with sodium_memzero on destruction or move.

#pragma once

#include <sodium.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace dish::screen {

template <std::size_t N> class Secret {
  public:
    Secret() noexcept = default;
    ~Secret() noexcept { wipe(); }

    Secret(const Secret&) = delete;
    Secret& operator=(const Secret&) = delete;

    Secret(Secret&& other) noexcept : bytes_(other.bytes_) { other.wipe(); }
    Secret& operator=(Secret&& other) noexcept {
        if (this != &other) {
            wipe();
            bytes_ = other.bytes_;
            other.wipe();
        }
        return *this;
    }

    static constexpr std::size_t size() noexcept { return N; }

    std::uint8_t* data() noexcept { return bytes_.data(); }
    const std::uint8_t* data() const noexcept { return bytes_.data(); }
    std::array<std::uint8_t, N>& array() noexcept { return bytes_; }
    const std::array<std::uint8_t, N>& array() const noexcept { return bytes_; }

    void copyFrom(const std::uint8_t* src) noexcept {
        if (src != nullptr) { std::memcpy(bytes_.data(), src, N); }
    }

    void wipe() noexcept { sodium_memzero(bytes_.data(), bytes_.size()); }

  private:
    std::array<std::uint8_t, N> bytes_{};
};

} // namespace dish::screen
