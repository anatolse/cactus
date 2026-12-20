// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

namespace game = cactus_gen::keep_order_runtime;

TEST_CASE("keep order: one run's lifecycle changes follow the recipients' creation order", "[runtime][rule-keep]") {
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);
    const auto& slots = cactus_gen::detail::generated_named_slots().keep_order_runtime;
    const auto seq    = [&] { return registry.get<game::Log>(slots.Journal).seq; };

    cactus_headless_test::drive_frame(registry);
    REQUIRE(registry.all_of<game::LowHealth>(slots.Old));
    REQUIRE(seq() == 1);

    registry.patch<game::Health>(slots.Old, [](game::Health& health) { health.current = 100.0F; });
    registry.patch<game::Health>(slots.New, [](game::Health& health) { health.current = 10.0F; });
    cactus_headless_test::drive_frame(registry);

    CHECK_FALSE(registry.all_of<game::LowHealth>(slots.Old));
    CHECK(registry.all_of<game::LowHealth>(slots.New));
    // Old was created first, so its `removed` (2) is delivered before New's `added` (1).
    CHECK(seq() == 121);
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
