// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "perf_benchmark_support.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace game    = cactus_gen::perf_relation_keeps;
namespace backend = cactus::runtime::entt_backend;

constexpr int kSize       = 4000;
constexpr int kDoubleSize = 8000;

// Candidates one keep may check after one change on a line of tiles, where an end has
// at most a few rows: c·d, with room for both ends of the change.
constexpr std::uint64_t kCandidatesPerChange = 64;

// The keeps evaluated by changes, and the one over `Reach` that is still evaluated in full.
constexpr std::array<std::string_view, 10> kCoveredKeeps{
    "perf_relation_keeps.MapOwners",      "perf_relation_keeps.WalkLinks",     "perf_relation_keeps.ClaimableFloor",
    "perf_relation_keeps.BorderCells",    "perf_relation_keeps.DigJobs",       "perf_relation_keeps.DigTasks",
    "perf_relation_keeps.TerritoryLinks", "perf_relation_keeps.ApproachLinks", "perf_relation_keeps.WalkableTiles",
    "perf_relation_keeps.FriendlyTiles"};
constexpr std::string_view kDerivedKeep = "perf_relation_keeps.ConnectedTiles";

using KeepWork = std::map<std::string, backend::KeepWork>;

// Red owns the first half of the line and Blue ten tiles past it; Red has marked eight
// rock tiles at the start of the last quarter for digging.
struct World {
    entt::registry registry;
    std::vector<entt::entity> tiles;
    entt::entity red  = entt::null;
    entt::entity blue = entt::null;
    int size          = 0;

    explicit World(int tile_count) : size(tile_count) {
        const auto& slots = cactus_gen::detail::generated_named_slots().perf_relation_keeps;
        cactus_perf::load_sized(registry,
                                [&](entt::registry& reg) { reg.get<game::Board>(slots.Field).size = tile_count; });
        red   = slots.Red;
        blue  = slots.Blue;
        tiles = cactus_perf::oldest_first<game::Tile>(registry);
        auto& neighbor = backend::relation_store<game::Neighbor>(registry);
        for (std::size_t index = 0; index + 1 < tiles.size(); ++index) {
            neighbor.add(tiles[index], tiles[index + 1], game::Neighbor{});
            neighbor.add(tiles[index + 1], tiles[index], game::Neighbor{});
        }
        auto& owned = backend::relation_store<game::OwnedBy>(registry);
        for (int id = 0; id < size / 2; ++id) {
            owned.add(tile(id), red, game::OwnedBy{});
        }
        for (int id = size / 2 + 10; id < size / 2 + 20; ++id) {
            owned.add(tile(id), blue, game::OwnedBy{});
        }
        for (int id = first_rock(); id < first_rock() + 8; ++id) {
            backend::relation_store<game::DigMark>(registry).add(red, tile(id), game::DigMark{});
        }
        backend::relation_store<game::Watches>(registry).add(tile(0), red, game::Watches{});
        backend::relation_store<game::Watches>(registry).add(tile(1), red, game::Watches{});
        tick();
        tick();
    }

    [[nodiscard]] entt::entity tile(int id) const {
        return tiles.at(static_cast<std::size_t>(id));
    }

    [[nodiscard]] int first_rock() const {
        return (size * 3 + 3) / 4;
    }

    void tick() {
        cactus_headless_test::drive_frame(registry);
    }

    // What each keep checked in the frame after `change`.
    template <typename Change>
    [[nodiscard]] KeepWork work_after(Change&& change) {
        std::forward<Change>(change)();
        backend::keep_work().clear();
        tick();
        KeepWork work;
        for (const auto& [rule, counts] : backend::keep_work()) {
            work.emplace(std::string(rule), counts);
        }
        return work;
    }

    void claim(int id) {
        backend::relation_store<game::OwnedBy>(registry).add(tile(id), red, game::OwnedBy{});
    }

    void unclaim(int id) {
        backend::relation_store<game::OwnedBy>(registry).erase(tile(id), red);
    }

    void dig(int id) {
        registry.patch<game::Tile>(tile(id), [](game::Tile& cell) { cell.kind = 0; });
    }

