// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

namespace game = cactus_gen::projection_change_readers;

TEST_CASE("rules that run for changed entities follow a stored projection",
          "[runtime][codegen-entt][projected-traits][incremental]") {
    entt::registry registry;
    const auto& slots = cactus_gen::detail::generated_named_slots().projection_change_readers;
    cactus_headless_test::drive_one_frame(registry, 1.0F / 60.0F);

    for (int frame = 2; frame <= 9; ++frame) {
        cactus_headless_test::drive_frame(registry);
        CAPTURE(frame);
        const int moving = 1 + ((frame / 3) * 10);
        CHECK(registry.get<game::Out>(slots.Moving).total == moving + 1);
        CHECK(registry.get<game::Out>(slots.Moving).pair_total == moving + 1);
        CHECK(registry.all_of<game::Loud>(slots.Moving) == (moving > 15));
        CHECK(registry.all_of<game::PairLoud>(slots.Moving) == (moving > 15));
        CHECK(registry.get<game::Out>(slots.Still).total == 6);
        CHECK(registry.get<game::Out>(slots.Still).pair_total == 6);
        CHECK_FALSE(registry.any_of<game::Loud, game::PairLoud>(slots.Still));
    }
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
