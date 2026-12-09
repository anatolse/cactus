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

namespace game = cactus_gen::projection_lifetime_runtime;
using cactus_gen::stdlib::core::Parent;

constexpr float kStep = 1.0F / 60.0F;
// Too short for a `fixed_tick` repetition.
constexpr float kBlink = 1.0F / 1000.0F;

auto& slots() {
    return cactus_gen::detail::generated_named_slots().projection_lifetime_runtime;
}

struct World {
    entt::registry registry;

    World() { cactus_headless_test::init_and_load(registry); }

    void frame(float dt = kStep) { cactus_headless_test::drive_frame(registry, dt); }

    void shine(entt::entity lamp, bool on) { registry.get<game::Lamp>(lamp).shining = on; }

    [[nodiscard]] const game::Seen& seen() const { return registry.get<game::Seen>(slots().Board); }

    template <typename T>
    [[nodiscard]] bool none() const {
        return registry.view<T>().empty();
    }

    [[nodiscard]] bool empty_tables() const {
        return none<game::Lit>() && none<game::Held>() && none<game::Flash>() && none<game::Depth>();
    }

    [[nodiscard]] entt::entity child_of(entt::entity parent) const {
        for (const auto [entity, link] : registry.view<const Parent>().each()) {
            if (link.parent == parent) {
                return entity;
            }
        }
        return entt::null;
    }
};

}  // namespace

TEST_CASE("projection lifetime: tables are empty at startup", "[runtime][projection-lifetime]") {
    World world;
    CHECK(world.empty_tables());
}

TEST_CASE("projection lifetime: an input handler reads the previous frame's late_tick set",
          "[runtime][projection-lifetime]") {
    World world;
    world.shine(slots().Left, true);
    world.frame();
    REQUIRE(world.registry.all_of<game::Lit>(slots().Left));
    CHECK(world.registry.get<game::Lit>(slots().Left).level == 1);

    world.frame();
    CHECK(world.seen().lit == 1);
    CHECK(world.seen().level == 1);
}

TEST_CASE("projection lifetime: the next activation replaces the set", "[runtime][projection-lifetime]") {
    World world;
    world.shine(slots().Left, true);
    world.frame();
    world.shine(slots().Left, false);
    world.shine(slots().Right, true);
    world.frame();
    CHECK_FALSE(world.registry.all_of<game::Lit>(slots().Left));
    REQUIRE(world.registry.all_of<game::Lit>(slots().Right));
    CHECK(world.registry.get<game::Lit>(slots().Right).level == 2);

    world.frame();
    CHECK(world.seen().lit == 1);
    CHECK(world.seen().level == 2);
}

TEST_CASE("projection lifetime: a phase that does not run keeps its set", "[runtime][projection-lifetime]") {
    World world;
    world.frame();
    const auto steps = world.registry.get<game::Clock>(slots().Tower).steps;
    REQUIRE(steps > 0);
    REQUIRE(world.registry.all_of<game::Held>(slots().Tower));

    world.frame(kBlink);
    REQUIRE(world.registry.get<game::Clock>(slots().Tower).steps == steps);
    REQUIRE(world.registry.all_of<game::Held>(slots().Tower));
    CHECK(world.registry.get<game::Held>(slots().Tower).stamp == steps);
}

TEST_CASE("projection lifetime: a tick with no event produces an empty table", "[runtime][projection-lifetime]") {
    World world;
    world.registry.patch<game::Trigger>(slots().Gun, [&](auto& written) { written.armed = true; });
    world.frame();
    REQUIRE(world.registry.all_of<game::Flash>(slots().Gun));
    CHECK(world.registry.get<game::Flash>(slots().Gun).strength == 2.0F);

    world.registry.patch<game::Trigger>(slots().Gun, [&](auto& written) { written.armed = false; });
    world.frame();
    CHECK(world.none<game::Flash>());
}

TEST_CASE("projection lifetime: a child reads its parent's new entry", "[runtime][projection-lifetime]") {
    World world;
    world.frame();
    const auto middle = world.child_of(slots().Base);
    const auto top    = world.child_of(middle);
    REQUIRE(world.registry.valid(top));
    for (const auto node : {slots().Base, middle, top}) {
        REQUIRE(world.registry.all_of<game::Depth>(node));
    }
    CHECK(world.registry.get<game::Depth>(slots().Base).value == 0);
    CHECK(world.registry.get<game::Depth>(middle).value == 1);
    CHECK(world.registry.get<game::Depth>(top).value == 2);
}

TEST_CASE("projection lifetime: destruction removes the entry and a new identity inherits none",
          "[runtime][projection-lifetime]") {
    World world;
    world.shine(slots().Left, true);
    world.frame();
    const auto old = slots().Left;
    REQUIRE(world.registry.all_of<game::Lit>(old));
    world.registry.destroy(old);
    const auto fresh = world.registry.create();
    CHECK(world.none<game::Lit>());
    CHECK_FALSE(world.registry.all_of<game::Lit>(fresh));
}

TEST_CASE("projection lifetime: the world digest observes projected values", "[runtime][projection-lifetime]") {
    World world;
    world.shine(slots().Left, true);
    world.frame();
    const auto before = cactus::runtime::entt_backend::generated_world_digest(world.registry);
    world.registry.patch<game::Lit>(slots().Left, [&](auto& written) { written.level = 7; });
    CHECK(cactus::runtime::entt_backend::generated_world_digest(world.registry) != before);
}

TEST_CASE("projection lifetime: a successful restore starts with empty tables", "[runtime][projection-lifetime]") {
    World world;
    world.shine(slots().Left, true);
    world.registry.patch<game::Trigger>(slots().Gun, [&](auto& written) { written.armed = true; });
    world.frame();
    REQUIRE_FALSE(world.empty_tables());

    const auto snapshot = cactus::runtime::entt_backend::generated_capture_world_snapshot(world.registry);
    world.frame();
    REQUIRE_FALSE(world.empty_tables());
    const auto outcome = cactus::runtime::entt_backend::generated_restore_world(world.registry, snapshot);
    REQUIRE(outcome.ok);
    CHECK(world.empty_tables());
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
