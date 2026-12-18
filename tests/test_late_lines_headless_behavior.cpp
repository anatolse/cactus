// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP

#include "fake_raylib/drawing_rule_draws.hpp"
#include "fake_raylib/fake_raylib.hpp"
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

// examples/stdlib-fixtures/late_lines.cactus: the only line is spawned on tick 3, hidden, and shown on tick 5.
TEST_CASE("late lines headless: a line spawned hidden after startup draws once shown",
          "[example-behavior][drawing-rules][shapes]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);
    for (int tick = 1; tick <= 6; ++tick) {
        cactus_headless_test::drive_frame(registry);
        INFO("tick " << tick);
        CHECK(cactus_headless_test::drawing_rule_rows("DrawLines") == (tick >= 5 ? 1 : 0));
    }
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
