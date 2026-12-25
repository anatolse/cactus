// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP

#include "linearization_check.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>

TEST_CASE("free commands on parent links commute when swapped",
          "[runtime][codegen-entt][handler-execution-graph][hierarchy-order]") {
    namespace backend = cactus::runtime::entt_backend;
    CHECK(cactus::test::require_pair_swaps_match(4, cactus::test::no_setup()) == 6);
    const auto listed = [](const std::string& left, const std::string& right) {
        return std::ranges::any_of(backend::linearization_pairs(), [&](const auto& pair) {
            return (pair.first.contains(left) && pair.second.contains(right)) ||
                   (pair.first.contains(right) && pair.second.contains(left));
        });
    };
    CHECK(listed(".AttachLeaf/", ".DeleteLeaf/"));
    CHECK(listed(".DeleteLeaf/", ".SpawnFree/"));
    CHECK(listed(".DeleteOld/", ".SpawnTree/"));
    CHECK(listed(".AttachStem/", ".SpawnBesideStem/"));
    CHECK(listed(".DetachBud/", ".SpawnBesideBud/"));
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
