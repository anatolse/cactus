// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "perf_benchmark_support.hpp"

#include <catch2/benchmark/catch_benchmark.hpp>

#include <algorithm>

namespace {

namespace game = cactus_gen::perf_ranged_keep;

constexpr int kMovers = 16384;
constexpr int kMoving = 256;
constexpr cactus_perf::TimeLimits kTimes{.base_ms = 0.45, .growth = 3.0};

struct World {
    entt::registry registry;

    explicit World(int movers, int moving) {
        cactus_perf::load_sized(registry, [&](entt::registry& reg) {
            reg.get<game::Board>(cactus_gen::detail::generated_named_slots().perf_ranged_keep.Field).size = movers;
        });
        tick();
        // The keep learns its domain's size from a first small change.
        board().moving = std::min(moving, 1);
        tick();
        board().moving = moving;
    }

    game::Board& board() {
        return registry.get<game::Board>(cactus_gen::detail::generated_named_slots().perf_ranged_keep.Field);
    }

    void tick() {
        cactus_headless_test::drive_frame(registry);
    }

    [[nodiscard]] bool places_follow() {
        return std::ranges::all_of(registry.view<game::Mover>(), [&](entt::entity mover) {
            const auto* place = registry.try_get<game::Place>(mover);
            return place != nullptr && place->x == registry.get<game::Mover>(mover).x;
        });
    }
};

}  // namespace

TEST_CASE("perf: a ranged keep evaluates nothing on a still tick", "[perf][ranged-keep]") {
    World world(kMovers, 0);
    REQUIRE(world.registry.view<game::Place>().size() == static_cast<std::size_t>(kMovers));
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    CHECK(work.keep_runs == 0);
    CHECK(work.candidates == 0);
    CHECK(work.commands == 0);
}

TEST_CASE("perf: a ranged keep evaluates only the recipients that changed", "[perf][ranged-keep]") {
    World world(kMovers, kMoving);
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    CHECK(world.places_follow());
    CHECK(work.keep_runs == 1);
    CHECK(work.candidates <= static_cast<std::uint64_t>(kMoving));
    CHECK(work.commands == 1);
}

TEST_CASE("perf: a ranged keep stays within its frame time", "[perf][ranged-keep][time]") {
    cactus_perf::skip_unless_timed();
    World base(kMovers, kMoving);
    World twice(2 * kMovers, 2 * kMoving);
    cactus_perf::require_frame_times([&] { base.tick(); }, [&] { twice.tick(); }, kTimes);
    BENCHMARK("ranged keep frame, 16384 movers of which 256 step") {
        base.tick();
    };
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
