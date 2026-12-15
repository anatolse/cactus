// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "perf_benchmark_support.hpp"

#include <catch2/benchmark/catch_benchmark.hpp>
#include <catch2/catch_approx.hpp>

namespace {

namespace game = cactus_gen::perf_origin_widening;

constexpr int kSize       = 85;
constexpr int kDoubleSize = 120;  // about twice the cells of kSize

// Times are O3 measurements x 1.5.
constexpr cactus_perf::TimeLimits kTimes{.base_ms = 0.0025, .growth = 1.5};

struct World {
    entt::registry registry;

    explicit World(int size) {
        const auto& slots = cactus_gen::detail::generated_named_slots().perf_origin_widening;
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

    [[nodiscard]] entt::entity marker_of(entt::entity tile) {
        for (const auto [entity, link] : registry.view<game::Mark, cactus_gen::stdlib::core::Parent>().each()) {
            if (link.parent == tile) {
                return entity;
            }
        }
        FAIL("no marker on the tile");
        return entt::null;
    }

    void set_kind(entt::entity tile, int kind) {
        registry.patch<game::Tile>(tile, [&](game::Tile& value) { value.kind = kind; });
    }
};

}  // namespace

TEST_CASE("perf: widened cell traits leave marker and bar layers quiet", "[perf][origin-widening]") {
    World world(kSize);
    const auto room = world.marker_of(world.tile_at(0, 0));
    REQUIRE(world.registry.get<game::Model>(room).color.b == Catch::Approx(0.3765F).margin(0.01));
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    CHECK(work.handler_rows == 0);
}

TEST_CASE("perf: a change under the room layer runs only its marker", "[perf][origin-widening]") {
    World world(kSize);
    const auto tile   = world.tile_at(0, 0);
    const auto marker = world.marker_of(tile);
    world.set_kind(tile, 3);
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    // MarkerColors and RoomMarkerColors for that marker.
    CHECK(work.handler_rows == 2);
    CHECK(world.registry.get<game::Model>(marker).color.b == Catch::Approx(0.3765F).margin(0.01));
}

TEST_CASE("perf: widened cell traits stay within their frame time", "[perf][origin-widening][time]") {
    cactus_perf::skip_unless_timed();
    World base(kSize);
    World twice(kDoubleSize);
    cactus_perf::require_frame_times([&] { base.tick(); }, [&] { twice.tick(); }, kTimes);
    BENCHMARK("origin widening frame, 85x85") {
        base.tick();
    };
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
