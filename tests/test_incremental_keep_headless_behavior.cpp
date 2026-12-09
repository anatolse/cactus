// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#ifndef CACTUS_INCREMENTAL_CHECK
#error "this test runs every keep in check mode"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstdint>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {

namespace game    = cactus_gen::incremental_keep_runtime;
namespace backend = cactus::runtime::entt_backend;

using OverRow = std::tuple<entt::entity, entt::entity, int>;

struct World {
    entt::registry registry;

    World() {
        cactus_headless_test::init_and_load(registry);
        tick();
    }

    static const auto& slots() {
        return cactus_gen::detail::generated_named_slots().incremental_keep_runtime;
    }

    void tick() {
        cactus_headless_test::drive_frame(registry);
    }

    void step(entt::entity unit, int by) {
        registry.patch<game::Unit>(unit, [&](game::Unit& value) { value.step = by; });
    }

    void doom(entt::entity spot) {
        registry.patch<game::Spot>(spot, [](game::Spot& value) { value.doomed = true; });
    }

    void wave(int size) {
        registry.patch<game::Spawner>(slots().Book, [&](game::Spawner& value) { value.wave = size; });
    }

    // Change keys the readers of a field got while host code ran `change` and the world ticked once.
    template <typename Change>
    std::uint64_t keys_after(const Change& change) {
        const auto before = backend::perf_counters().change_keys;
        change();
        tick();
        return backend::perf_counters().change_keys - before;
    }

    std::string& trace() {
        return registry.get<game::Log>(slots().Book).trace;
    }

    // Over rows in store order, with their values.
    std::vector<OverRow> over() {
        std::vector<OverRow> rows;
        for (const auto& entry : backend::relation_store<game::Over>(registry).rows()) {
            rows.emplace_back(entry.from, entry.to, entry.row.depth);
        }
        return rows;
    }

    bool sourced(entt::entity unit) {
        return backend::relation_store<game::Source>(registry).contains(unit, unit);
    }
};

}  // namespace

TEST_CASE("incremental keep: a skipped run changes nothing", "[incremental-keep]") {
    World world;
    const auto& n    = World::slots();
    const auto rows  = world.over();
    REQUIRE(rows == std::vector<OverRow>{{n.C, n.S1, 31}});
    world.trace().clear();
    const auto before = backend::perf_counters();
    for (int frame = 0; frame < 3; ++frame) {
        world.tick();
    }
    CHECK(backend::perf_counters().keep_runs == before.keep_runs);
    CHECK(world.over() == rows);
    CHECK(world.trace().empty());
    CHECK(world.sourced(n.C));
}

TEST_CASE("incremental keep: rows, values and positions follow two moves", "[incremental-keep]") {
    World world;
    const auto& n = World::slots();
    world.step(n.B, -2);
    world.step(n.A, -4);
    world.tick();
    CHECK(world.over() == std::vector<OverRow>{{n.C, n.S1, 31}, {n.B, n.S3, 23}, {n.A, n.S2, 12}});
    world.step(n.C, 2);
    world.step(n.B, -2);
    world.tick();
    CHECK(world.over() == std::vector<OverRow>{{n.A, n.S2, 12}, {n.B, n.S1, 21}, {n.C, n.S3, 33}});
}

TEST_CASE("incremental keep: added traits are delivered oldest first", "[incremental-keep]") {
    World world;
    const auto& n = World::slots();
    world.trace().clear();
    world.step(n.A, -6);
    world.step(n.B, -5);
    world.tick();
    CHECK(world.trace() == "+C2;+C1;");
    CHECK(world.registry.all_of<game::Caught>(n.A));
    CHECK(world.registry.all_of<game::Caught>(n.B));
}

TEST_CASE("incremental keep: a row leaves with its last witness", "[incremental-keep]") {
    World world;
    const auto& n = World::slots();
    REQUIRE(world.sourced(n.C));
    world.doom(n.S1);
    world.tick();
    world.tick();
    CHECK(world.sourced(n.C));
    world.doom(n.S2);
    world.tick();
    world.tick();
    CHECK_FALSE(world.sourced(n.C));
}

