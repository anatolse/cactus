// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

namespace game = cactus_gen::projection_patches;

TEST_CASE("projections of different fields to one entity combine", "[runtime][codegen-entt][projected-traits]") {
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, 1.0F / 60.0F);

    const auto& slots = cactus_gen::detail::generated_named_slots().projection_patches;
    CHECK(registry.get<game::Seen>(slots.Both).shift == 3);
    CHECK(registry.get<game::Seen>(slots.Both).size == 7);
}

TEST_CASE("a field no projection names reads its default", "[runtime][codegen-entt][projected-traits]") {
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, 1.0F / 60.0F);

    const auto& slots = cactus_gen::detail::generated_named_slots().projection_patches;
    CHECK(registry.get<game::Seen>(slots.OnlyShift).shift == 3);
    CHECK(registry.get<game::Seen>(slots.OnlyShift).size == 20);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
