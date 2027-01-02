// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/fake_raylib.hpp"
#include "perf_benchmark_support.hpp"

#include <catch2/benchmark/catch_benchmark.hpp>

namespace {

namespace game = cactus_gen::perf_ui_frame;

constexpr int kItems = 100;
// The root and its items; each gets DesiredSize, SiblingOffset, and ComputedLayout twice: its draw
// order, then its bounds.
constexpr auto kNodes = static_cast<std::uint64_t>(kItems) + 1;

constexpr int kLongStack = 800;
constexpr cactus_perf::TimeLimits kLongStackTimes{.base_ms = 4.0, .growth = 2.8};

struct World {
    entt::registry registry;

    explicit World(int items) {
        cactus_raylib_fake::reset();
        cactus_raylib_fake::set_window_ready(true);
        cactus_raylib_fake::set_screen_size(640, 360);
        cactus_perf::load_sized(registry, [&](entt::registry& reg) {
            reg.get<game::Board>(cactus_gen::detail::generated_named_slots().perf_ui_frame.Field).size = items;
        });
        tick();
    }

    void tick() {
        cactus_headless_test::drive_frame(registry);
    }
};

}  // namespace

TEST_CASE("perf: a Standard UI frame measures and arranges each node once", "[perf][projection-lifetime][ui]") {
    World world(kItems);
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    INFO("projections " << work.projections << ", resets " << work.projection_resets);
    CHECK(work.projections <= 4 * kNodes);
    CHECK(work.projection_resets <= 3 * kNodes);
}

TEST_CASE("perf: a long stack tests each child a constant number of times", "[perf][ui]") {
    for (const int items : {kItems, kLongStack}) {
        World world(items);
        const auto work = cactus_perf::work_of([&] { world.tick(); });
        INFO(items << " items, candidates " << work.candidates << ", index visits " << work.index_visits);
        CHECK(work.candidates <= 4 * (static_cast<std::uint64_t>(items) + 1));
        CHECK(work.index_visits == 0);
    }
}

TEST_CASE("perf: the time of a stack grows with its length", "[perf][ui][time]") {
    cactus_perf::skip_unless_timed();
    World base(kLongStack);
    World twice(2 * kLongStack);
    cactus_perf::require_frame_times([&] { base.tick(); }, [&] { twice.tick(); }, kLongStackTimes);
    BENCHMARK("UI frame, a stack of 800 nodes") {
        base.tick();
    };
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
