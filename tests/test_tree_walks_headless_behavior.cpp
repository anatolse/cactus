#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"
#include "tree_walk_expected.hpp"

#include <catch2/catch_test_macros.hpp>

namespace {
namespace game = cactus_gen::tree_walks_runtime;

tree_walk_test::Entries entries(const entt::registry& registry) {
    tree_walk_test::Entries found;
    for (const auto [entity, node, seen] : registry.view<const game::Node, const game::Seen>().each()) {
        found[node.bit] = {seen.depth, seen.path, seen.total, seen.height, seen.share};
    }
    return found;
}
}  // namespace

TEST_CASE("Walks reach every level while nodes move, die and spawn", "[runtime][tree-walks]") {
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);
    int frame = 0;
    for (const auto& expected : tree_walk_test::expected_frames()) {
        INFO("frame " << ++frame);
        cactus_headless_test::drive_frame(registry);
        CHECK(entries(registry) == expected);
    }
}
