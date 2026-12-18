// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP

#include "fake_raylib/drawing_rule_draws.hpp"
#include "linearization_check.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <string_view>

TEST_CASE("an order through a left-out renderer holds in every linear extension",
          "[runtime][codegen-entt][drawing-rules][handler-execution-graph]") {
    namespace backend = cactus::runtime::entt_backend;
    cactus::test::require_linearizations_match(4, cactus::test::no_setup());
    cactus::test::require_pair_swaps_match(4, cactus::test::no_setup());
    const auto unordered_with_count = [](std::string_view handler) {
        const std::string count = "linearization_pruned_renderer.Count/on std.core.render";
        const auto listed       = [&](const std::string& a, const std::string& b) {
            return std::ranges::contains(backend::linearization_pairs(),
                                         backend::LinearizationPair{.first = a, .second = b});
        };
        const std::string other = std::string(handler) + "/on std.core.render";
        return listed(other, count) || listed(count, other);
    };
    CHECK_FALSE(unordered_with_count("std.render.picture.ComposePose"));
    CHECK_FALSE(unordered_with_count("std.render.picture.ComposeColor"));
    CHECK_FALSE(unordered_with_count("std.render.shapes.DrawShapes"));
    CHECK(cactus_headless_test::drawing_rule_rows("DrawLines") == -1);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
