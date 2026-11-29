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

namespace game = cactus_gen::perf_viewport_plain;

constexpr int kSize                 = 5000;
constexpr std::uint64_t kViews      = 2;

struct World {
    entt::registry registry;

    explicit World(int size) {
        cactus_perf::load_sized(registry, [&](entt::registry& reg) {
            reg.get<game::Board>(cactus_gen::detail::generated_named_slots().perf_viewport_plain.Field).size = size;
        });
        tick();
    }

    void tick() {
        cactus_headless_test::drive_frame(registry);
    }
};

}  // namespace

TEST_CASE("perf: with no OnlyIn and no Exclusive, no renderer tests what a viewport draws",
          "[perf][viewport][drawing-rule]") {
    World world(kSize);
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    CHECK(work.view_selections == 0);
    // Two drawing rules per dot: Dots and the stdlib DrawShapes.
    CHECK(work.drawing_rows == 2 * kViews * kSize);
    CHECK(work.drawing_quads == 2 * kViews * kSize);
}

TEST_CASE("perf: two viewports without selection over dots", "[perf][viewport][drawing-rule][time]") {
    cactus_perf::skip_unless_timed();
    World world(kSize);
    BENCHMARK("two viewports, 5000 dots") {
        world.tick();
    };
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
