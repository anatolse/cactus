// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/drawing_rule_draws.hpp"
#include "perf_benchmark_support.hpp"

#include <catch2/benchmark/catch_benchmark.hpp>

namespace {

namespace game    = cactus_gen::perf_maintained_rows;
namespace backend = cactus::runtime::entt_backend;

constexpr int kSize       = 85;
constexpr int kDoubleSize = 120;  // about twice the tiles of kSize

// Every kSeenStride-th tile is seen, every kMarkedStride-th one marked.
constexpr std::size_t kSeenStride   = 11;
constexpr std::size_t kMarkedStride = 7;

// Limits at kSize. Work counts are exact; times are O3 measurements x 1.5.
constexpr cactus_perf::TimeLimits kTimes{.base_ms = 0.35, .growth = 3.0};

struct World {
    entt::registry registry;
    std::vector<entt::entity> tiles;
    std::size_t seen         = 0;
    std::size_t marked_gold  = 0;

    explicit World(int size) {
        const auto& slots = cactus_gen::detail::generated_named_slots().perf_maintained_rows;
        cactus_perf::load_sized(registry, [&](entt::registry& reg) { reg.get<game::Board>(slots.Field).size = size; });
        tiles        = cactus_perf::oldest_first<game::Tile>(registry);
        auto& seen_rows   = backend::relation_store<game::Seen>(registry);
        auto& marked_rows = backend::relation_store<game::Marked>(registry);
        for (std::size_t i = 0; i < tiles.size(); ++i) {
            if (i % kSeenStride == 3) {
                seen_rows.add(slots.Player, tiles[i], game::Seen{});
                ++seen;
            }
            if (i % kMarkedStride == 2) {
                marked_rows.add(slots.Player, tiles[i], game::Marked{});
                marked_gold += registry.get<game::Tile>(tiles[i]).kind == game::Kind::Gold ? 1U : 0U;
            }
            // Rows from another viewer must not be visited.
            if (i % kSeenStride == 5) {
                seen_rows.add(slots.Rival, tiles[i], game::Seen{});
            }
        }
        tick();
        tick();
    }

    void tick() {
        cactus_headless_test::drive_frame(registry);
    }
};

}  // namespace

TEST_CASE("perf: a still board draws and counts only the held rows, with no ordering", "[perf][maintained-rows]") {
    World world(kSize);
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    INFO("seen " << world.seen << ", tiles " << world.tiles.size());
    CHECK(work.orderings == 0);
    CHECK(work.maintained_row_updates == 0);
    CHECK(work.drawing_rows == world.tiles.size() + world.seen);
    CHECK(work.domain_rows == world.tiles.size() / kMarkedStride + (world.tiles.size() % kMarkedStride > 2 ? 1U : 0U));
    CHECK(work.handler_rows >= world.marked_gold);
    CHECK(cactus_headless_test::drawing_rule_rows("DrawSeen") == static_cast<int>(world.seen));
    CHECK(cactus_headless_test::drawing_rule_rows("DrawBoard") == static_cast<int>(world.tiles.size()));
}

TEST_CASE("perf: one tile seen costs one row update and no ordering", "[perf][maintained-rows]") {
    World world(kSize);
    const auto& slots = cactus_gen::detail::generated_named_slots().perf_maintained_rows;
    backend::relation_store<game::Seen>(world.registry).add(slots.Player, world.tiles[1], game::Seen{});
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    CHECK(work.maintained_row_updates == 1);
    CHECK(work.orderings == 0);
    CHECK(cactus_headless_test::drawing_rule_rows("DrawSeen") == static_cast<int>(world.seen) + 1);
}

TEST_CASE("perf: held rows stay within their frame time", "[perf][maintained-rows][time]") {
    cactus_perf::skip_unless_timed();
    World base(kSize);
    World twice(kDoubleSize);
    cactus_perf::require_frame_times([&] { base.tick(); }, [&] { twice.tick(); }, kTimes);
    BENCHMARK("held rows frame, 85x85") {
        base.tick();
    };
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
