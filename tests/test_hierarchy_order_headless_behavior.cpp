#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <iostream>

namespace {
namespace game = cactus_gen::hierarchy_order;
namespace rt   = cactus::runtime::entt_backend;

bool survives(auto event) {
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);
    const auto child = registry.view<game::Child>().front();
    using Parent     = cactus_gen::stdlib::core::Parent;
    REQUIRE(registry.all_of<Parent>(child));
    rt::generated_inject_external_event(event);
    rt::generated_drain_external_events(registry);
    CHECK(registry.view<game::Root>().size() == 0);
    CHECK(registry.view<Parent>().size() == 0);
    return registry.valid(child);
}
}  // namespace

TEST_CASE("Explicit hierarchy order determines child survival", "[hierarchy-order]") {
    CHECK(survives(game::SaveChildEvent{}));
    CHECK(survives(game::SaveOwnEvent{}));
    CHECK_FALSE(survives(game::DropChildEvent{}));
    CHECK_FALSE(survives(game::DropOwnEvent{}));
}

TEST_CASE("Ordered detach and destroy on fresh forests", "[.hierarchy-perf]") {
    constexpr int samples = 1000;
    int survivors         = 0;
    const auto start      = std::chrono::steady_clock::now();
    for (int i = 0; i < samples; ++i) {
        survivors += survives(game::SaveOwnEvent{}) ? 1 : 0;
    }
    const auto elapsed = std::chrono::steady_clock::now() - start;
    CHECK(survivors == samples);
    std::cout << std::chrono::duration<double, std::micro>(elapsed).count() / samples << " us per forest\n";
}
