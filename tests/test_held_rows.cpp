// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#include "backends/cpp-entt/runtime.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using namespace cactus::runtime::entt_backend;

namespace {

struct Viewer {};
struct Tile {
    int kind = 0;
};
struct Hidden {};

struct SeenRow {
    static constexpr bool kFromOne = false;
    static constexpr bool kToOne   = false;
    using FromTrait                = Viewer;
    using ToTrait                  = Tile;
};

using Held = HeldRows<SeenRow, FixedEnd::From, entt::exclude_t<Hidden>, Tile>;

struct CheckBuild {
    CheckBuild() { incremental_check_built() = true; }
    CheckBuild(const CheckBuild&)            = delete;
    CheckBuild& operator=(const CheckBuild&) = delete;
    CheckBuild(CheckBuild&&)                 = delete;
    CheckBuild& operator=(CheckBuild&&)      = delete;
    ~CheckBuild() { incremental_check_built() = false; }
};

entt::entity make_ordered(entt::registry& registry) {
    const auto entity = registry.create();
    registry.emplace<CreationOrdinal>(entity, CreationOrdinal{.value = generated_next_creation_ordinal()});
    return entity;
}

struct World {
    entt::registry registry;
    entt::entity player = entt::null;
    entt::entity rival  = entt::null;
    std::vector<entt::entity> tiles;  // oldest first
    Held held;

    explicit World(std::size_t count = 10) {
        connect_relation_ends<SeenRow>(registry);
        player = make_ordered(registry);
        registry.emplace<Viewer>(player);
        rival = make_ordered(registry);
        registry.emplace<Viewer>(rival);
        for (std::size_t i = 0; i < count; ++i) {
            tiles.push_back(make_ordered(registry));
            registry.emplace<Tile>(tiles.back());
        }
    }

    RelationStore<SeenRow>& seen() { return relation_store<SeenRow>(registry); }

    void see(std::size_t tile) { seen().add(player, tiles[tile], SeenRow{}); }

    std::vector<entt::entity> rows() { return held.rows(registry, player, "Draw"); }

    std::vector<entt::entity> tiles_at(std::initializer_list<std::size_t> indices) const {
        std::vector<entt::entity> picked;
        for (const auto index : indices) {
            picked.push_back(tiles[index]);
        }
        return picked;
    }

    struct Work {
        std::size_t rebuilds = 0;
        std::size_t rechecks = 0;
    };

    // The rebuilds and rechecks `step` cost the held rows.
    template <typename Step>
    Work counted(Step&& step) {
        const Work before{.rebuilds = held.rebuilds(), .rechecks = held.rechecks()};
        std::forward<Step>(step)();
        return {.rebuilds = held.rebuilds() - before.rebuilds, .rechecks = held.rechecks() - before.rechecks};
    }
};

}  // namespace

TEST_CASE("Held rows: the first run builds the rows from the fixed entity's rows, oldest first", "[held-rows]") {
    World world;
    world.see(7);
    world.see(2);
    world.see(4);
    world.seen().add(world.rival, world.tiles[5], SeenRow{});
    const auto work = world.counted([&] { CHECK(world.rows() == world.tiles_at({2, 4, 7})); });
    CHECK(work.rebuilds == 1);
    CHECK(work.rechecks == 0);
}

TEST_CASE("Held rows: a run with no change sorts and rechecks nothing", "[held-rows]") {
    World world;
    world.see(1);
    (void)world.rows();
    const auto work = world.counted([&] { CHECK(world.rows() == world.tiles_at({1})); });
    CHECK(work.rebuilds == 0);
    CHECK(work.rechecks == 0);
}

TEST_CASE("Held rows: a row added to an old entity is merged at its ordinal", "[held-rows]") {
    World world;
    world.see(3);
    world.see(8);
    (void)world.rows();
    world.see(0);
    world.see(5);
    const auto work = world.counted([&] { CHECK(world.rows() == world.tiles_at({0, 3, 5, 8})); });
    CHECK(work.rebuilds == 0);
    CHECK(work.rechecks == 2);
}

