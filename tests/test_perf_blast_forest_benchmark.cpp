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

namespace game = cactus_gen::perf_blast_forest;

constexpr int kSize       = 64;  // 4096 trees
constexpr int kDoubleSize = 90;  // about twice the trees of kSize

// Limits at kSize. Work counts are exact; times are O3 measurements x 1.5.
constexpr std::uint64_t kCandidatesPerFrame = 56;
constexpr cactus_perf::TimeLimits kTimes{.base_ms = 0.6, .growth = 3.5};

struct World {
    entt::registry registry;

    explicit World(int size) {
        const auto& slots = cactus_gen::detail::generated_named_slots().perf_blast_forest;
        cactus_perf::load_sized(registry, [&](entt::registry& reg) { reg.get<game::Forest>(slots.Ground).size = size; });
        for (int i = 0; i < cactus_perf::kWarmupFrames; ++i) {
            tick();
        }
    }

    void tick() {
        cactus_headless_test::drive_frame(registry);
    }

    [[nodiscard]] int felled() {
        int total = 0;
        for (const auto [bomb, charge] : registry.view<game::Bomb>().each()) {
            total += charge.felled;
        }
        return total;
    }
};

}  // namespace

TEST_CASE("perf: a blast tests only the trees near its bomb", "[perf][blast-forest]") {
    World world(kSize);
    const auto trees  = world.registry.view<game::Tree>().size();
    const auto felled = world.felled();
    REQUIRE(felled > 0);
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    CHECK(world.felled() > felled);
    CHECK(trees - world.registry.view<game::Tree>().size() == static_cast<std::size_t>(world.felled() - felled));
    CHECK(work.candidates <= kCandidatesPerFrame);
}

TEST_CASE("perf: blasts in a forest stay within their frame time", "[perf][blast-forest][time]") {
    cactus_perf::skip_unless_timed();
    World base(kSize);
    World twice(kDoubleSize);
    cactus_perf::require_frame_times([&] { base.tick(); }, [&] { twice.tick(); }, kTimes);
    BENCHMARK("four blasts frame, 64x64 trees") {
        base.tick();
    };
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
