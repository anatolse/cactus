// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP

#include "linearization_check.hpp"

#include <catch2/catch_test_macros.hpp>

TEST_CASE("an editor spawn and a destroy of the new entity's parent commute",
          "[runtime][codegen-entt][handler-execution-graph][hierarchy-order]") {
    namespace backend = cactus::runtime::entt_backend;
    backend::clear_linearization_pairs();
    (void)cactus::test::linearization_digests(std::nullopt, 1, cactus::test::no_setup());
    const backend::LinearizationPair pair{.first  = "linearization_editor_spawn_runtime.Place/on std.core.tick",
                                          .second = "linearization_editor_spawn_runtime.DeleteRoot/on std.core.tick"};
    const auto listed = [](const backend::LinearizationPair& wanted) {
        return std::ranges::contains(backend::linearization_pairs(), wanted);
    };
    REQUIRE((listed(pair) || listed({.first = pair.second, .second = pair.first})));
    std::size_t children = 0;
    const auto count     = [&](entt::registry& registry) {
        registry.on_construct<cactus_gen::stdlib::core::Parent>().connect<+[](std::size_t& n) { ++n; }>(children);
    };
    CHECK(cactus::test::pair_swap_digests(pair, false, 3, count) ==
          cactus::test::pair_swap_digests(pair, true, 3, count));
    CHECK(children > 0);
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
