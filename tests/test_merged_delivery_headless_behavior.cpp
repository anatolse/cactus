#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

namespace {
namespace game = cactus_gen::merged_delivery;
namespace rt   = cactus::runtime::entt_backend;

int last_after(auto event) {
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);
    rt::generated_inject_external_event(event);
    rt::generated_drain_external_events(registry);
    return registry.get<game::Log>(registry.view<game::Log>().front()).last;
}
}  // namespace

TEST_CASE("Explicit order decides the last of two merged deliveries", "[commit-order]") {
    CHECK(last_after(game::MarkFirstEvent{}) == 2);
    CHECK(last_after(game::BlueFirstEvent{}) == 1);
}
