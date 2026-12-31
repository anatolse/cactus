// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

TEST_CASE("a single trait's carrier leaves with the owner it has at the destroy", "[runtime][single-traits]") {
    using Terrain = cactus_gen::singleton_departure::Terrain;
    entt::registry registry;
    cactus::runtime::entt_backend::clear_runtime_faults();
    cactus_headless_test::init_and_load(registry);
    const auto& slots = cactus_gen::detail::generated_named_slots().singleton_departure;
    const auto plot   = slots.Plot;
    const auto other  = slots.Other;
    const auto third  = slots.Third;
    REQUIRE(registry.all_of<Terrain>(plot));

    // Detached before the destroy: the carrier stays, so nobody else gets the trait.
    cactus_headless_test::drive_frame(registry);
    REQUIRE(registry.valid(plot));
    CHECK(registry.all_of<Terrain>(plot));
    CHECK_FALSE(registry.all_of<Terrain>(other));
    CHECK(registry.view<Terrain>().size() == 1);
    CHECK(cactus::runtime::entt_backend::runtime_fault_count() == 1);

    // Attached before the destroy: the carrier goes with its new owner.
    cactus_headless_test::drive_frame(registry);
    CHECK_FALSE(registry.valid(plot));
    CHECK(registry.all_of<Terrain>(other));
    CHECK(registry.view<Terrain>().size() == 1);
    CHECK(cactus::runtime::entt_backend::runtime_fault_count() == 1);

    // The detach comes too late to save the carrier.
    cactus_headless_test::drive_frame(registry);
    cactus_headless_test::drive_frame(registry);
    CHECK_FALSE(registry.valid(other));
    CHECK(registry.all_of<Terrain>(third));
    CHECK(registry.view<Terrain>().size() == 1);
    CHECK(cactus::runtime::entt_backend::runtime_fault_count() == 1);

    // The carrier's owner is itself spawned in the round, below the entity that goes.
    cactus_headless_test::drive_frame(registry);
    CHECK_FALSE(registry.valid(third));
    CHECK(registry.all_of<Terrain>(slots.Heir));
    CHECK(registry.view<Terrain>().size() == 1);
    CHECK(cactus::runtime::entt_backend::runtime_fault_count() == 1);

    // Giving the trait again to the entity that this round's spawn gave it to is no second carrier.
    cactus_headless_test::drive_frame(registry);
    REQUIRE(registry.view<Terrain>().size() == 1);
    CHECK(registry.get<Terrain>(*registry.view<Terrain>().begin()).size == 9);
    CHECK(cactus::runtime::entt_backend::runtime_fault_count() == 1);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
