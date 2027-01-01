// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "perf_tree_walk_world.hpp"

#include <catch2/benchmark/catch_benchmark.hpp>

#include <cstdint>

namespace {

using tree_walk_test::Shape;
using tree_walk_test::World;

constexpr int kSmall = 100;
constexpr int kLarge = 800;

constexpr cactus_perf::TimeLimits kTimes{.base_ms = 0.2, .growth = 2.6};

}  // namespace

TEST_CASE("perf: a walk up and a walk down test each child once", "[perf][tree-walk]") {
    for (const auto shape : {Shape::Wide, Shape::Chain}) {
        for (const int size : {kSmall, kLarge}) {
            World world(shape, size);
            const auto work = cactus_perf::work_of([&] { world.tick(); });
            CHECK(world.correct());
            CHECK(work.candidates <= 2 * static_cast<std::uint64_t>(size));
        }
    }
}

TEST_CASE("perf: tree walks stay within their frame time", "[perf][tree-walk][time]") {
    cactus_perf::skip_unless_timed();
    for (const auto shape : {Shape::Wide, Shape::Chain}) {
        World base(shape, kLarge);
        World twice(shape, 2 * kLarge);
        cactus_perf::require_frame_times([&] { base.tick(); }, [&] { twice.tick(); }, kTimes);
    }
    World chain(Shape::Chain, kLarge);
    BENCHMARK("tree walk frame, a chain of 800 nodes") {
        chain.tick();
    };
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
