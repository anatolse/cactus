// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "perf_benchmark_support.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstring>
#include <string_view>
#include <vector>

namespace {

namespace game    = cactus_gen::maintained_rows_runtime;
namespace backend = cactus::runtime::entt_backend;

constexpr int kSize = 20;  // Board.size

auto slots() {
    return cactus_gen::detail::generated_named_slots().maintained_rows_runtime;
}

// Draws keep their row records only while digests are on.
struct DrawnRecords {
    DrawnRecords() { backend::drawing_rule_digests() = true; }
    DrawnRecords(const DrawnRecords&)            = delete;
    DrawnRecords& operator=(const DrawnRecords&) = delete;
    DrawnRecords(DrawnRecords&&)                 = delete;
    DrawnRecords& operator=(DrawnRecords&&)      = delete;
    ~DrawnRecords() { backend::drawing_rule_digests() = false; }
};

struct World {
    entt::registry registry;
    std::vector<entt::entity> tiles;  // oldest first
    DrawnRecords records;

    World() {
        cactus_headless_test::init_and_load(registry);
        tick();
        tiles = backend::creation_ordered(registry, registry.view<game::Tile>());
    }

    void tick() { cactus_headless_test::drive_frame(registry); }

    backend::PerfCounters tick_counted() {
        return cactus_perf::work_of([&] { tick(); });
    }

    backend::RelationStore<game::Seen>& seen() { return backend::relation_store<game::Seen>(registry); }
    backend::RelationStore<game::Marked>& marked() { return backend::relation_store<game::Marked>(registry); }

    [[nodiscard]] int index_of(entt::entity tile) const { return registry.get<game::Tile>(tile).index; }

    // The tile indices `rule` drew, in draw order, read back from each row's position.
    [[nodiscard]] std::vector<int> drawn(std::string_view rule) const {
        std::vector<int> indices;
        for (const auto& draw : backend::render_debug_state().drawing_rule_draws) {
            if (!draw.rule.ends_with(rule)) {
                continue;
            }
            const auto stride = static_cast<std::size_t>(draw.stride);
            REQUIRE(stride >= sizeof(Vector2));
            for (std::size_t offset = 0; offset + stride <= draw.records.size(); offset += stride) {
                Vector2 at{};
                std::memcpy(&at, draw.records.data() + offset, sizeof(Vector2));
                indices.push_back(static_cast<int>(std::lround(at.x)) * kSize + static_cast<int>(std::lround(at.y)));
            }
        }
        return indices;
    }

    // The indices of the tiles `keep` accepts, oldest first.
    template <typename Keep>
    [[nodiscard]] std::vector<int> expected(const Keep& keep) const {
        std::vector<int> indices;
        for (const auto tile : tiles) {
            if (registry.valid(tile) && keep(tile)) {
                indices.push_back(index_of(tile));
            }
        }
        return indices;
    }

    [[nodiscard]] std::vector<int> expected_seen() {
        return expected([&](entt::entity tile) { return seen().contains(slots().Player, tile); });
    }

    // CountMarks' fingerprint of the marked gold tiles, oldest first.
    [[nodiscard]] std::pair<int, int> expected_marks() {
        int marks = 0;
        int count = 0;
        for (const auto index : expected([&](entt::entity tile) {
                 return marked().contains(slots().Player, tile) &&
                        registry.get<game::Tile>(tile).kind == game::Kind::Gold;
             })) {
            marks = (marks * 7 + index + 1) % 1000003;
            ++count;
        }
        return {marks, count};
    }

    [[nodiscard]] const game::Recorder& log() const { return registry.get<game::Recorder>(slots().Log); }
};

// Seen and marked rows from the player to every fifth tile, from the rival to others.
void fill(World& world) {
    for (std::size_t i = 0; i < world.tiles.size(); ++i) {
        if (i % 5 == 3) {
            world.seen().add(slots().Player, world.tiles[i], game::Seen{});
            world.marked().add(slots().Player, world.tiles[i], game::Marked{});
        }
        if (i % 5 == 1) {
            world.seen().add(slots().Rival, world.tiles[i], game::Seen{});
            world.marked().add(slots().Rival, world.tiles[i], game::Marked{});
        }
    }
    world.tick();
}

}  // namespace

TEST_CASE("A pair rule ordered by key leaves every storage walkable", "[maintained-rows][permuted-storages]") {
    World world;
    world.tick();
    const auto work = world.tick_counted();
    CHECK(work.orderings == 0);
    CHECK(world.drawn("DrawBoard") == world.expected([](entt::entity) { return true; }));
    CHECK(world.log().duels != 0);
}

