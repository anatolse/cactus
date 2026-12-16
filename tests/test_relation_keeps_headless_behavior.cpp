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

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace game    = cactus_gen::relation_keeps_runtime;
namespace backend = cactus::runtime::entt_backend;

// Candidates one keep may check after one change on a line of tiles: c·d.
constexpr std::uint64_t kCandidatesPerChange = 32;

constexpr std::array<std::string_view, 10> kJoinKeeps{
    "relation_keeps_runtime.MapOwners",      "relation_keeps_runtime.WalkLinks",
    "relation_keeps_runtime.ClaimableFloor", "relation_keeps_runtime.BorderCells",
    "relation_keeps_runtime.DigJobs",        "relation_keeps_runtime.DigTasks",
    "relation_keeps_runtime.TerritoryLinks", "relation_keeps_runtime.ApproachLinks",
    "relation_keeps_runtime.HeatLinks",      "relation_keeps_runtime.ReachableTiles"};

using KeepWork = std::map<std::string, backend::KeepWork>;

// A line of 64 tiles: Red owns the first half and Blue four tiles past it; Red has
// marked four rock tiles for digging. Every keep run is checked against a full run.
struct World {
    entt::registry registry;
    std::vector<entt::entity> tiles;
    entt::entity red  = entt::null;
    entt::entity blue = entt::null;

    World() {
        cactus_headless_test::init_and_load(registry);
        const auto& slots = cactus_gen::detail::generated_named_slots().relation_keeps_runtime;
        red               = slots.Red;
        blue              = slots.Blue;
        for (const auto entity : backend::creation_ordered(registry, registry.view<game::Tile>())) {
            tiles.push_back(entity);
        }
        for (std::size_t index = 0; index + 1 < tiles.size(); ++index) {
            link(index, index + 1);
            link(index + 1, index);
        }
        for (std::size_t id = 0; id < size() / 2; ++id) {
            own(id, red);
        }
        for (std::size_t id = size() / 2 + 10; id < size() / 2 + 14; ++id) {
            own(id, blue);
        }
        for (std::size_t id = first_rock(); id < first_rock() + 4; ++id) {
            backend::relation_store<game::DigMark>(registry).add(red, tile(id), game::DigMark{});
        }
        tick();
        tick();
    }

    [[nodiscard]] std::size_t size() const {
        return tiles.size();
    }

    [[nodiscard]] std::size_t first_rock() const {
        return (size() * 3 + 3) / 4;
    }

    [[nodiscard]] entt::entity tile(std::size_t id) const {
        return tiles.at(id);
    }

    void tick() {
        cactus_headless_test::drive_frame(registry);
    }

    void link(std::size_t from, std::size_t to) {
        backend::relation_store<game::Neighbor>(registry).add(tile(from), tile(to), game::Neighbor{});
    }

    void unlink(std::size_t from, std::size_t to) {
        backend::relation_store<game::Neighbor>(registry).erase(tile(from), tile(to));
    }

    void own(std::size_t id, entt::entity player) {
        backend::relation_store<game::OwnedBy>(registry).add(tile(id), player, game::OwnedBy{});
    }

    // What each keep checked in the frame after `change`; check mode compares every run.
    template <typename Change>
    [[nodiscard]] KeepWork work_after(const Change& change) {
        change();
        backend::keep_work().clear();
        tick();
        KeepWork work;
        for (const auto& [rule, counts] : backend::keep_work()) {
            work.emplace(std::string(rule), counts);
        }
        return work;
    }

    template <typename Relation>
    [[nodiscard]] bool has(entt::entity from, entt::entity to) {
        return backend::relation_store<Relation>(registry).contains(from, to);
    }
};

// Every keep that relations join ran by changes and checked work bounded by the change.
void require_delta_runs(const KeepWork& work) {
    for (const auto rule : kJoinKeeps) {
        const auto found = work.find(std::string(rule));
        if (found == work.end()) {
            continue;
        }
        INFO(rule << " checked " << found->second.candidates << " candidates in " << found->second.runs << " runs");
        CHECK(found->second.whole_runs == 0);
        CHECK(found->second.candidates <= kCandidatesPerChange);
    }
}

}  // namespace

TEST_CASE("relation keeps: a claim and an unclaim follow one row", "[relation-keeps]") {
    World world;
    const auto claimed = world.size() / 2;
    require_delta_runs(world.work_after([&] { world.own(claimed, world.red); }));
    CHECK(world.registry.get<game::MapOwner>(world.tile(claimed)).color == 1);
    CHECK(world.has<game::Frontier>(world.red, world.tile(claimed + 1)));
    CHECK_FALSE(world.has<game::Frontier>(world.red, world.tile(claimed)));
    CHECK(world.has<game::Territory>(world.tile(claimed - 1), world.tile(claimed)));
    CHECK(world.has<game::Reachable>(world.red, world.tile(claimed + 1)));

    require_delta_runs(world.work_after(
        [&] { backend::relation_store<game::OwnedBy>(world.registry).erase(world.tile(claimed), world.red); }));
    CHECK_FALSE(world.registry.all_of<game::MapOwner>(world.tile(claimed)));
    CHECK(world.has<game::Frontier>(world.red, world.tile(claimed)));
    CHECK_FALSE(world.has<game::Territory>(world.tile(claimed - 1), world.tile(claimed)));
}

