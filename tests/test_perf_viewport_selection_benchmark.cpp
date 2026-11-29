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

namespace game = cactus_gen::perf_viewport_selection;

constexpr int kSize = 5000;
// Every tenth dot is limited to Mask.
constexpr std::uint64_t kMasked = kSize / 10;
constexpr std::uint64_t kViews  = 2;
// Each viewport tests each dot once in the drawing rule and once in the shape renderer.
constexpr std::uint64_t kSelectionsPerFrame = 2 * kViews * kSize;

struct World {
    entt::registry registry;

    explicit World(int size) {
        cactus_perf::load_sized(registry, [&](entt::registry& reg) {
            reg.get<game::Board>(cactus_gen::detail::generated_named_slots().perf_viewport_selection.Field).size = size;
        });
        tick();
    }

    void tick() {
        cactus_headless_test::drive_frame(registry);
    }
};

}  // namespace

TEST_CASE("perf: an Exclusive viewport draws only its own rows, one OnlyIn lookup per row and viewport",
          "[perf][viewport][drawing-rule]") {
    World world(kSize);
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    CHECK(work.view_selections == kSelectionsPerFrame);
    // Two drawing rules per dot: Dots and the stdlib DrawShapes.
    CHECK(work.drawing_rows == 2 * kViews * kSize);
    // Main draws the unlimited dots, Mask the limited ones.
    CHECK(work.drawing_quads == 2 * ((kSize - kMasked) + kMasked));
    CHECK(work.drawing_draw_calls == 2 * kViews);
}

TEST_CASE("perf: viewport selection over dots", "[perf][viewport][drawing-rule][time]") {
    cactus_perf::skip_unless_timed();
    World world(kSize);
    BENCHMARK("two viewports, one Exclusive, 5000 dots") {
        world.tick();
    };
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
