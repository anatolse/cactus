// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#ifndef CACTUS_INCREMENTAL_CHECK
#error "this test runs every skipped or narrowed handler in check mode"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <tuple>

namespace {

namespace game    = cactus_gen::storage_writes;
namespace backend = cactus::runtime::entt_backend;

// Each unit by id: its pace, its cap and whether it chases.
using Picture = std::map<int, std::tuple<int, int, bool>>;

struct World {
    entt::registry registry;
    bool incremental = true;

    explicit World(bool incremental_handlers) : incremental(incremental_handlers) {
        in_mode([&] { cactus_headless_test::init_and_load(registry); });
        tick();
    }

    void in_mode(const std::function<void()>& step) {
        auto& enabled     = backend::incremental_runs_enabled();
        const bool before = enabled;
        enabled           = incremental;
        step();
        enabled = before;
    }

    // One frame; returns the handler rows it ran.
    std::uint64_t tick() {
        const auto before = backend::perf_counters().handler_rows;
        in_mode([&] { cactus_headless_test::drive_frame(registry); });
        return backend::perf_counters().handler_rows - before;
    }

    entt::entity unit(int id) {
        for (const auto [entity, value] : registry.view<game::Unit>().each()) {
            if (value.id == id) {
                return entity;
            }
        }
        FAIL("no unit " << id);
        return entt::null;
    }

    Picture picture() {
        Picture result;
        for (const auto [entity, value] : registry.view<game::Unit>().each()) {
            result.emplace(value.id, std::tuple{value.pace, value.cap, registry.all_of<game::Order::Chase>(entity)});
        }
        return result;
    }
};

// The same steps in a world whose handlers run incrementally and one whose handlers always run whole.
struct Twins {
    World incremental{true};
    World full{false};

    // Runs `change` on each world, then one frame; returns the incremental world's handler rows.
    std::uint64_t step(const std::function<void(World&)>& change) {
        change(full);
        full.tick();
        change(incremental);
        const auto rows = incremental.tick();
        CHECK(incremental.picture() == full.picture());
        return rows;
    }

    std::uint64_t tick() {
        return step([](World&) {});
    }
};

void ask(World& world, int id, int speed) {
    backend::generated_inject_external_event(game::AskEvent{.unit = world.unit(id), .speed = speed});
}

}  // namespace

TEST_CASE("storage writes: a transition rule with no row wakes no reader", "[storage-writes]") {
    Twins twins;
    twins.step([](World& world) { ask(world, 0, 3); });
    twins.tick();
    twins.tick();
    CHECK(std::get<0>(twins.incremental.picture().at(0)) == 6);
    // Only the transition rule's empty pass runs; Pace stays skipped.
    CHECK(twins.tick() == 0);
}

TEST_CASE("storage writes: one transition wakes the reader for that unit only", "[storage-writes]") {
    Twins twins;
    twins.step([](World& world) { ask(world, 0, 3); });
    twins.tick();
    twins.tick();
    std::uint64_t rows = twins.step([](World& world) { ask(world, 4, 5); });
    rows += twins.tick();
    rows += twins.tick();
    // Asked, StartChase and Pace, each for unit 4 only.
    CHECK(rows == 3);
    CHECK(twins.incremental.picture().at(4) == std::tuple{10, 9, true});
    CHECK(std::get<0>(twins.incremental.picture().at(3)) == 0);
}

TEST_CASE("storage writes: replacing a named entity's trait reruns its full reader", "[storage-writes]") {
    Twins twins;
    twins.tick();
    CHECK(twins.tick() == 0);
    // Cap runs for each of the six units.
    std::uint64_t rows = twins.step([](World&) { backend::generated_inject_external_event(game::RaiseEvent{.limit = 20}); });
    rows += twins.tick();
    CHECK(rows == 6);
    CHECK(twins.incremental.picture().at(2) == std::tuple{0, 22, false});
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
