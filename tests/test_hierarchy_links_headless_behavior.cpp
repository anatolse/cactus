#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

namespace {
namespace game = cactus_gen::hierarchy_links;
namespace rt   = cactus::runtime::entt_backend;
using Parent   = cactus_gen::stdlib::core::Parent;

struct World {
    entt::registry registry;

    explicit World(auto event) {
        cactus_headless_test::init_and_load(registry);
        rt::generated_inject_external_event(event);
        rt::generated_drain_external_events(registry);
    }

    template <typename Marker>
    [[nodiscard]] std::size_t count() {
        return registry.view<Marker>().size();
    }

    template <typename Marker>
    [[nodiscard]] bool attached() {
        return registry.all_of<Parent>(registry.view<Marker>().front());
    }
};
}  // namespace

TEST_CASE("Explicit order decides whether an attached child outlives its parent", "[hierarchy-order]") {
    World attach_first(game::AttachFirstEvent{});
    CHECK(attach_first.count<game::Root>() == 0);
    CHECK(attach_first.count<game::Child>() == 0);
    World attach_last(game::AttachLastEvent{});
    CHECK(attach_last.count<game::Root>() == 0);
    CHECK(attach_last.count<game::Child>() == 1);
}

TEST_CASE("Explicit order decides whether a spawned child outlives its parent", "[hierarchy-order]") {
    World spawn_first(game::SpawnFirstEvent{});
    CHECK(spawn_first.count<game::Root>() == 0);
    CHECK(spawn_first.count<game::Kid>() == 0);
    World spawn_last(game::SpawnLastEvent{});
    CHECK(spawn_last.count<game::Root>() == 0);
    CHECK(spawn_last.count<game::Kid>() == 1);
}

TEST_CASE("The first of two opposite attachments wins", "[hierarchy-order]") {
    World left(game::LeftFirstEvent{});
    CHECK(left.attached<game::Left>());
    CHECK_FALSE(left.attached<game::Right>());
    World right(game::RightFirstEvent{});
    CHECK(right.attached<game::Right>());
    CHECK_FALSE(right.attached<game::Left>());
}
