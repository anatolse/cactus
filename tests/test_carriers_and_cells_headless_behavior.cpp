// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

namespace {

namespace game = cactus_gen::carriers_and_cells;

struct World {
    static const auto& slots() {
        return cactus_gen::detail::generated_named_slots().carriers_and_cells;
    }

    entt::registry registry;

    World() {
        cactus::runtime::entt_backend::clear_runtime_faults();
        cactus_headless_test::init_and_load(registry);
    }

    void frames(int count) {
        for (int frame = 0; frame < count; ++frame) {
            cactus_headless_test::drive_frame(registry);
        }
    }

    [[nodiscard]] int count(entt::entity carrier, game::Item item) {
        const auto& table = registry.get<game::Stock>(carrier);
        return table.count.get(table.cactus_shape().at(static_cast<int>(item)));
    }
    [[nodiscard]] const game::Visits& visits(entt::entity carrier) {
        return registry.get<game::Visits>(carrier);
    }
};

}  // namespace

TEST_CASE("a selected dimensioned trait visits each carrier once, with or without an alias",
          "[runtime][carriers-and-cells]") {
    World world;
    world.frames(2);
    for (const auto carrier : {World::slots().Left, World::slots().Right}) {
        CHECK(world.visits(carrier).carriers == 2);
        CHECK(world.visits(carrier).named == 2);
    }
}

TEST_CASE("a cell binding visits every cell of every carrier", "[runtime][carriers-and-cells]") {
    World world;
    world.frames(2);
    for (const auto carrier : {World::slots().Left, World::slots().Right}) {
        CHECK(world.visits(carrier).cells == 2 * 3);
    }
}

TEST_CASE("indexing the selected trait or its alias writes the carrier's own cells", "[runtime][carriers-and-cells]") {
    World world;
    world.frames(2);
    for (const auto carrier : {World::slots().Left, World::slots().Right}) {
        CHECK(world.count(carrier, game::Item::Key) == 2);
        CHECK(world.count(carrier, game::Item::Gem) == 2 + 3);
        CHECK(world.count(carrier, game::Item::Rope) == 0);
    }
}

TEST_CASE("a targeted event runs a carrier rule once and a cell rule once per cell of the recipient",
          "[runtime][carriers-and-cells]") {
    World world;
    world.frames(1);
    CHECK(world.visits(World::slots().Left).rings == 1);
    CHECK(world.visits(World::slots().Left).cell_rings == 3);
    CHECK(world.visits(World::slots().Right).rings == 0);
    CHECK(world.visits(World::slots().Right).cell_rings == 0);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
