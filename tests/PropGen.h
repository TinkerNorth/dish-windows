// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
// Zero-dependency SplitMix64 PRNG with DISH_PROP_SEED override and rolling command trace.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <sstream>
#include <string>
#include <string_view>

namespace dish::test {

inline std::uint64_t propSeed(std::uint64_t fallback = 0x5EED2027ULL) noexcept {
#ifdef _WIN32
    char* env = nullptr;
    std::size_t len = 0U;
    if (_dupenv_s(&env, &len, "DISH_PROP_SEED") == 0 && env != nullptr) {
        char* end = nullptr;
        const auto parsed = std::strtoull(env, &end, 0);
        const bool ok = end != env && end != nullptr && *end == '\0';
        std::free(env);
        if (ok) { return static_cast<std::uint64_t>(parsed); }
    }
#else
    if (const char* env = std::getenv("DISH_PROP_SEED"); env != nullptr && env[0] != '\0') {
        char* end = nullptr;
        const auto parsed = std::strtoull(env, &end, 0);
        if (end != env && end != nullptr && *end == '\0') {
            return static_cast<std::uint64_t>(parsed);
        }
    }
#endif
    return fallback;
}

class PropGen {
  public:
    explicit PropGen(std::uint64_t seed = propSeed()) noexcept : seed_(seed), state_(seed) {}
    std::uint64_t seed() const noexcept { return seed_; }
    std::uint64_t next() noexcept {
        std::uint64_t z = (state_ += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31U);
    }
    bool coin() noexcept { return (next() & 1ULL) != 0ULL; }
    std::size_t index(std::size_t bound) noexcept {
        return bound == 0U ? 0U : static_cast<std::size_t>(next() % bound);
    }
    std::uint32_t u32(std::uint32_t bound) noexcept {
        return bound == 0U ? 0U : static_cast<std::uint32_t>(next() % bound);
    }
    template <typename T> T pick(std::initializer_list<T> items) noexcept {
        return *(items.begin() + index(items.size()));
    }
    void clearHistory() noexcept { histCount_ = 0U; }
    void record(std::string_view cmd) { history_[histCount_++ % kHistoryCap] = std::string(cmd); }
    std::string trace() const {
        std::ostringstream os;
        os << "DISH_PROP_SEED=0x" << std::hex << seed_ << std::dec << " recent=[";
        const std::size_t count = histCount_ < kHistoryCap ? histCount_ : kHistoryCap;
        for (std::size_t i = 0; i < count; ++i) {
            if (i > 0U) { os << " -> "; }
            os << history_[(histCount_ - count + i) % kHistoryCap];
        }
        os << "]";
        return os.str();
    }

  private:
    static constexpr std::size_t kHistoryCap = 16U;
    std::uint64_t seed_, state_;
    std::array<std::string, kHistoryCap> history_{};
    std::size_t histCount_ = 0U;
};

} // namespace dish::test
