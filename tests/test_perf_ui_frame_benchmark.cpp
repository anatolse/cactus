// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/fake_raylib.hpp"
#include "perf_benchmark_support.hpp"

namespace {

namespace game = cactus_gen::perf_ui_frame;

constexpr int kItems = 100;
// The root and its items; measurement projects DesiredSize and arrangement ComputedLayout onto each.
constexpr auto kNodes = static_cast<std::uint64_t>(kItems) + 1;

struct World {
    entt::registry registry;

    explicit World(int items) {
        cactus_raylib_fake::reset();
        cactus_raylib_fake::set_window_ready(true);
        cactus_raylib_fake::set_screen_size(640, 360);
        cactus_perf::load_sized(registry, [&](entt::registry& reg) {
            reg.get<game::Board>(cactus_gen::detail::generated_named_slots().perf_ui_frame.Field).size = items;
        });
        tick();
    }

    void tick() {
        cactus_headless_test::drive_frame(registry);
    }
};

}  // namespace

TEST_CASE("perf: a Standard UI frame measures and arranges each node once", "[perf][projection-lifetime][ui]") {
    World world(kItems);
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    INFO("projections " << work.projections << ", resets " << work.projection_resets);
    CHECK(work.projections <= 2 * kNodes);
    CHECK(work.projection_resets <= 2 * kNodes);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