TEST_CASE("relation keeps: a player's last jobs leave and take their tasks", "[relation-keeps]") {
    World world;
    const auto first = world.size() / 2 + 10;
    REQUIRE(world.has<game::Job>(world.blue, world.tile(first - 1)));
    REQUIRE(world.registry.all_of<game::Task>(world.tile(first - 1)));
    require_delta_runs(world.work_after([&] {
        for (auto id = first; id < first + 4; ++id) {
            backend::relation_store<game::OwnedBy>(world.registry).erase(world.tile(id), world.blue);
        }
    }));
    CHECK_FALSE(world.has<game::Job>(world.blue, world.tile(first - 1)));
    CHECK_FALSE(world.registry.all_of<game::Task>(world.tile(first - 1)));
    world.tick();
}

TEST_CASE("relation keeps: a player's new color reaches only its tiles", "[relation-keeps]") {
    World world;
    const auto work = world.work_after([&] {
        world.registry.patch<game::Player>(world.blue, [](game::Player& player) { player.color = 7; });
    });
    require_delta_runs(work);
    CHECK(world.registry.get<game::MapOwner>(world.tile(world.size() / 2 + 10)).color == 7);
    CHECK(work.at("relation_keeps_runtime.MapOwners").candidates == 4);
}

TEST_CASE("relation keeps: a dig turns a marked rock into a walkable task", "[relation-keeps]") {
    World world;
    const auto rock = world.first_rock();
    CHECK(world.has<game::Job>(world.red, world.tile(rock)));
    require_delta_runs(world.work_after([&] {
        world.registry.patch<game::Tile>(world.tile(rock), [](game::Tile& tile) { tile.kind = 0; });
    }));
    CHECK(world.registry.all_of<game::Walkable>(world.tile(rock)));
    CHECK_FALSE(world.has<game::Job>(world.red, world.tile(rock)));
    CHECK_FALSE(world.registry.all_of<game::Task>(world.tile(rock)));
    CHECK(world.has<game::Walk>(world.tile(rock - 1), world.tile(rock)));
}

TEST_CASE("relation keeps: a link added and removed moves its walk rows", "[relation-keeps]") {
    World world;
    require_delta_runs(world.work_after([&] { world.link(2, 9); }));
    CHECK(world.has<game::Walk>(world.tile(2), world.tile(9)));
    CHECK(world.has<game::Approach>(world.tile(2), world.tile(9)));
    require_delta_runs(world.work_after([&] { world.unlink(3, 4); }));
    CHECK_FALSE(world.has<game::Walk>(world.tile(3), world.tile(4)));
    CHECK_FALSE(world.has<game::Territory>(world.tile(3), world.tile(4)));
    CHECK(world.has<game::Territory>(world.tile(4), world.tile(3)));
}

TEST_CASE("relation keeps: a kept row takes its partner's new value", "[relation-keeps]") {
    World world;
    require_delta_runs(world.work_after([&] {
        world.registry.patch<game::Tile>(world.tile(5), [](game::Tile& tile) { tile.heat = 9; });
    }));
    const auto& heat = backend::relation_store<game::Heat>(world.registry);
    REQUIRE(heat.find(world.tile(4), world.tile(5)) != nullptr);
    CHECK(heat.find(world.tile(4), world.tile(5))->level == 9);
    CHECK(heat.find(world.tile(5), world.tile(4))->level == 0);
}

// Ledger: destroying an entity erases what keeps kept on it, which a keep reads as its
// output changed by someone else, so each keep that kept something on it runs whole once.
TEST_CASE("relation keeps: a destroyed tile leaves every kept row it was in", "[relation-keeps][ledger]") {
    World world;
    const auto gone = world.tile(10);
    const auto work = world.work_after([&] { world.registry.destroy(gone); });
    for (const auto rule : {"relation_keeps_runtime.MapOwners", "relation_keeps_runtime.WalkLinks",
                            "relation_keeps_runtime.TerritoryLinks", "relation_keeps_runtime.ApproachLinks",
                            "relation_keeps_runtime.HeatLinks", "relation_keeps_runtime.ReachableTiles"}) {
        INFO(rule);
        CHECK(work.at(rule).whole_runs == 1);
    }
    CHECK_FALSE(world.has<game::Walk>(world.tile(9), gone));
    CHECK_FALSE(world.has<game::Territory>(world.tile(11), gone));
    CHECK(world.has<game::Walk>(world.tile(9), world.tile(8)));
    require_delta_runs(world.work_after([&] { world.own(world.size() / 2, world.red); }));
}

TEST_CASE("relation keeps: a restored save keeps every row a full run keeps", "[relation-keeps]") {
    World world;
    const auto snapshot = backend::generated_capture_world_snapshot(world.registry);
    world.own(world.size() / 2, world.red);
    world.registry.patch<game::Tile>(world.tile(world.first_rock()), [](game::Tile& tile) { tile.kind = 0; });
    world.tick();
    const auto outcome = backend::generated_restore_world(world.registry, snapshot);
    REQUIRE(outcome.ok);
    world.tick();
    world.tick();
    const auto rock = world.first_rock();
    CHECK_FALSE(world.registry.all_of<game::Walkable>(world.tile(rock)));
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
