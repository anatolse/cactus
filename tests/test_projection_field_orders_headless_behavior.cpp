// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

namespace game = cactus_gen::projection_field_orders;

TEST_CASE("projectors of different fields combine with no order", "[runtime][codegen-entt][projected-traits]") {
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, 1.0F / 60.0F);

    const auto& slots = cactus_gen::detail::generated_named_slots().projection_field_orders;
    const auto& a     = registry.get<game::Seen>(slots.A);
    CHECK(a.glow == 2);
    CHECK(a.size == 20);
    CHECK(a.tone == 5);
    const auto& b = registry.get<game::Seen>(slots.B);
    CHECK(b.glow == 3);
    CHECK(b.size == 30);
    CHECK(b.tone == 5);
}

TEST_CASE("an ordered projector's value stays", "[runtime][codegen-entt][projected-traits]") {
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, 1.0F / 60.0F);
    CHECK(registry.get<game::Seen>(cactus_gen::detail::generated_named_slots().projection_field_orders.A).rank == 200);
}

TEST_CASE("a reader follows a projector that excludes the trait", "[runtime][codegen-entt][projected-traits]") {
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, 1.0F / 60.0F);
    const auto& slots = cactus_gen::detail::generated_named_slots().projection_field_orders;
    CHECK(registry.get<game::Seen>(slots.A).level == 2);
    CHECK(registry.get<game::Seen>(slots.B).level == 3);
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
