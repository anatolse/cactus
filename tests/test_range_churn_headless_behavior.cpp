// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

namespace game = cactus_gen::range_churn;

TEST_CASE("range churn: some places fail their range and the rest are joined", "[runtime][range][churn]") {
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);
    for (int frame = 0; frame < 120; ++frame) {
        cactus_headless_test::drive_frame(registry);
    }
    const auto& log = registry.get<game::Log>(cactus_gen::detail::generated_named_slots().range_churn.Journal);
    CHECK(log.rows == 72);  // three of five heights fit the small board
    int met = 0;
    for (const auto [piece, data] : registry.view<game::Piece>().each()) {
        met += data.met;
    }
    CHECK(met > 100);
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
