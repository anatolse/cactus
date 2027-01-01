#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"
#include "perf_tree_walk_world.hpp"

#include <catch2/catch_test_macros.hpp>

#include <optional>

namespace {

using tree_walk_test::Shape;
using tree_walk_test::World;
using tree_walk_test::backend::HierarchyStrategy;

class ForcedStrategy {
public:
    explicit ForcedStrategy(HierarchyStrategy strategy) {
        tree_walk_test::backend::set_hierarchy_strategy_override(strategy);
    }
    ForcedStrategy(const ForcedStrategy&)            = delete;
    ForcedStrategy& operator=(const ForcedStrategy&) = delete;
    ForcedStrategy(ForcedStrategy&&)                 = delete;
    ForcedStrategy& operator=(ForcedStrategy&&)      = delete;
    ~ForcedStrategy() {
        tree_walk_test::backend::set_hierarchy_strategy_override(std::nullopt);
    }
};

}  // namespace

TEST_CASE("A walk by creation order and a walk by depth give the same entries", "[runtime][tree-walks]") {
    for (const auto shape : {Shape::Wide, Shape::Chain}) {
        World world(shape, 40);
        REQUIRE(world.correct());
        const auto swept = world.results();
        const ForcedStrategy forced(HierarchyStrategy::DepthOrder);
        world.tick();
        CHECK(world.results() == swept);
    }
}

TEST_CASE("A walk tests each child once in a tree of any shape", "[runtime][tree-walks]") {
    for (const auto strategy : {HierarchyStrategy::CreationSweep, HierarchyStrategy::DepthOrder}) {
        const ForcedStrategy forced(strategy);
        for (const auto shape : {Shape::Wide, Shape::Chain}) {
            World world(shape, 800);
            const auto work = cactus_perf::work_of([&] { world.tick(); });
            CHECK(world.correct());
            CHECK(work.candidates <= 2 * 800);
        }
    }
}
