// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <vector>

namespace {

namespace game = cactus_gen::main;
using Glow     = cactus_gen::sparks::Glow;
using Parent   = cactus_gen::stdlib::core::Parent;

struct World {
    static const auto& slots() {
        return cactus_gen::detail::generated_named_slots().main;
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

    [[nodiscard]] const Glow& glow(entt::entity entity) {
        return registry.get<Glow>(entity);
    }

    // Heat and color of every unnamed root that carries only Glow, sorted.
    [[nodiscard]] std::vector<std::pair<int, int>> spawned_sparks() {
        std::vector<std::pair<int, int>> found;
        for (const auto entity : registry.view<Glow>(entt::exclude<Parent, game::Bare, game::Empty>)) {
            const auto& slots = World::slots();
            if (entity == slots.BareSpark || entity == slots.EmptySpark || entity == slots.BareTorch ||
                entity == slots.Lamp) {
                continue;
            }
            found.emplace_back(registry.get<Glow>(entity).heat, registry.get<Glow>(entity).color);
        }
        std::ranges::sort(found);
        return found;
    }

    [[nodiscard]] std::vector<int> child_heats(entt::entity parent) {
        std::vector<int> heats;
        for (const auto entity : registry.view<Glow, Parent>()) {
            if (registry.get<Parent>(entity).parent == parent) {
                heats.push_back(registry.get<Glow>(entity).heat);
            }
        }
        std::ranges::sort(heats);
        return heats;
    }
};

}  // namespace

TEST_CASE("a bare entity declaration equals its empty application", "[runtime][bare-creation]") {
    World world;
    const auto& slots = World::slots();
    CHECK(world.glow(slots.BareSpark).heat == 5);
    CHECK(world.glow(slots.BareSpark).heat == world.glow(slots.EmptySpark).heat);
    CHECK(world.glow(slots.BareSpark).color == world.glow(slots.EmptySpark).color);
    CHECK(world.glow(slots.Lamp).heat == 5);
    CHECK(world.glow(slots.Lamp).color == 2);
}

TEST_CASE("a bare child equals its empty-application sibling", "[runtime][bare-creation]") {
    World world;
    CHECK(world.child_heats(World::slots().BareTorch) == std::vector<int>{5, 5});
}

TEST_CASE("a bare spawn returns its entity to the next statement", "[runtime][bare-creation]") {
    World world;
    world.frames(1);
    CHECK(world.spawned_sparks() == std::vector<std::pair<int, int>>{{5, 9}, {7, 4}});
}

TEST_CASE("a bare spawn and an empty application create their entities in the same frame",
          "[runtime][bare-creation]") {
    World world;
    CHECK(world.registry.view<game::Bare>().empty());
    CHECK(world.registry.view<game::Empty>().empty());
    world.frames(1);
    CHECK(world.registry.view<game::Bare>().size() == 1);
    CHECK(world.registry.view<game::Empty>().size() == 1);
    world.frames(1);
    CHECK(world.registry.view<game::Bare>().size() == 1);
    CHECK(world.registry.view<game::Empty>().size() == 1);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
