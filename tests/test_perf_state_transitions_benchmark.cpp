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

namespace game    = cactus_gen::perf_state_transitions;
namespace backend = cactus::runtime::entt_backend;

constexpr int kSize       = 100;
constexpr int kDoubleSize = 141;  // about twice the cells of kSize

// Times are O3 measurements x 1.5.
constexpr cactus_perf::TimeLimits kTimes{.base_ms = 0.15, .growth = 2.8};

struct World {
    entt::registry registry;

    explicit World(int size) {
        const auto& slots = cactus_gen::detail::generated_named_slots().perf_state_transitions;
        cactus_perf::load_sized(registry, [&](entt::registry& reg) { reg.get<game::Board>(slots.Field).size = size; });
        tick();
        tick();
    }

    void tick() {
        cactus_headless_test::drive_frame(registry);
    }

    [[nodiscard]] entt::entity some_unit() {
        const auto units = registry.view<game::Unit>();
        REQUIRE(units.begin() != units.end());
        return *units.begin();
    }
};

}  // namespace

TEST_CASE("perf: a frame with no transition rebuilds no index", "[perf][state-transitions]") {
    World world(kSize);
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    CHECK(work.index_rebuilds == 0);
    CHECK(work.keep_runs == 0);
}

TEST_CASE("perf: one transition marks only the unit it moves", "[perf][state-transitions]") {
    World world(kSize);
    const auto unit = world.some_unit();
    backend::generated_inject_external_event(game::AskEvent{.unit = unit});
    const auto work = cactus_perf::work_of([&] {
        world.tick();
        world.tick();
    });
    CHECK(work.index_rebuilds == 0);
    CHECK(world.registry.all_of<game::Order::Chase>(unit));
    CHECK_FALSE(world.registry.all_of<game::Waiting>(unit));
}

TEST_CASE("perf: a frame with no transition stays within its frame time", "[perf][state-transitions][time]") {
    cactus_perf::skip_unless_timed();
    World base(kSize);
    World twice(kDoubleSize);
    cactus_perf::require_frame_times([&] { base.tick(); }, [&] { twice.tick(); }, kTimes);
    BENCHMARK("state transitions frame, 100x100") {
        base.tick();
    };
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
