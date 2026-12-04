// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "perf_benchmark_support.hpp"

namespace {

namespace game = cactus_gen::perf_earlier_reader;

constexpr int kSide = 100;
constexpr auto kRows = static_cast<std::uint64_t>(kSide) * static_cast<std::uint64_t>(kSide);

struct World {
    entt::registry registry;

    explicit World(int side) {
        cactus_perf::load_sized(registry, [&](entt::registry& reg) {
            reg.get<game::Board>(cactus_gen::detail::generated_named_slots().perf_earlier_reader.Field).size = side;
        });
        tick();
    }

    void tick() {
        cactus_headless_test::drive_frame(registry);
    }
};

}  // namespace

TEST_CASE("perf: a projection read in an earlier phase is reset and projected once per frame",
          "[perf][projection-lifetime]") {
    World world(kSide);
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    CHECK(work.projections == kRows);
    CHECK(work.projection_resets == kRows);
    const auto last = cactus_perf::oldest_first<game::Out>(world.registry).back();
    CHECK(world.registry.get<game::Out>(last).sum == static_cast<float>(kRows));
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
