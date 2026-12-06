// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

#include <utility>

namespace {

using Match   = cactus_gen::named_entity_access::Match;
using Stats   = cactus_gen::named_entity_access::Stats;
using Control = cactus_gen::named_entity_access::Control;
using Probe   = cactus_gen::named_entity_access::Probe;
using Enemy   = cactus_gen::named_entity_access::Enemy;
using Label   = cactus_gen::named_entity_access::Label;
using Health  = cactus_gen::named_entity_access::Health;
using Rival   = cactus_gen::named_entity_access::Rival;
using Link    = cactus_gen::named_entity_access::Link;
using Tag     = cactus_gen::named_entity_access::Tag;

using cactus_headless_test::drive_frame;

template <typename Trait>
entt::entity only_entity(entt::registry& registry) {
    auto view = registry.view<Trait>();
    REQUIRE(view.size() == 1);
    return *view.begin();
}

entt::entity tagged(entt::registry& registry, int id) {
    for (const auto entity : registry.view<Tag>()) {
        if (registry.get<Tag>(entity).id == id) {
            return entity;
        }
    }
    FAIL("no entity tagged " << id);
    return entt::null;
}

struct World {
    entt::registry registry;
    entt::entity game;
    entt::entity switch_entity;

    World() {
        cactus_headless_test::init_and_load(registry);
        game          = only_entity<Match>(registry);
        switch_entity = only_entity<Control>(registry);
    }

    Match& match() { return registry.get<Match>(game); }
    Control& control() { return registry.get<Control>(switch_entity); }
    Probe& probe() { return registry.get<Probe>(switch_entity); }

    // Host writes go through `patch`, so the rules that read them see the change.
    template <typename Change>
    void change_match(Change&& change) {
        registry.patch<Match>(game, std::forward<Change>(change));
    }

    template <typename Change>
    void change_control(Change&& change) {
        registry.patch<Control>(switch_entity, std::forward<Change>(change));
    }

    [[nodiscard]] int total_steps() {
        int total = 0;
        for (const auto entity : registry.view<Enemy>()) {
            total += registry.get<Enemy>(entity).steps;
        }
        return total;
    }
};

}  // namespace

// ── Names as values ─────────────────────────────────────────────────────────

TEST_CASE("a name is a set target", "[runtime][named-entity]") {
    World world;
    const auto hud = only_entity<Label>(world.registry);
    REQUIRE(world.registry.get<Label>(hud).visible);

    world.change_control([](Control& value) { value.hide_hud = true; });
    drive_frame(world.registry);
    CHECK_FALSE(world.registry.get<Label>(hud).visible);
}

TEST_CASE("a name is an emit target and compares equal to its binding", "[runtime][named-entity]") {
    World world;
    const auto boss    = tagged(world.registry, 1);
    const auto nemesis = tagged(world.registry, 2);

    world.change_control([](Control& value) { value.hit_boss = true; });
    drive_frame(world.registry);

    const auto& boss_health = world.registry.get<Health>(boss);
    CHECK(boss_health.value == 9);
    CHECK(boss_health.was_boss);
    CHECK(boss_health.from_switch);
    CHECK(boss_health.marked);
    CHECK(world.registry.get<Health>(nemesis).value == 10);
}

TEST_CASE("a stale name as a value is a no-op target", "[runtime][named-entity]") {
    World world;
    const auto nemesis = tagged(world.registry, 2);

    world.change_control([](Control& value) { value.destroy_boss = true; });
    drive_frame(world.registry);
    REQUIRE(world.registry.view<Health>().size() == 1);

    world.change_control([](Control& value) { value.hit_boss = true; });
    drive_frame(world.registry);
    CHECK(world.control().hit_attempts == 1);
    CHECK(world.registry.get<Health>(nemesis).value == 10);
    CHECK_FALSE(world.registry.get<Health>(nemesis).marked);
}

TEST_CASE("names are archetype override values, including forward and mutual references",
          "[runtime][named-entity]") {
    World world;
    const auto boss    = tagged(world.registry, 1);
    const auto nemesis = tagged(world.registry, 2);
    const auto link_a  = tagged(world.registry, 3);
    const auto link_b  = tagged(world.registry, 4);

    CHECK(world.registry.get<Rival>(nemesis).rival == boss);
    CHECK(world.registry.get<Rival>(boss).rival == nemesis);
    CHECK(world.registry.get<Link>(link_a).other == link_b);
    CHECK(world.registry.get<Link>(link_b).other == link_a);
}

// ── Named field access ──────────────────────────────────────────────────────

TEST_CASE("a named read yields the field's current value", "[runtime][named-entity]") {
    World world;
    drive_frame(world.registry);
    CHECK_FALSE(world.probe().over_seen);

    world.change_match([](Match& value) { value.over = true; });
    drive_frame(world.registry);
    CHECK(world.probe().over_seen);
}

TEST_CASE("an immediate named write is visible to a later handler", "[runtime][named-entity]") {
    World world;
    world.change_control([](Control& value) { value.add_score = true; });
    drive_frame(world.registry);
    CHECK(world.match().score == 1);
    CHECK(world.probe().score_seen == 1);
}

