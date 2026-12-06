// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "perf_benchmark_support.hpp"

#include <catch2/benchmark/catch_benchmark.hpp>

#include <cstdint>

namespace {

namespace game = cactus_gen::perf_incremental_tick;

constexpr int kSize       = 85;
constexpr int kDoubleSize = 120;  // about twice the tiles of kSize

// At kSize: tiles whose index is a multiple of 900 are marked; four markers; a hundred timers.
constexpr std::uint64_t kMarked  = 9;
constexpr std::uint64_t kMarkers = 4;
constexpr std::uint64_t kTimers  = 100;
// Every frame: the timers, and the overwrite chain's marked tiles in Paint, Highlight and CopyDown.
constexpr std::uint64_t kSteadyRows = kTimers + (3 * kMarked);

// Times are O3 measurements x 1.5.
constexpr cactus_perf::TimeLimits kTimes{.base_ms = 0.5, .growth = 2.0};

struct World {
    entt::registry registry;

    explicit World(int size) {
        const auto& slots = cactus_gen::detail::generated_named_slots().perf_incremental_tick;
        cactus_perf::load_sized(registry, [&](entt::registry& reg) { reg.get<game::Board>(slots.Field).size = size; });
        tick();
        tick();
    }

    void tick() {
        cactus_headless_test::drive_frame(registry);
    }

    [[nodiscard]] entt::entity tile_at(int x, int y) {
        for (const auto [entity, tile] : registry.view<game::Tile>().each()) {
            if (tile.x == x && tile.y == y) {
                return entity;
            }
        }
        FAIL("no tile at " << x << ", " << y);
        return entt::null;
    }

    [[nodiscard]] int base_texture_at(int x, int y) {
        for (const auto [entity, base] : registry.view<game::Base>().each()) {
            if (base.x == x && base.y == y) {
                return base.texture;
            }
        }
        FAIL("no base at " << x << ", " << y);
        return -1;
    }
};

}  // namespace

TEST_CASE("perf: appearance rules whose inputs did not change run no rows", "[perf][incremental-tick]") {
    World world(kSize);
    REQUIRE(world.base_texture_at(1, 0) == 1);
    REQUIRE(world.base_texture_at(0, 0) == 99);
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    CHECK(work.handler_rows == kSteadyRows);
    CHECK(world.base_texture_at(1, 0) == 1);
    CHECK(world.base_texture_at(0, 0) == 99);
}

TEST_CASE("perf: one changed tile runs its own rows", "[perf][incremental-tick]") {
    World world(kSize);
    const auto tile = world.tile_at(1, 0);
    world.registry.patch<game::Tile>(tile, [](game::Tile& value) { value.kind = 5; });
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    CHECK(world.registry.get<game::Tile>(tile).texture == 51);
    CHECK(world.base_texture_at(1, 0) == 51);
    // Paint runs the tile, CopyDown its pair, and Watch, which reads every tile's kind, all its rows.
    CHECK(work.handler_rows == kSteadyRows + 1 + 1 + kMarkers);
}

TEST_CASE("perf: unchanged appearance rules stay within their frame time", "[perf][incremental-tick][time]") {
    cactus_perf::skip_unless_timed();
    World base(kSize);
    World twice(kDoubleSize);
    cactus_perf::require_frame_times([&] { base.tick(); }, [&] { twice.tick(); }, kTimes);
    BENCHMARK("incremental tick frame, 85x85") {
        base.tick();
    };
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
