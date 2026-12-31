// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

TEST_CASE("clamped sums, positions and the pointer reach their readers", "[runtime][clamped]") {
    namespace game = cactus_gen::sums_and_places;
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);
    cactus_raylib_fake::set_mouse_position(Vector2{.x = 30.0F, .y = 40.0F});
    cactus_headless_test::drive_frame(registry);

    const auto& slots = cactus_gen::detail::generated_named_slots().sums_and_places;
    const auto& seen  = registry.get<game::Seen>(slots.Boiler);
    const auto& tank  = registry.get<game::Tank>(slots.Boiler);
    CHECK(seen.heat == 10.0F);
    CHECK(tank.heat == 9.0F);
    CHECK(seen.count == 10);
    CHECK(tank.count == 9);
    CHECK(registry.get<game::Tank>(slots.Rewritten).count == 5);

    const auto& places = registry.get<game::Places>(slots.Board);
    CHECK(places.flat.x == 3.0F);
    CHECK(places.length == 7.0F);
    CHECK(places.mouse.x == 30.0F);
    CHECK(places.steer == 0.0F);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
