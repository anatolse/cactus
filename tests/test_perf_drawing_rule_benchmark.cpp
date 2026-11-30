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

namespace game = cactus_gen::perf_drawing_rule;

constexpr int kSize       = 5000;
constexpr int kDoubleSize = 10000;

// Limits at kSize. Work counts are exact; times are O3 measurements x 1.5.
constexpr std::uint64_t kSparkRows         = 2ULL * kSize;  // young and old sparks
constexpr std::uint64_t kSparkQuads        = kSize;         // young sparks
constexpr std::uint64_t kTiles             = 2ULL * kSize;  // moss tiles, then sand tiles
constexpr std::uint64_t kRowsPerFrame      = kSparkRows + kTiles;
constexpr std::uint64_t kQuadsPerFrame     = kSparkQuads + kTiles;
constexpr std::uint64_t kOrderingsPerFrame = 0;  // each drawing rule walks a storage already in creation order
// Row values travel as per-row data; only the board's scale is set, once per draw.
constexpr std::uint64_t kUniformsPerFrame = 1;
// Rows that share a texture keep it bound: moss once, sand once.
constexpr std::uint64_t kTexturesPerFrame = 2;
// Sparks in one draw; tiles in one draw per texture run.
constexpr std::uint64_t kDrawCallsPerFrame = 3;
constexpr cactus_perf::TimeLimits kTimes{.base_ms = 2.4, .growth = 3.0};

struct World {
    entt::registry registry;

    explicit World(int size) {
        cactus_perf::load_sized(registry, [&](entt::registry& reg) {
            reg.get<game::Board>(cactus_gen::detail::generated_named_slots().perf_drawing_rule.Field).size = size;
        });
        tick();
    }

    void tick() {
        cactus_headless_test::drive_frame(registry);
    }
};

}  // namespace

TEST_CASE("perf: a drawing rule visits only its domain's rows, draws those passing where: in one call per texture run",
          "[perf][drawing-rule]") {
    World world(kSize);
    REQUIRE(world.registry.view<game::Particle>().size() == static_cast<std::size_t>(3 * kSize));
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    CHECK(work.drawing_rows == kRowsPerFrame);
    CHECK(work.drawing_quads == kQuadsPerFrame);
    CHECK(work.drawing_uniforms == kUniformsPerFrame);
    CHECK(work.drawing_textures == kTexturesPerFrame);
    CHECK(work.drawing_draw_calls == kDrawCallsPerFrame);
    CHECK(work.orderings == kOrderingsPerFrame);
}

TEST_CASE("perf: a drawing rule stays within its frame time", "[perf][drawing-rule][time]") {
    cactus_perf::skip_unless_timed();
    World base(kSize);
    World twice(kDoubleSize);
    cactus_perf::require_frame_times([&] { base.tick(); }, [&] { twice.tick(); }, kTimes);
    BENCHMARK("drawing rule frame, 5000 per kind") {
        base.tick();
    };
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
