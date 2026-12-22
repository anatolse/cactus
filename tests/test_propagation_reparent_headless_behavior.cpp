// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

using FlatWorld = cactus_gen::stdlib::transform::flat::WorldTransform;

TEST_CASE("an item given to a younger parent follows it in the same frame", "[runtime][codegen-entt][hierarchy]") {
    entt::registry registry;
    cactus_headless_test::drive_frames(registry, 1.0F / 60.0F, 9);
    const auto& slots = cactus_gen::detail::generated_named_slots().propagation_reparent;
    CHECK(registry.get<FlatWorld>(slots.Item).position.x == 0.1F);

    cactus_headless_test::drive_frame(registry, 1.0F / 60.0F);
    const auto& parent = registry.get<FlatWorld>(slots.Younger);
    CHECK(registry.get<FlatWorld>(slots.Item).position.x == parent.position.x + 0.1F);
    CHECK(registry.get<FlatWorld>(slots.Item).scale.y == parent.scale.y * 3.0F);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
