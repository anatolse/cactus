// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

namespace game = cactus_gen::singleton_extern;
namespace core = cactus_gen::stdlib::core;

void game::Native::on(const core::TickPhase& /*trigger*/,
                      entt::entity /*entity*/,
                      game::Log& log,
                      const Capabilities<core::TickPhase>& capabilities) {
    const auto& slots = cactus_gen::detail::generated_named_slots().singleton_extern;
    ++log.step;
    if (log.step == 1) {
        capabilities.add<game::Terrain>(slots.Other);
    }
    if (log.step == 2) {
        (void)capabilities.spawn_ground();
    }
    if (log.step == 3) {
        capabilities.add<game::Terrain>(slots.Other);
        capabilities.remove<core::Parent>(slots.First);
        capabilities.destroy(slots.Owner);
    }
    if (log.step == 4) {
        capabilities.add<game::Terrain>(slots.Other);
        capabilities.remove<game::Terrain>(slots.First);
    }
    if (log.step == 5) {
        capabilities.add<game::Terrain>(slots.First);
        capabilities.add<core::Parent>(slots.Other, {.parent = slots.Recorder});
        capabilities.destroy(slots.Other);
    }
    if (log.step == 6) {
        const auto crate = capabilities.spawn_crate();
        capabilities.add<core::Parent>(slots.First, {.parent = crate});
        capabilities.destroy(crate);
        capabilities.add<game::Terrain>(slots.Recorder);
    }
}

TEST_CASE("an extern rule's commands can't make a second carrier", "[runtime][single-traits]") {
    entt::registry registry;
    cactus::runtime::entt_backend::clear_runtime_faults();
    cactus_headless_test::init_and_load(registry);
    const auto& slots = cactus_gen::detail::generated_named_slots().singleton_extern;
    const auto frame  = [&](std::size_t faults) {
        cactus_headless_test::drive_frame(registry);
        CHECK(registry.view<game::Terrain>().size() == 1);
        CHECK(cactus::runtime::entt_backend::runtime_fault_count() == faults);
    };

    frame(1);
    CHECK_FALSE(registry.all_of<game::Terrain>(slots.Other));
    frame(2);
    frame(3);
    REQUIRE(registry.valid(slots.First));
    CHECK(registry.all_of<game::Terrain>(slots.First));
    frame(3);
    CHECK(registry.all_of<game::Terrain>(slots.Other));
    frame(3);
    CHECK(registry.all_of<game::Terrain>(slots.First));
    frame(3);
    CHECK_FALSE(registry.valid(slots.First));
    CHECK(registry.all_of<game::Terrain>(slots.Recorder));
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