TEST_CASE("A fixed-end relation test draws only the seen tiles, oldest first", "[maintained-rows]") {
    World world;
    fill(world);
    const auto work = world.tick_counted();
    const auto seen = world.expected_seen();
    REQUIRE_FALSE(seen.empty());
    CHECK(world.drawn("DrawSeen") == seen);
    // DrawEither tests `or` on every tile; DrawBoard walks every tile.
    CHECK(work.drawing_rows == seen.size() + 2 * world.tiles.size());
    const auto gold_or_seen = world.expected([&](entt::entity tile) {
        return world.seen().contains(slots().Player, tile) ||
               world.registry.get<game::Tile>(tile).kind == game::Kind::Gold;
    });
    CHECK(world.drawn("DrawEither") == gold_or_seen);
}

TEST_CASE("A phase handler runs for each marked gold tile, oldest first", "[maintained-rows]") {
    World world;
    fill(world);
    const auto work            = world.tick_counted();
    const auto [marks, count]  = world.expected_marks();
    REQUIRE(count > 0);
    CHECK(world.log().marks == marks);
    CHECK(world.log().count == count);
    // The player's marked tiles and the one recorder.
    CHECK(work.domain_rows == world.expected([&](entt::entity tile) {
                                      return world.marked().contains(slots().Player, tile);
                                  }).size() + 1);
    // A pair-bound end is not a fixed end: every row is visited.
    CHECK(world.log().pair_count == static_cast<int>(world.marked().size()));
}

TEST_CASE("Held rows follow changes", "[maintained-rows]") {
    World world;
    fill(world);

    SECTION("a still board counts no ordering and no row update") {
        const auto work = world.tick_counted();
        CHECK(work.orderings == 0);
        CHECK(work.maintained_row_updates == 0);
    }

    SECTION("one tile seen, created before most others") {
        REQUIRE_FALSE(world.seen().contains(slots().Player, world.tiles[1]));
        world.seen().add(slots().Player, world.tiles[1], game::Seen{});
        const auto work = world.tick_counted();
        CHECK(work.maintained_row_updates == 1);
        CHECK(work.orderings == 0);
        CHECK(world.drawn("DrawSeen") == world.expected_seen());
        CHECK(world.drawn("DrawSeen").front() == world.index_of(world.tiles[1]));
    }

    SECTION("rows erased and marked tiles changed") {
        world.seen().erase(slots().Player, world.tiles[3]);
        world.marked().erase(slots().Player, world.tiles[8]);
        world.marked().add(slots().Player, world.tiles[0], game::Marked{});
        world.tick();
        CHECK(world.drawn("DrawSeen") == world.expected_seen());
        const auto [marks, count] = world.expected_marks();
        CHECK(world.log().marks == marks);
        CHECK(world.log().count == count);
    }

    SECTION("a drawn tile destroyed") {
        const auto doomed = world.tiles[13];
        REQUIRE(world.seen().contains(slots().Player, doomed));
        world.registry.destroy(doomed);
        world.tick();
        CHECK(world.drawn("DrawSeen") == world.expected_seen());
        const auto work = world.tick_counted();
        CHECK(work.maintained_row_updates == 0);
        CHECK(work.orderings == 0);
    }

    SECTION("a restore rebuilds the rows from what it restored") {
        const auto snapshot = backend::generated_capture_world_snapshot(world.registry);
        world.seen().clear();
        world.tick();
        CHECK(world.drawn("DrawSeen").empty());
        const auto outcome = backend::generated_restore_world(world.registry, snapshot);
        REQUIRE(outcome.ok);
        world.tiles = backend::creation_ordered(world.registry, world.registry.view<game::Tile>());
        world.tick();
        CHECK(world.drawn("DrawSeen") == world.expected_seen());
        CHECK_FALSE(world.drawn("DrawSeen").empty());
    }
}

TEST_CASE("Counters of an exploring frame", "[maintained-rows]") {
    World world;
    fill(world);
    for (const std::size_t i : {0U, 2U, 4U}) {
        REQUIRE_FALSE(world.seen().contains(slots().Player, world.tiles[i]));
        world.seen().add(slots().Player, world.tiles[i], game::Seen{});
    }
    const auto work = world.tick_counted();
    CHECK(work.maintained_row_updates == 3);
    CHECK(work.orderings == 0);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
