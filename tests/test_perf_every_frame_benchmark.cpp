// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "perf_benchmark_support.hpp"

namespace {

namespace game = cactus_gen::perf_every_frame;

constexpr int kSize       = 4096;
constexpr int kDoubleSize = 8192;

// Times are O3 measurements x 1.5.
constexpr cactus_perf::TimeLimits kTimes{.base_ms = 3.6, .growth = 2.5};

struct World {
    entt::registry registry;

    explicit World(int size) {
        const auto& slots = cactus_gen::detail::generated_named_slots().perf_every_frame;
        cactus_perf::load_sized(registry, [&](entt::registry& reg) { reg.get<game::Board>(slots.Field).size = size; });
        tick();
        tick();
    }

    void tick() {
        cactus_headless_test::drive_frame(registry);
    }
};

}  // namespace

TEST_CASE("perf: a field written every frame marks no key for a full reader", "[perf][every-frame]") {
    World world(kSize);
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    CHECK(work.change_keys == 0);
}

TEST_CASE("perf: frame time of a field written every frame", "[perf][every-frame][time]") {
    cactus_perf::skip_unless_timed();
    World base(kSize);
    World doubled(kDoubleSize);
    cactus_perf::require_frame_times([&] { base.tick(); }, [&] { doubled.tick(); }, kTimes);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