TEST_CASE("accumulating into a named field over many entities is deterministic", "[runtime][named-entity]") {
    World world;
    int expected = 0;
    for (int value = 1; value <= 100; ++value) {
        cactus::runtime::entt_backend::generated_inject_external_event(
            cactus_gen::named_entity_access::CoinDroppedEvent{.value = value});
        cactus::runtime::entt_backend::generated_drain_external_events(world.registry);
        expected += value;
    }
    drive_frame(world.registry);
    CHECK(world.match().coins == expected);
    drive_frame(world.registry);
    CHECK(world.match().coins == expected);
    CHECK(world.registry.view<cactus_gen::named_entity_access::Coin>().empty());
}

// ── The implicit requirement ────────────────────────────────────────────────

TEST_CASE("handlers stop when the named entity is destroyed", "[runtime][named-entity]") {
    World world;
    drive_frame(world.registry);
    const auto steps          = world.total_steps();
    const auto match_passes   = world.probe().match_passes;
    const auto stats_passes   = world.probe().stats_passes;
    const auto branch_passes  = world.probe().branch_passes;
    const auto wave_ticks     = world.probe().wave_ticks;
    REQUIRE(steps == 3);

    world.change_control([](Control& value) { value.destroy_game = true; });
    drive_frame(world.registry);
    REQUIRE_FALSE(world.registry.valid(world.game));

    drive_frame(world.registry);
    drive_frame(world.registry);
    CHECK(world.total_steps() == steps + 3);
    CHECK(world.probe().match_passes == match_passes + 1);
    CHECK(world.probe().stats_passes == stats_passes + 1);
    CHECK(world.probe().wave_ticks == wave_ticks + 1);

    SECTION("the requirement covers the whole handler, even a name used in one branch") {
        CHECK(world.probe().branch_passes == branch_passes + 1);
    }
}

TEST_CASE("handlers stop when the named trait is removed, others keep running", "[runtime][named-entity]") {
    World world;
    world.change_control([](Control& value) { value.strip_match = true; });
    drive_frame(world.registry);
    REQUIRE(world.registry.valid(world.game));
    REQUIRE_FALSE(world.registry.all_of<Match>(world.game));

    const auto match_passes = world.probe().match_passes;
    const auto stats_passes = world.probe().stats_passes;
    const auto game_ticks   = world.registry.get<Stats>(world.game).ticks;
    drive_frame(world.registry);
    drive_frame(world.registry);
    CHECK(world.probe().match_passes == match_passes);
    CHECK(world.probe().stats_passes == stats_passes + 2);
    CHECK(world.registry.get<Stats>(world.game).ticks == game_ticks + 2);
}

TEST_CASE("destroy inside a pass does not break later reads of the name", "[runtime][named-entity]") {
    World world;
    world.match().score              = 42;
    world.change_control([](Control& value) { value.destroy_then_read = true; });
    drive_frame(world.registry);
    CHECK(world.control().read_after_destroy == 42);
    CHECK_FALSE(world.registry.valid(world.game));
}

// ── when: ───────────────────────────────────────────────────────────────────

TEST_CASE("when: false skips the whole filter pass", "[runtime][when]") {
    World world;
    drive_frame(world.registry);
    REQUIRE(world.total_steps() == 3);

    world.change_match([](Match& value) { value.over = true; });
    drive_frame(world.registry);
    CHECK(world.total_steps() == 3);
}

TEST_CASE("when: gates event handlers", "[runtime][when]") {
    World world;
    drive_frame(world.registry);
    const auto pings = world.probe().gated_pings;
    REQUIRE(pings >= 1);

    world.change_match([](Match& value) { value.over = true; });
    drive_frame(world.registry);
    CHECK(world.probe().gated_pings == pings);
}

TEST_CASE("multiple when: lines form a conjunction", "[runtime][when]") {
    World world;
    drive_frame(world.registry);
    REQUIRE(world.probe().wave_ticks == 1);

    world.change_match([](Match& value) { value.wave = 0; });
    drive_frame(world.registry);
    CHECK(world.probe().wave_ticks == 1);

    world.change_match([](Match& value) { value.wave = 2; });
    drive_frame(world.registry);
    CHECK(world.probe().wave_ticks == 2);

    world.change_match([](Match& value) { value.over = true; });
    drive_frame(world.registry);
    CHECK(world.probe().wave_ticks == 2);
}

TEST_CASE("when: observes an earlier writer in the same activation", "[runtime][when]") {
    World world;
    drive_frame(world.registry);
    const auto steps = world.total_steps();

    world.change_control([](Control& value) { value.end_game = true; });
    drive_frame(world.registry);
    CHECK(world.match().over);
    CHECK(world.total_steps() == steps);
}

TEST_CASE("a write during the pass does not close the gate for that pass", "[runtime][when]") {
    World world;
    world.change_control([](Control& value) { value.close_mid_pass = true; });
    drive_frame(world.registry);
    CHECK(world.match().over);
    for (const auto entity : world.registry.view<Enemy>()) {
        CHECK(world.registry.get<Enemy>(entity).closer_visits == 1);
    }

    drive_frame(world.registry);
    for (const auto entity : world.registry.view<Enemy>()) {
        CHECK(world.registry.get<Enemy>(entity).closer_visits == 1);
    }
}

TEST_CASE("a stale name in when: stops the rule", "[runtime][when]") {
    World world;
    drive_frame(world.registry);
    const auto pings = world.probe().gated_pings;

    world.change_control([](Control& value) { value.destroy_game = true; });
    drive_frame(world.registry);
    const auto after_commit = world.probe().gated_pings;
    drive_frame(world.registry);
    CHECK(after_commit == pings + 1);
    CHECK(world.probe().gated_pings == after_commit);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity)
