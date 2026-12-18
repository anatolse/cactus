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

namespace game = cactus_gen::perf_shape_rectangles;

constexpr int kSize           = 5000;
constexpr std::uint64_t kRows = kSize;

struct World {
    entt::registry registry;

    explicit World(int size) {
        cactus_perf::load_sized(registry, [&](entt::registry& reg) {
            reg.get<game::Board>(cactus_gen::detail::generated_named_slots().perf_shape_rectangles.Field).size = size;
        });
        tick();
    }

    void tick() {
        cactus_headless_test::drive_frame(registry);
    }
};

}  // namespace

TEST_CASE("perf: a rectangle-only program never enters the line renderer", "[perf][drawing-rule][shapes]") {
    World world(kSize);
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    // DrawShapes is the only renderer that can draw.
    CHECK(work.drawing_passes == 1);
    CHECK(work.drawing_rows == kRows);
    CHECK(work.drawing_quads == kRows);
    CHECK(work.drawing_shader_loads == 0);
}

TEST_CASE("perf: rectangles from the shapes module stay within their frame time", "[perf][drawing-rule][shapes][time]") {
    cactus_perf::skip_unless_timed();
    World world(kSize);
    BENCHMARK("rectangles, 5000 boxes") {
        world.tick();
    };
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
