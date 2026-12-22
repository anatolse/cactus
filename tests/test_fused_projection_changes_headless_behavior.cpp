// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

namespace game = cactus_gen::fused_projection_changes;

TEST_CASE("a reader of a computed copy follows its source", "[runtime][codegen-entt][projection-fusion]") {
    entt::registry registry;
    const auto& slots = cactus_gen::detail::generated_named_slots().fused_projection_changes;

    cactus_headless_test::drive_one_frame(registry, 1.0F / 60.0F);
    CHECK(registry.get<game::Out>(slots.Moving).total == 2);
    CHECK_FALSE(registry.all_of<game::Copy>(slots.Moving));

    for (int frame = 2; frame <= 9; ++frame) {
        cactus_headless_test::drive_frame(registry);
        CAPTURE(frame);
        CHECK(registry.get<game::Out>(slots.Moving).total == 2 + ((frame / 3) * 10));
        CHECK(registry.get<game::Out>(slots.Still).total == 6);
    }
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
