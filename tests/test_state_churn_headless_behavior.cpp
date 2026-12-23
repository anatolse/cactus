// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

#include <map>

namespace game = cactus_gen::state_churn;

TEST_CASE("state churn: the seeded driver keeps moving units between variants", "[runtime][state][churn]") {
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);
    int moves = 0;
    std::map<int, int> last;
    for (int frame = 0; frame < 120; ++frame) {
        cactus_headless_test::drive_frame(registry);
        for (const auto [unit, data] : registry.view<game::Unit>().each()) {
            const int now = registry.all_of<game::Badge>(unit) ? registry.get<game::Badge>(unit).b : 0;
            moves += last.contains(data.id) && now < last.at(data.id) ? 1 : 0;
            last[data.id] = now;
        }
    }
    const auto& log = registry.get<game::Log>(cactus_gen::detail::generated_named_slots().state_churn.Journal);
    CHECK(log.entered > 100);
    CHECK(log.left > 20);
    CHECK(moves > 20);  // `add Badge: a` gives `b` its default again
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
