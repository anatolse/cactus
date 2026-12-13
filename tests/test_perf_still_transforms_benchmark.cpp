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

namespace game = cactus_gen::perf_still_transforms;
namespace tv   = cactus_gen::stdlib::transform::volume;

constexpr int kSize       = 100;
constexpr int kDoubleSize = 141;  // about twice the props of kSize

// Times are O3 measurements x 1.5.
constexpr cactus_perf::TimeLimits kTimes{.base_ms = 0.8, .growth = 3.0};

struct World {
    entt::registry registry;

    explicit World(int size) {
        const auto& slots = cactus_gen::detail::generated_named_slots().perf_still_transforms;
        cactus_perf::load_sized(registry, [&](entt::registry& reg) { reg.get<game::Board>(slots.Field).size = size; });
        tick();
        tick();
    }

    void tick() {
        cactus_headless_test::drive_frame(registry);
    }

    [[nodiscard]] entt::entity some_prop() {
        const auto props = registry.view<game::Prop>();
        REQUIRE(props.begin() != props.end());
        return *props.begin();
    }
};

}  // namespace

TEST_CASE("perf: a still world rebuilds no index and reads no transform", "[perf][still-transforms]") {
    World world(kSize);
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    CHECK(work.index_rebuilds == 0);
    // Touch reduces, so it counts candidates, not handler rows; Measure runs no prop.
    CHECK(work.handler_rows == 0);
}

TEST_CASE("perf: one moved prop is the only change the index and the reader see", "[perf][still-transforms]") {
    World world(kSize);
    const auto prop = world.some_prop();
    world.registry.patch<tv::LocalTransform>(prop, [](tv::LocalTransform& local) { local.position.y = 3.0F; });
    // Propagation moves the prop in late_tick; the next frame's tick reads it.
    const auto work = cactus_perf::work_of([&] {
        world.tick();
        world.tick();
    });
    CHECK(work.index_rebuilds == 0);
    CHECK(work.handler_rows == 1);
    CHECK(world.registry.get<game::Level>(prop).height == 3.0F);
}

TEST_CASE("perf: a still world stays within its frame time", "[perf][still-transforms][time]") {
    cactus_perf::skip_unless_timed();
    World base(kSize);
    World twice(kDoubleSize);
    cactus_perf::require_frame_times([&] { base.tick(); }, [&] { twice.tick(); }, kTimes);
    BENCHMARK("still transforms frame, 100x100") {
        base.tick();
    };
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
