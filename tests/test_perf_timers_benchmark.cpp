// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "perf_benchmark_support.hpp"

#include <catch2/benchmark/catch_benchmark.hpp>

namespace {

namespace game = cactus_gen::perf_timers;
using Span     = cactus_gen::stdlib::time::Span;

constexpr int kSize       = 85;
constexpr int kDoubleSize = 120;  // about twice the spans of kSize

// Limits at kSize. Work counts are exact; times are O3 measurements x 1.5.
constexpr std::uint64_t kCommandsPerFrame = 0;
// The plain, expiring and repeating rules of both clocks visit their rows in creation order: they can
// destroy or emit. They walk storages already in that order, so nothing is sorted.
constexpr std::uint64_t kOrderingsPerFrame = 0;
constexpr std::size_t kBytesPerSpan        = 16;
constexpr cactus_perf::TimeLimits kTimes{.base_ms = 0.75, .growth = 2.6};

struct World {
    entt::registry registry;

    explicit World(int size) {
        cactus_perf::load_sized(registry, [&](entt::registry& reg) {
            reg.get<game::Board>(cactus_gen::detail::generated_named_slots().perf_timers.Field).size = size;
        });
        tick();
    }

    void tick() {
        cactus_headless_test::drive_frame(registry);
    }
};

}  // namespace

TEST_CASE("perf: advancing spans queues no structural work", "[perf][timers]") {
    World world(kSize);
    REQUIRE(world.registry.view<Span>().size() == static_cast<std::size_t>(kSize * kSize));
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    CHECK(work.commands <= kCommandsPerFrame);
    CHECK(work.orderings == kOrderingsPerFrame);
}

TEST_CASE("perf: fixed_tick at pace 1.0 keeps one step and the same work every frame", "[perf][timers]") {
    World world(kSize);
    const auto clock = cactus_gen::detail::generated_named_slots().stdlib.core.Clock;
    REQUIRE(world.registry.get<cactus_gen::stdlib::core::Pace>(clock).scale == 1.0F);
    for (int frame = 0; frame < 60; ++frame) {
        const auto work = cactus_perf::work_of([&] { world.tick(); });
        CHECK(work.commands <= kCommandsPerFrame);
        CHECK(work.orderings == kOrderingsPerFrame);
    }
}

TEST_CASE("perf: a span costs 16 bytes per entity", "[perf][timers]") {
    STATIC_CHECK(sizeof(Span) <= kBytesPerSpan);
}

TEST_CASE("perf: advancing spans stays within its frame time", "[perf][timers][time]") {
    cactus_perf::skip_unless_timed();
    World base(kSize);
    World twice(kDoubleSize);
    cactus_perf::require_frame_times([&] { base.tick(); }, [&] { twice.tick(); }, kTimes);
    BENCHMARK("span frame, 85x85") {
        base.tick();
    };
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
