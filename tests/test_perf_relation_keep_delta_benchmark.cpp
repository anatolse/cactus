// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "perf_benchmark_support.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace {

namespace game = cactus_gen::perf_relation_keep_delta;

constexpr int kSize       = 10000;
constexpr int kDoubleSize = 20000;
// One new row: its from tile, and its to tile when the keep reads that end.
constexpr std::uint64_t kRowsPerLink = 2;

// Times are O3 measurements x 1.5.
constexpr cactus_perf::TimeLimits kTimes{.base_ms = 0.007, .growth = 1.5};

struct World {
    entt::registry registry;
    std::vector<entt::entity> tiles;
    std::size_t next = 0;

    explicit World(int size) {
        const auto& slots = cactus_gen::detail::generated_named_slots().perf_relation_keep_delta;
        cactus_perf::load_sized(registry, [&](entt::registry& reg) { reg.get<game::Board>(slots.Field).size = size; });
        tick();
        tiles = cactus_perf::oldest_first<game::Tile>(registry);
    }

    void tick() {
        cactus_headless_test::drive_frame(registry);
    }

    // Host code adds the next Walk row, between two tiles.
    void link() {
        const auto from = tiles[next % tiles.size()];
        const auto to   = tiles[(next + 1) % tiles.size()];
        ++next;
        cactus::runtime::entt_backend::add_relation_row(registry, from, to, game::Walk{});
    }

    void link_and_tick() {
        link();
        tick();
    }
};

}  // namespace

TEST_CASE("perf: one new walk row re-evaluates only its end tiles", "[perf][relation-keep-delta]") {
    World world(kSize);
    REQUIRE(world.registry.view<game::Linked>().empty());
    for (int frame = 0; frame < 3; ++frame) {
        world.link();
        const auto work = cactus_perf::work_of([&] { world.tick(); });
        CHECK(work.keep_runs == 1);
        CHECK(cactus_perf::unary_rows(work) <= kRowsPerLink);
    }
    CHECK(world.registry.view<game::Linked>().size() == 3);
}

TEST_CASE("perf: frame time with one new walk row per frame", "[perf][relation-keep-delta][time]") {
    cactus_perf::skip_unless_timed();
    World base(kSize);
    World doubled(kDoubleSize);
    cactus_perf::require_frame_times([&] { base.link_and_tick(); }, [&] { doubled.link_and_tick(); }, kTimes);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
