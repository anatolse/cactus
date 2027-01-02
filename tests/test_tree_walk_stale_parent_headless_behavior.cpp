#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

#include <vector>

namespace {
namespace game = cactus_gen::tree_walk_stale_parent_runtime;
namespace core = cactus_gen::stdlib::core;
}  // namespace

TEST_CASE("A new child in the storage of a destroyed parent still runs after its own parent",
          "[runtime][tree-walks]") {
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);
    for (int frame = 0; frame < 5; ++frame) {
        cactus_headless_test::drive_frame(registry);
    }

    const auto cells = cactus::runtime::entt_backend::creation_ordered(registry, registry.view<game::Cell>());
    const auto storage_of = [](entt::entity entity) { return entt::to_entity(entity); };
    REQUIRE(cells.size() == 5);
    const auto gone = registry.get<core::Parent>(cells[2]).parent;
    REQUIRE_FALSE(registry.valid(gone));
    // Without this the test shows nothing.
    REQUIRE((storage_of(cells[3]) == storage_of(gone) || storage_of(cells[4]) == storage_of(gone)));

    std::vector<int> depths;
    std::vector<int> levels;
    for (const auto cell : cells) {
        REQUIRE(registry.all_of<game::Depth, game::Level>(cell));
        depths.push_back(registry.get<game::Depth>(cell).value);
        levels.push_back(registry.get<game::Level>(cell).value);
    }
    CHECK(depths == std::vector{1, 2, 1, 3, 4});
    CHECK(levels == std::vector{1, 2, 1, 3, 4});
}
