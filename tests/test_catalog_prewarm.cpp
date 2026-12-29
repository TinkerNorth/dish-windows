// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The once-per-Live-stretch warm rule (pure Qt-free dish_pure_core).

#include "core/reducer/CatalogPrewarm.h"

#include <catch2/catch_test_macros.hpp>

#include <set>
#include <string>

using dish::reducer::catalogPrewarmTargets;

TEST_CASE("prewarm: a link entering Live is warmed exactly once", "[catalog][prewarm]") {
    std::set<std::string> warmed;
    const auto first = catalogPrewarmTargets({{"sat-a", true}}, warmed);
    REQUIRE(first.size() == 1);
    CHECK(first[0] == "sat-a");

    CHECK(catalogPrewarmTargets({{"sat-a", true}}, warmed).empty());
    CHECK(catalogPrewarmTargets({{"sat-a", true}}, warmed).empty());
}

TEST_CASE("prewarm: a non-live link is never warmed", "[catalog][prewarm]") {
    std::set<std::string> warmed;
    CHECK(catalogPrewarmTargets({{"sat-a", false}}, warmed).empty());
    CHECK(warmed.empty());
}

TEST_CASE("prewarm: a drop re-arms so the next Live warms again", "[catalog][prewarm]") {
    std::set<std::string> warmed;
    REQUIRE(catalogPrewarmTargets({{"sat-a", true}}, warmed).size() == 1);

    CHECK(catalogPrewarmTargets({{"sat-a", false}}, warmed).empty());
    CHECK(catalogPrewarmTargets({{"sat-a", true}}, warmed).size() == 1);
}

TEST_CASE("prewarm: a link that vanishes entirely also re-arms", "[catalog][prewarm]") {
    std::set<std::string> warmed;
    REQUIRE(catalogPrewarmTargets({{"sat-a", true}}, warmed).size() == 1);
    CHECK(catalogPrewarmTargets({}, warmed).empty());
    CHECK(catalogPrewarmTargets({{"sat-a", true}}, warmed).size() == 1);
}

TEST_CASE("prewarm: links are independent", "[catalog][prewarm]") {
    std::set<std::string> warmed;
    const auto both = catalogPrewarmTargets({{"sat-a", true}, {"sat-b", true}}, warmed);
    CHECK(both.size() == 2);

    CHECK(catalogPrewarmTargets({{"sat-a", false}, {"sat-b", true}}, warmed).empty());
    const auto again = catalogPrewarmTargets({{"sat-a", true}, {"sat-b", true}}, warmed);
    REQUIRE(again.size() == 1);
    CHECK(again[0] == "sat-a");
}
