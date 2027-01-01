#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

#include <map>

namespace {
namespace game = cactus_gen::entity_age_persistence_runtime;
namespace rt   = cactus::runtime::entt_backend;

std::map<int, int> older_bits(const entt::registry& registry) {
    std::map<int, int> bits;
    for (const auto [entity, mark] : registry.view<const game::Mark>().each()) {
        bits[mark.bit] = mark.older_bits;
    }
    return bits;
}
}  // namespace

TEST_CASE("older gives the same answers after a restore", "[persistence][creation-order]") {
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);
    cactus_headless_test::drive_frame(registry);
    cactus_headless_test::drive_frame(registry);
    const auto before = older_bits(registry);
    REQUIRE(before == std::map<int, int>{{2, 0}, {4, 2}, {8, 6}});

    const auto snapshot = rt::generated_capture_world_snapshot(registry);
    REQUIRE(rt::generated_restore_world(registry, snapshot).ok);
    for (const auto [entity, mark] : registry.view<game::Mark>().each()) {
        mark.older_bits = -1;
    }
    cactus_headless_test::drive_frame(registry);
    CHECK(older_bits(registry) == before);
}