    void recolor_blue() {
        registry.patch<game::Player>(blue, [](game::Player& player) { player.color += 2; });
    }
};

[[nodiscard]] backend::KeepWork work_of(const KeepWork& work, std::string_view rule) {
    const auto found = work.find(std::string(rule));
    return found == work.end() ? backend::KeepWork{} : found->second;
}

[[nodiscard]] std::uint64_t candidates(const KeepWork& work, std::string_view rule) {
    return work_of(work, rule).candidates;
}

// One change on a board of N tiles and of 2N tiles: every covered keep runs by changes and
// checks the same bounded number of candidates on both. A whole run counts no candidates
// in a join of relation rows, so the run itself is checked too.
template <typename Change>
void require_bounded_work(const std::string& change_name, const Change& change) {
    World base(kSize);
    World doubled(kDoubleSize);
    const auto at_base    = base.work_after([&] { change(base); });
    const auto at_doubled = doubled.work_after([&] { change(doubled); });
    for (const auto rule : kCoveredKeeps) {
        INFO(change_name << ": " << rule << " checked " << candidates(at_base, rule) << " candidates at N and "
                         << candidates(at_doubled, rule) << " at 2N");
        CHECK(work_of(at_base, rule).whole_runs == 0);
        CHECK(work_of(at_doubled, rule).whole_runs == 0);
        CHECK(candidates(at_base, rule) <= kCandidatesPerChange);
        CHECK(candidates(at_base, rule) == candidates(at_doubled, rule));
    }
}

}  // namespace

TEST_CASE("perf: a claim re-checks only the claimed tile's tuples", "[perf][relation-keeps]") {
    require_bounded_work("claim", [](World& world) { world.claim(world.size / 2); });
}

TEST_CASE("perf: an unclaim re-checks only the released tile's tuples", "[perf][relation-keeps]") {
    require_bounded_work("unclaim", [](World& world) { world.unclaim(world.size / 2 - 1); });
}

TEST_CASE("perf: a dig re-checks only the dug tile's tuples", "[perf][relation-keeps]") {
    require_bounded_work("dig", [](World& world) { world.dig(world.first_rock()); });
}

TEST_CASE("perf: a recolor re-checks only the player's tiles", "[perf][relation-keeps]") {
    require_bounded_work("recolor", [](World& world) { world.recolor_blue(); });
}

TEST_CASE("perf: the kept rows follow one claim", "[perf][relation-keeps]") {
    World world(kSize);
    const auto claimed = world.size / 2;
    (void)world.work_after([&] { world.claim(claimed); });
    auto& registry = world.registry;
    CHECK(registry.get<game::MapOwner>(world.tile(claimed)).color == 1);
    CHECK(backend::relation_store<game::Frontier>(registry).contains(world.red, world.tile(claimed + 1)));
    CHECK_FALSE(backend::relation_store<game::Frontier>(registry).contains(world.red, world.tile(claimed)));
    CHECK(backend::relation_store<game::Territory>(registry).contains(world.tile(claimed - 1), world.tile(claimed)));
    CHECK(backend::relation_store<game::Job>(registry).contains(world.red, world.tile(claimed + 1)));
    CHECK(registry.all_of<game::Task>(world.tile(claimed + 1)));
    CHECK(registry.all_of<game::Connected>(world.tile(claimed)));
    CHECK(backend::relation_store<game::Friendly>(registry).contains(world.tile(0), world.tile(claimed)));
}

// Ledger: `Reach` is a closure, whose cache reports no row changes, so its keep checks
// every tile after a claim. A change that lets it run by changes updates this count.
TEST_CASE("perf: the keep over a derived relation re-checks every tile", "[perf][relation-keeps][ledger]") {
    World base(kSize);
    World doubled(kDoubleSize);
    const auto at_base    = base.work_after([&] { base.claim(base.size / 2); });
    const auto at_doubled = doubled.work_after([&] { doubled.claim(doubled.size / 2); });
    CHECK(candidates(at_base, kDerivedKeep) == static_cast<std::uint64_t>(kSize / 2 + 1));
    CHECK(candidates(at_doubled, kDerivedKeep) == static_cast<std::uint64_t>(kDoubleSize / 2 + 1));
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