TEST_CASE("incremental keep: both witnesses leave in one tick", "[incremental-keep]") {
    World world;
    const auto& n = World::slots();
    world.doom(n.S1);
    world.doom(n.S2);
    // The destroys commit after this tick's keeps; the next tick's keep drops the row.
    world.tick();
    world.tick();
    CHECK_FALSE(world.sourced(n.C));
}

TEST_CASE("incremental keep: host code announces a write with patch", "[incremental-keep]") {
    World world;
    const auto& n = World::slots();
    world.registry.patch<game::Unit>(n.A, [](game::Unit& unit) { unit.x = 3; });
    world.tick();
    CHECK(world.over() == std::vector<OverRow>{{n.C, n.S1, 31}, {n.A, n.S3, 13}});
}

TEST_CASE("incremental keep: one changed unit reaches each reader once", "[incremental-keep][change-feeds]") {
    World world;
    const auto& n  = World::slots();
    const auto one = world.keys_after([&] { world.step(n.A, -1); });
    CHECK(one > 0);
    const auto two = world.keys_after([&] {
        world.step(n.A, -1);
        world.step(n.B, -1);
    });
    CHECK(two == 2 * one);
}

TEST_CASE("incremental keep: a reader sees ten writes of one entity once", "[incremental-keep][change-feeds]") {
    World world;
    const auto& n  = World::slots();
    const auto one = world.keys_after([&] { world.step(n.A, -1); });
    const auto ten = world.keys_after([&] {
        for (int write = 0; write < 10; ++write) {
            world.step(n.A, write % 2 == 0 ? -1 : 1);
        }
    });
    CHECK(ten == one);
}

TEST_CASE("incremental keep: one added link marks only its end", "[incremental-keep][change-feeds]") {
    World world;
    const auto& n = World::slots();
    world.tick();
    // Three spots are too few for a delta run; the key is what a large domain re-evaluates.
    const auto keys = world.keys_after([&] { backend::add_relation_row(world.registry, n.S1, n.S2, game::Path{}); });
    CHECK(keys == 1);
    CHECK(world.registry.all_of<game::Bound>(n.S1));
    CHECK_FALSE(world.registry.all_of<game::Bound>(n.S2));
}

TEST_CASE("incremental keep: a wave of spawns keeps every row right", "[incremental-keep][change-feeds]") {
    World world;
    const auto& n = World::slots();
    world.wave(200);
    world.tick();
    world.tick();
    CHECK(world.registry.view<game::Unit>().size() == 203);
    CHECK(world.over() == std::vector<OverRow>{{n.C, n.S1, 31}});
    world.step(n.A, -6);
    world.tick();
    CHECK(world.registry.all_of<game::Caught>(n.A));
}

TEST_CASE("incremental keep: check mode names a direct host write", "[incremental-keep][change-feeds]") {
    World world;
    const auto& n = World::slots();
    world.registry.get<game::Unit>(n.A).x = 3;
    REQUIRE_THROWS_WITH(world.tick(),
                        Catch::Matchers::ContainsSubstring("incremental_keep_runtime.Unit.x") &&
                            Catch::Matchers::ContainsSubstring(backend::keep_row_name(n.A)) &&
                            Catch::Matchers::ContainsSubstring("no announced write"));
}

TEST_CASE("incremental keep: an announced bulk write passes the check", "[incremental-keep][change-feeds]") {
    World world;
    const auto& n = World::slots();
    world.registry.get<game::Unit>(n.A).x = 3;
    backend::announce_world_changed(world.registry);
    world.tick();
    CHECK(world.over() == std::vector<OverRow>{{n.C, n.S1, 31}, {n.A, n.S3, 13}});
}

// Leaves the scheduler mid-commit, so it runs last.
TEST_CASE("incremental keep: check mode names a stale keep and its row", "[incremental-keep]") {
    World world;
    const auto& n = World::slots();
    // Without the host-write check, the direct write reaches the keep check.
    backend::host_write_check() = nullptr;
    world.registry.get<game::Unit>(n.A).x = 3;
    REQUIRE_THROWS_WITH(world.tick(),
                        Catch::Matchers::ContainsSubstring("incremental_keep_runtime.KeepOver") &&
                            Catch::Matchers::ContainsSubstring("row"));
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