TEST_CASE("Held rows: a row from another entity is rechecked and not held", "[held-rows]") {
    World world;
    world.see(3);
    (void)world.rows();
    world.seen().add(world.rival, world.tiles[1], SeenRow{});
    const auto work = world.counted([&] { CHECK(world.rows() == world.tiles_at({3})); });
    CHECK(work.rechecks == 1);
}

TEST_CASE("Held rows: an erased row, a removed trait, an excluded trait and a destroy each drop the entity",
          "[held-rows]") {
    World world;
    for (const std::size_t tile : {1U, 2U, 3U, 4U, 5U}) {
        world.see(tile);
    }
    (void)world.rows();
    world.seen().erase(world.player, world.tiles[1]);
    world.registry.remove<Tile>(world.tiles[2]);
    world.registry.emplace<Hidden>(world.tiles[3]);
    world.registry.destroy(world.tiles[4]);
    const auto work = world.counted([&] { CHECK(world.rows() == world.tiles_at({5})); });
    CHECK(work.rebuilds == 0);
    CHECK(work.rechecks == 4);

    world.registry.remove<Hidden>(world.tiles[3]);
    CHECK(world.rows() == world.tiles_at({3, 5}));
}

TEST_CASE("Held rows: a patch of a held trait costs no recheck", "[held-rows]") {
    World world;
    world.see(2);
    (void)world.rows();
    world.registry.patch<Tile>(world.tiles[2], [](Tile& tile) { tile.kind = 1; });
    const auto work = world.counted([&] { CHECK(world.rows() == world.tiles_at({2})); });
    CHECK(work.rechecks == 0);
}

TEST_CASE("Held rows: a new world, more changes than held and a new fixed entity rebuild", "[held-rows]") {
    World world(400);
    world.see(10);
    (void)world.rows();

    SECTION("a new world") {
        reset_world(world.registry);
        const auto work = world.counted([&] { CHECK(world.rows() == world.tiles_at({10})); });
        CHECK(work.rebuilds == 1);
        CHECK(work.rechecks == 0);
    }

    SECTION("more changes than the reader holds") {
        for (std::size_t tile = 0; tile < world.tiles.size(); ++tile) {
            world.see(tile);
        }
        const auto work = world.counted([&] { CHECK(world.rows() == world.tiles); });
        CHECK(work.rebuilds == 1);
        CHECK(work.rechecks == 0);
    }

    SECTION("a new fixed entity") {
        world.seen().add(world.rival, world.tiles[20], SeenRow{});
        const auto work = world.counted([&] {
            CHECK(world.held.rows(world.registry, world.rival, "Draw") == world.tiles_at({20}));
        });
        CHECK(work.rebuilds == 1);
    }
}

TEST_CASE("Held rows: the fixed entity may hold the to end", "[held-rows]") {
    World world;
    HeldRows<SeenRow, FixedEnd::To, entt::exclude_t<>, Viewer> viewers;
    world.seen().add(world.rival, world.tiles[0], SeenRow{});
    world.seen().add(world.player, world.tiles[0], SeenRow{});
    CHECK(viewers.rows(world.registry, world.tiles[0], "Viewers") ==
          std::vector<entt::entity>{world.player, world.rival});
    world.seen().erase(world.player, world.tiles[0]);
    CHECK(viewers.rows(world.registry, world.tiles[0], "Viewers") ==
          std::vector<entt::entity>{world.rival});
}

TEST_CASE("Held rows: a check build fails on rows that disagree with a fresh computation", "[held-rows]") {
    const CheckBuild check;
    ChangeFeeds elsewhere;
    World world;
    world.see(1);
    (void)world.rows();
    // A row no feed of the registry sees.
    world.seen().attach(elsewhere, elsewhere.add_slot());
    world.see(6);
    try {
        (void)world.rows();
        FAIL("the check passed");
    } catch (const IncrementalCheckFailure& failure) {
        const std::string message = failure.what();
        CHECK(message.find("held rows of Draw") != std::string::npos);
        CHECK(message.find(keep_row_name(world.tiles[6])) != std::string::npos);
    }
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity)
