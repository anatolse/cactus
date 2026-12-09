// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "perf_benchmark_support.hpp"

#include <cstddef>
#include <cstdint>

namespace {

namespace game = cactus_gen::perf_spawn_waves;

constexpr int kSize       = 4096;
constexpr int kDoubleSize = 8192;
constexpr int kSteppers   = 16;
// Between waves: the steppers in Move and in the keep, and the board in StartWave.
constexpr std::uint64_t kCalmRows = (2 * kSteppers) + 1;
// Two wave frames: the keep's whole run over both halves, and EndWave over the new half.
constexpr std::uint64_t kWholeWaveRows = 3 * static_cast<std::uint64_t>(kSize);

// Times are O3 measurements x 1.5.
constexpr cactus_perf::TimeLimits kTimes{.base_ms = 35.0, .growth = 2.25};

struct World {
    entt::registry registry;

    explicit World(int size) {
        cactus_perf::load_sized(registry, [&](entt::registry& reg) { reg.get<game::Board>(field()).size = size; });
        tick();
        set([](game::Board& board) { board.moving = true; });
        tick();
    }

    static entt::entity field() {
        return cactus_gen::detail::generated_named_slots().perf_spawn_waves.Field;
    }

    template <typename Change>
    void set(const Change& change) {
        registry.patch<game::Board>(field(), change);
    }

    void tick() {
        cactus_headless_test::drive_frame(registry);
    }

    // A wave's start and end: two frames each.
    void wave() {
        set([](game::Board& board) {
            board.wave = true;
            board.calm = false;
        });
        tick();
        tick();
        set([](game::Board& board) { board.calm = true; });
        tick();
        tick();
    }

    [[nodiscard]] std::size_t movers() {
        return registry.view<game::Mover>().size();
    }
};

}  // namespace

TEST_CASE("perf: a wave runs the keep whole, calm frames by changes", "[perf][spawn-waves]") {
    World world(kSize);
    REQUIRE(world.movers() == static_cast<std::size_t>(kSize));
    const auto calm = cactus_perf::work_of([&] { world.tick(); });
    CHECK(calm.keep_runs == 1);
    CHECK(cactus_perf::unary_rows(calm) <= kCalmRows);

    world.set([](game::Board& board) { board.wave = true; });
    const auto rising = cactus_perf::work_of([&] {
        world.tick();
        world.tick();
    });
    REQUIRE(world.movers() == static_cast<std::size_t>(2 * kSize));
    CHECK(cactus_perf::unary_rows(rising) >= kWholeWaveRows);

    world.set([](game::Board& board) { board.calm = true; });
    world.tick();
    world.tick();
    REQUIRE(world.movers() == static_cast<std::size_t>(kSize));
    const auto after = cactus_perf::work_of([&] { world.tick(); });
    CHECK(cactus_perf::unary_rows(after) <= kCalmRows);
}

TEST_CASE("perf: frame time of waves", "[perf][spawn-waves][time]") {
    cactus_perf::skip_unless_timed();
    World base(kSize);
    World doubled(kDoubleSize);
    cactus_perf::require_frame_times([&] { base.wave(); }, [&] { doubled.wave(); }, kTimes);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity)
