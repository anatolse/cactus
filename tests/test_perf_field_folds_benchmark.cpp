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

namespace game = cactus_gen::perf_field_folds;

constexpr int kSize       = 85;
constexpr int kDoubleSize = 120;  // about twice the tiles of kSize

// Times are O3 measurements x 1.5.
constexpr cactus_perf::TimeLimits kTimes{.base_ms = 0.0012, .growth = 1.5};

struct World {
    entt::registry registry;

    explicit World(int size) {
        const auto& slots = cactus_gen::detail::generated_named_slots().perf_field_folds;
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
        for (const auto [entity, mark, link] : registry.view<game::Mark, cactus_gen::stdlib::core::Parent>().each()) {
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

TEST_CASE("perf: layered colors run no rows when nothing changed", "[perf][field-folds]") {
    World world(kSize);
    const auto owned = world.marker_of(world.tile_at(0, 2));
    const auto room  = world.marker_of(world.tile_at(0, 0));
    REQUIRE(world.registry.get<game::Mark>(owned).color.r == Catch::Approx(0.7529F).margin(0.01));
    REQUIRE(world.registry.get<game::Mark>(room).color.b == Catch::Approx(0.3765F).margin(0.01));
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    CHECK(work.handler_rows == 0);
}

TEST_CASE("perf: a change under the owner layer runs only its marker", "[perf][field-folds]") {
    World world(kSize);
    const auto tile   = world.tile_at(0, 2);
    const auto marker = world.marker_of(tile);
    const auto before = world.registry.get<game::Glow>(marker).level;
    world.set_kind(tile, 3);
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    // TileColors and OwnerColors for that marker; its color does not change, so Brightness runs nothing.
    CHECK(work.handler_rows == 2);
    CHECK(world.registry.get<game::Glow>(marker).level == before);
}

TEST_CASE("perf: a change on a bare tile runs its marker and its reader", "[perf][field-folds]") {
    World world(kSize);
    const auto tile = world.tile_at(0, 1);
    world.set_kind(tile, 3);
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    // TileColors and Brightness for that marker.
    CHECK(work.handler_rows == 2);
    CHECK(world.registry.get<game::Mark>(world.marker_of(tile)).color.r == Catch::Approx(0.3F));
}

TEST_CASE("perf: layered colors stay within their frame time", "[perf][field-folds][time]") {
    cactus_perf::skip_unless_timed();
    World base(kSize);
    World twice(kDoubleSize);
    cactus_perf::require_frame_times([&] { base.tick(); }, [&] { twice.tick(); }, kTimes);
    BENCHMARK("field folds frame, 85x85") {
        base.tick();
    };
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
