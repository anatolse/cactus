// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#ifndef CACTUS_INCREMENTAL_CHECK
#error "this test runs every skipped or narrowed handler in check mode"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <tuple>
#include <utility>

namespace {

namespace game    = cactus_gen::incremental_phase_handlers;
namespace backend = cactus::runtime::entt_backend;

// Each tile by place: its texture and glow; each column by x: its texture.
struct Picture {
    std::map<std::pair<int, int>, std::tuple<int, int>> tiles;
    std::map<int, int> columns;

    friend bool operator==(const Picture&, const Picture&) = default;
};

// Paint and Highlight on the marked tile, and ShowColumn on its column.
constexpr std::uint64_t kChainRows = 3;

struct World {
    entt::registry registry;
    bool incremental = true;

    explicit World(bool incremental_handlers) : incremental(incremental_handlers) {
        in_mode([&] { cactus_headless_test::init_and_load(registry); });
        tick();
    }

    void in_mode(const std::function<void()>& step) {
        auto& enabled      = backend::incremental_runs_enabled();
        const bool before  = enabled;
        enabled            = incremental;
        step();
        enabled = before;
    }

    // One frame; returns the handler rows it ran.
    std::uint64_t tick() {
        const auto before = backend::perf_counters().handler_rows;
        in_mode([&] { cactus_headless_test::drive_frame(registry); });
        return backend::perf_counters().handler_rows - before;
    }

    entt::entity tile(int x, int y) {
        for (const auto [entity, value] : registry.view<game::Tile>().each()) {
            if (value.x == x && value.y == y) {
                return entity;
            }
        }
        FAIL("no tile at " << x << ", " << y);
        return entt::null;
    }

    Picture picture() {
        Picture result;
        for (const auto [entity, value, glow] : registry.view<game::Tile, game::Glow>().each()) {
            result.tiles.emplace(std::pair{value.x, value.y}, std::tuple{value.texture, glow.level});
        }
        for (const auto [entity, column] : registry.view<game::Column>().each()) {
            result.columns.emplace(column.x, column.texture);
        }
        return result;
    }
};

// The same steps in a world whose handlers run incrementally and one whose handlers always run whole.
struct Twins {
    World incremental{true};
    World full{false};

    // Runs `change` on each world, then one frame; returns the incremental world's handler rows.
    std::uint64_t step(const std::function<void(World&)>& change) {
        change(full);
        full.tick();
        change(incremental);
        const auto rows = incremental.tick();
        CHECK(incremental.picture() == full.picture());
        return rows;
    }

    std::uint64_t tick() {
        return step([](World&) {});
    }
};

void patch_kind(World& world, int x, int y, int kind) {
    world.registry.patch<game::Tile>(world.tile(x, y), [&](game::Tile& value) { value.kind = kind; });
}

}  // namespace

TEST_CASE("incremental phase handlers: nothing changed runs only the overwrite chain", "[incremental-phase-handlers]") {
    Twins twins;
    twins.tick();
    CHECK(twins.tick() == kChainRows);
    CHECK(twins.incremental.picture().tiles.at({1, 1}) == std::tuple{99, 0});
    CHECK(twins.incremental.picture().columns.at(1) == 1);
}

TEST_CASE("incremental phase handlers: a host patch runs the patched tile", "[incremental-phase-handlers]") {
    Twins twins;
    twins.tick();
    // Paint, Brighten and ShowColumn's column 2.
    CHECK(twins.step([](World& world) { patch_kind(world, 2, 0, 4); }) == kChainRows + 3);
    CHECK(twins.incremental.picture().tiles.at({2, 0}) == std::tuple{41, 8});
    CHECK(twins.incremental.picture().columns.at(2) == 41);
}

TEST_CASE("incremental phase handlers: a new tile runs once it exists", "[incremental-phase-handlers]") {
    Twins twins;
    twins.tick();
    const auto rows = twins.step([](World& world) {
        (void)world;
        backend::generated_inject_external_event(game::PlantEvent{.x = 0, .y = 4});
    });
    // Paint, Brighten and ShowColumn's column 0.
    CHECK(rows == kChainRows + 3);
    CHECK(twins.incremental.picture().tiles.at({0, 4}) == std::tuple{1, 0});
}

TEST_CASE("incremental phase handlers: an event handler's write runs the written tile", "[incremental-phase-handlers]") {
    Twins twins;
    twins.tick();
    const auto rows = twins.step([](World& world) {
        backend::generated_inject_external_event(game::BumpEvent{.tile = world.tile(3, 2), .kind = 7});
    });
    CHECK(rows == kChainRows + 3);
    CHECK(twins.incremental.picture().tiles.at({3, 2}) == std::tuple{71, 14});
}

TEST_CASE("incremental phase handlers: a write through a trait match runs the written tile",
          "[incremental-phase-handlers]") {
    Twins twins;
    twins.tick();
    const auto rows = twins.step([](World& world) {
        backend::generated_inject_external_event(game::KickEvent{.tile = world.tile(5, 1), .kind = 3});
    });
    CHECK(rows == kChainRows + 3);
    CHECK(twins.incremental.picture().tiles.at({5, 1}) == std::tuple{31, 6});
}

