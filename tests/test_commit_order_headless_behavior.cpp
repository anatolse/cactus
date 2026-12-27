#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

namespace {
namespace game = cactus_gen::commit_order;
namespace rt   = cactus::runtime::entt_backend;

void send(entt::registry& registry, auto event) {
    cactus_headless_test::init_and_load(registry);
    rt::generated_inject_external_event(event);
    rt::generated_drain_external_events(registry);
}

// The log after the event and one frame.
game::Log log_after(auto event) {
    entt::registry registry;
    send(registry, event);
    cactus_headless_test::drive_frame(registry);
    return registry.get<game::Log>(registry.view<game::Log>().front());
}
}  // namespace

TEST_CASE("Explicit order decides which row comes first", "[commit-order]") {
    CHECK(log_after(game::RowsForwardEvent{}).first_row == 1);
    CHECK(log_after(game::RowsBackwardEvent{}).first_row == 2);
}

TEST_CASE("Explicit order decides whether a row finds its end trait", "[commit-order]") {
    const auto rows = [](auto event) {
        entt::registry registry;
        send(registry, event);
        CHECK(registry.view<game::Node>().size() == 3);
        return rt::relation_store<game::Near>(registry).size();
    };
    CHECK(rows(game::NodeFirstEvent{}) == 1);
    CHECK(rows(game::RowFirstEvent{}) == 0);
}

TEST_CASE("Explicit order decides whether a ranged value finds its container", "[commit-order]") {
    const auto spots = [](auto event) {
        entt::registry registry;
        send(registry, event);
        CHECK(registry.view<game::Board>().size() == 0);
        return registry.view<game::Spot>().size();
    };
    CHECK(spots(game::PlaceFirstEvent{}) == 1);
    CHECK(spots(game::LossFirstEvent{}) == 0);
}

TEST_CASE("The order of senders decides the order of spawns", "[commit-order]") {
    CHECK(log_after(game::OneFirstEvent{}).oldest == 1);
    CHECK(log_after(game::TwoFirstEvent{}).oldest == 2);
}
