// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

#include <set>
#include <string>

namespace game = cactus_gen::route_churn;

TEST_CASE("route churn: routes, reach and rooms follow the changing links", "[runtime][relations][churn]") {
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);
    const auto& log   = [&]() -> const game::Log& {
        return registry.get<game::Log>(cactus_gen::detail::generated_named_slots().route_churn.Journal);
    };
    const auto rooms  = [&] {
        std::string text;
        for (const auto [tile, data] : registry.view<game::Tile>().each()) {
            text += std::to_string(data.root) + " ";
        }
        return text;
    };
    std::set<int> reach;
    const auto repairs = [&] { return cactus::runtime::entt_backend::derived_relation<game::Route>(registry).repairs(); };
    const auto first   = repairs();
    std::set<std::string> room_shapes;
    for (int frame = 0; frame < 120; ++frame) {
        cactus_headless_test::drive_frame(registry);
        reach.insert(log().reach);
        room_shapes.insert(rooms());
    }
    CHECK(reach.size() > 10);
    CHECK(room_shapes.size() > 10);
    CHECK(log().steps > 0);
    CHECK(repairs() > first);
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