TEST_CASE("incremental phase handlers: a closed when: gate keeps changes for its next run",
          "[incremental-phase-handlers]") {
    Twins twins;
    twins.tick();
    const auto set_gate = [](bool open) {
        return [open](World& world) {
            world.registry.patch<game::Gate>(cactus_gen::detail::generated_named_slots().incremental_phase_handlers.Switch,
                                             [&](game::Gate& gate) { gate.open = open; });
        };
    };
    twins.step(set_gate(false));
    // Paint and ShowColumn run; Brighten is closed.
    CHECK(twins.step([](World& world) { patch_kind(world, 0, 3, 2); }) == kChainRows + 2);
    CHECK(std::get<1>(twins.incremental.picture().tiles.at({0, 3})) == 0);
    // Brighten runs the tile that changed while it was closed.
    CHECK(twins.step(set_gate(true)) == kChainRows + 1);
    CHECK(std::get<1>(twins.incremental.picture().tiles.at({0, 3})) == 4);
}

TEST_CASE("incremental phase handlers: tiles leaving a selection", "[incremental-phase-handlers]") {
    Twins twins;
    twins.tick();
    const auto first_of_column = twins.incremental.tile(2, 0);
    // ShowColumn shows the next tile of column 2.
    const auto rows = twins.step([](World& world) {
        backend::generated_inject_external_event(game::ClearEvent{.tile = world.tile(2, 0)});
    });
    CHECK_FALSE(twins.incremental.registry.valid(first_of_column));
    CHECK(rows == kChainRows + 1);
    twins.step([](World& world) { patch_kind(world, 2, 1, 6); });
    CHECK(twins.incremental.picture().columns.at(2) == 61);
    // Paint repaints the unmarked tile once, and ShowColumn its column.
    CHECK(twins.step([](World& world) {
        backend::generated_inject_external_event(game::UnmarkEvent{.tile = world.tile(1, 1)});
    }) == 2);
    CHECK(twins.incremental.picture().tiles.at({1, 1}) == std::tuple{1, 0});
    CHECK(twins.tick() == 0);
}

TEST_CASE("incremental phase handlers: a tile joining a selection by a trait the rule only tests",
          "[incremental-phase-handlers]") {
    Twins twins;
    twins.tick();
    // Highlight runs the new member, then ShowColumn its column.
    CHECK(twins.step([](World& world) {
        backend::generated_inject_external_event(game::MarkEvent{.tile = world.tile(5, 2)});
    }) == kChainRows + 2);
    CHECK(twins.incremental.picture().tiles.at({5, 2}) == std::tuple{99, 0});
}

TEST_CASE("incremental phase handlers: check mode names a direct host write before any handler runs",
          "[incremental-phase-handlers][change-feeds]") {
    World world(true);
    const auto tile = world.tile(2, 2);
    world.registry.get<game::Tile>(tile).kind = 3;
    const auto rows = backend::perf_counters().handler_rows;
    CHECK_THROWS_WITH(world.tick(),
                      Catch::Matchers::ContainsSubstring("incremental_phase_handlers.Tile.kind") &&
                          Catch::Matchers::ContainsSubstring(backend::keep_row_name(tile)) &&
                          Catch::Matchers::ContainsSubstring("no announced write"));
    CHECK(backend::perf_counters().handler_rows == rows);
}

TEST_CASE("incremental phase handlers: check mode names a write that bypassed the change tracking",
          "[incremental-phase-handlers]") {
    World world(true);
    world.tick();
    // A host write without `registry.patch` reports no change, so Paint skips the tile.
    // Without the host-write check, the write reaches the handler check.
    const auto host_check = std::exchange(backend::host_write_check(), nullptr);
    world.registry.get<game::Tile>(world.tile(2, 2)).kind = 3;
    CHECK_THROWS_WITH(world.tick(),
                      Catch::Matchers::ContainsSubstring("rule incremental_phase_handlers.Paint") &&
                          Catch::Matchers::ContainsSubstring("field Tile.texture"));
    backend::host_write_check() = host_check;
}

TEST_CASE("incremental phase handlers: a restored world runs every handler whole", "[incremental-phase-handlers]") {
    Twins twins;
    twins.step([](World& world) { patch_kind(world, 3, 3, 5); });
    const auto incremental_save = backend::generated_capture_world_snapshot(twins.incremental.registry);
    const auto full_save        = backend::generated_capture_world_snapshot(twins.full.registry);
    twins.step([](World& world) { patch_kind(world, 3, 3, 9); });
    REQUIRE(backend::generated_restore_world(twins.incremental.registry, incremental_save).ok);
    REQUIRE(backend::generated_restore_world(twins.full.registry, full_save).ok);
    // Every tile in Paint and Brighten, the marked one in Highlight, and every column.
    CHECK(twins.tick() == 32 + 32 + 1 + 8);
    CHECK(twins.incremental.picture().tiles.at({3, 3}) == std::tuple{51, 10});
    CHECK(twins.incremental.picture().columns.at(3) == 1);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
