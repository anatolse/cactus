#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

#include <map>

namespace {
namespace game = cactus_gen::entity_age;

std::map<int, int> older_bits(const entt::registry& registry) {
    std::map<int, int> bits;
    for (const auto [entity, mark] : registry.view<const game::Mark>().each()) {
        bits[mark.bit] = mark.older_bits;
    }
    return bits;
}

entt::entity marked(const entt::registry& registry, int bit) {
    for (const auto [entity, mark] : registry.view<const game::Mark>().each()) {
        if (mark.bit == bit) {
            return entity;
        }
    }
    return entt::null;
}
}  // namespace

TEST_CASE("older follows creation order, whatever slot an entity takes", "[runtime][creation-order]") {
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);
    cactus_headless_test::drive_frame(registry);
    CHECK(older_bits(registry) == std::map<int, int>{{1, 0}, {2, 1}, {8, 3}, {16, 11}});
    for (const auto [entity, family] : registry.view<const game::Family>().each()) {
        CHECK(family.parent_older);
        CHECK_FALSE(family.child_older);
    }

    const auto first = marked(registry, 1);
    for (int frame = 0; frame < 5; ++frame) {
        cactus_headless_test::drive_frame(registry);
    }
    const auto third = marked(registry, 4);
    REQUIRE(registry.valid(third));
    REQUIRE(entt::to_entity(third) == entt::to_entity(first));
    CHECK(older_bits(registry) == std::map<int, int>{{2, 0}, {8, 2}, {16, 10}, {4, 26}});
    for (const auto [entity, mark] : registry.view<const game::Mark>().each()) {
        CHECK_FALSE(mark.older_than_self);
    }
}
