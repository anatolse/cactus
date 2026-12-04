// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#include "backends/cpp-entt/runtime.hpp"
#include "heap_allocation_counter.hpp"

#include <catch2/catch_test_macros.hpp>

#include <vector>

using namespace cactus::runtime::entt_backend;

namespace {

struct TagComponent {};

struct DataComponent {
    int value{0};
};

}  // namespace

TEST_CASE("Projected traits (tag): project materializes the component, reset drops it",
          "[runtime][projected-trait][tag]") {
    entt::registry registry;
    const auto entity = registry.create();

    project_trait<TagComponent>(registry, entity);
    project_trait<TagComponent>(registry, entity);
    CHECK(registry.all_of<TagComponent>(entity));
    CHECK(registry.storage<TagComponent>().size() == 1);

    reset_projected<TagComponent>(registry);
    CHECK_FALSE(registry.all_of<TagComponent>(entity));
}

TEST_CASE("Projected traits (data-bearing): repeated projection coalesces to one value until reset",
          "[runtime][projected-trait][data]") {
    entt::registry registry;
    const auto entity = registry.create();

    project_trait<DataComponent>(registry, entity).value = 1;
    project_trait<DataComponent>(registry, entity).value = 2;
    CHECK(registry.storage<DataComponent>().size() == 1);
    CHECK(registry.get<DataComponent>(entity).value == 2);

    reset_projected<DataComponent>(registry);
    CHECK_FALSE(registry.all_of<DataComponent>(entity));
}

TEST_CASE("Projected traits: projecting a stale entity is a safe no-op", "[runtime][projected-trait]") {
    entt::registry registry;
    const auto stale = registry.create();
    registry.destroy(stale);

    CHECK_NOTHROW(project_trait<TagComponent>(registry, stale));
    project_trait<DataComponent>(registry, stale).value = 3;
    CHECK(registry.storage<TagComponent>().empty());
    CHECK(registry.storage<DataComponent>().empty());
}

TEST_CASE("Projected traits: a destroyed entity leaves the set and its successor inherits nothing",
          "[runtime][projected-trait]") {
    entt::registry registry;
    const auto old = registry.create();
    project_trait<DataComponent>(registry, old).value = 5;
    registry.destroy(old);
    const auto successor = registry.create();

    CHECK(registry.storage<DataComponent>().empty());
    CHECK_FALSE(registry.all_of<DataComponent>(successor));
}

TEST_CASE("Projected traits: projecting onto the same entities each activation stops allocating",
          "[runtime][projected-trait][data]") {
    entt::registry registry;
    std::vector<entt::entity> entities(150);
    registry.create(entities.begin(), entities.end());

    const auto activation = [&] {
        reset_projected<DataComponent>(registry);
        for (const auto entity : entities) {
            project_trait<DataComponent>(registry, entity).value = -1;
        }
    };
    activation();
    std::size_t allocations = 0;
    {
        const cactus_test::AllocationCount counting;
        activation();
        activation();
        allocations = cactus_test::AllocationCount::count();
    }
    CHECK(allocations == 0);
    CHECK(registry.storage<DataComponent>().size() == entities.size());
}

TEST_CASE("Projected traits: each projection counts once, stale or not, and a reset counts its rows",
          "[runtime][projected-trait][perf]") {
    entt::registry registry;
    const auto entity = registry.create();
    const auto stale  = registry.create();
    registry.destroy(stale);

    const auto before = perf_counters();
    project_trait<DataComponent>(registry, entity).value = 1;
    project_trait<DataComponent>(registry, entity).value = 2;
    project_trait<DataComponent>(registry, stale).value  = 3;
    reset_projected<DataComponent>(registry);
    CHECK(perf_counters().projections - before.projections == 3);
    CHECK(perf_counters().projection_resets - before.projection_resets == 1);
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity)
