#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

namespace {
namespace game = cactus_gen::pair_spawn_order;
namespace rt   = cactus::runtime::entt_backend;

game::Log log_after(auto event) {
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);
    rt::generated_inject_external_event(event);
    rt::generated_drain_external_events(registry);
    cactus_headless_test::drive_frame(registry);
    return registry.get<game::Log>(registry.view<game::Log>().front());
}
}  // namespace

TEST_CASE("Explicit order decides what a pair rule and kept rows see first", "[commit-order]") {
    const auto coin = log_after(game::CoinFirstEvent{});
    CHECK(coin.limited == 1);
    CHECK(coin.emitted == 2);
    CHECK(coin.kept == 1);
    const auto gem = log_after(game::GemFirstEvent{});
    CHECK(gem.limited == 2);
    CHECK(gem.emitted == 1);
    CHECK(gem.kept == 2);
}
