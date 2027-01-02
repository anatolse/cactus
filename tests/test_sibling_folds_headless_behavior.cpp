#include "heap_allocation_counter.hpp"

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <random>
#include <vector>

namespace {
namespace game = cactus_gen::sibling_folds_runtime;
namespace core = cactus_gen::stdlib::core;
namespace rt   = cactus::runtime::entt_backend;

entt::entity create(entt::registry& registry) {
    const auto entity = registry.create();
    registry.emplace<rt::CreationOrdinal>(entity, rt::CreationOrdinal{.value = rt::generated_next_creation_ordinal()});
    return entity;
}

struct Totals {
    int count = 0;
    int total = 0;
    friend bool operator==(const Totals&, const Totals&) = default;
};

class World {
public:
    explicit World(unsigned seed) : random_(seed) {
        cactus_headless_test::init_and_load(registry);
        for (int made = 0; made < 24; ++made) {
            make();
        }
    }

    entt::registry registry;

    void late_tick() {
        cactus_gen::detail::reset_projections(registry);
        rt::generated_dispatch_phase(registry, core::LateTickPhase{});
    }

    void edit() {
        const auto unit = units_[pick(units_.size())];
        switch (pick(4)) {
            case 0:
                if (registry.valid(unit)) {
                    registry.destroy(unit);  // its children keep a destroyed parent
                }
                break;
            case 1:
                if (registry.valid(unit) && registry.all_of<game::Unit>(unit)) {
                    registry.patch<game::Unit>(unit, [&](auto& value) { value.power = static_cast<int>(pick(6)); });
                }
                break;
            default:
                make();
                break;
        }
    }

    // `unit`'s siblings that `accepts`, older or newer than it.
    template <typename Accept>
    [[nodiscard]] Totals siblings(entt::entity unit, bool older, const Accept& accepts) const {
        Totals result;
        for (const auto [other, value, up] : registry.view<const game::Unit, const core::Parent>().each()) {
            const bool side = older ? rt::older(registry, other, unit) : rt::older(registry, unit, other);
            if (side && up.parent == registry.get<core::Parent>(unit).parent && accepts(other, value)) {
                ++result.count;
                result.total += value.power;
            }
        }
        return result;
    }

    [[nodiscard]] bool correct() const {
        return std::ranges::all_of(registry.view<const game::Unit, const core::Parent>(), [&](entt::entity unit) {
            const auto& older = registry.get<game::Older>(unit);
            const auto& newer = registry.get<game::Newer>(unit);
            return Totals{older.count, older.total} ==
                       siblings(unit, true,
                                [&](entt::entity other, const game::Unit& value) {
                                    return !registry.all_of<game::Hidden>(other) && value.power != 4;
                                }) &&
                   Totals{newer.count, newer.total} ==
                       siblings(unit, false, [](entt::entity, const game::Unit&) { return true; });
        });
    }

private:
    std::size_t pick(std::size_t limit) {
        return random_() % limit;
    }

    // Parents are null, a unit, destroyed, or an entity without `Unit`.
    void make() {
        const auto entity = create(registry);
        if (pick(8) != 0) {
            registry.emplace<game::Unit>(
                entity, game::Unit{.lane = static_cast<int>(pick(3)), .power = static_cast<int>(pick(6))});
        }
        if (pick(5) == 0) {
            registry.emplace<game::Hidden>(entity);
        }
        if (pick(6) != 0) {
            const auto parent = units_.empty() || pick(4) == 0 ? entt::null : units_[pick(std::min<std::size_t>(units_.size(), 5))];
            registry.emplace<core::Parent>(entity, core::Parent{.parent = parent});
        }
        units_.push_back(entity);
    }

    std::mt19937 random_;
    std::vector<entt::entity> units_;
};
}  // namespace

TEST_CASE("Folds over siblings equal separate folds for any kind of parent", "[runtime][sibling-fold]") {
    for (unsigned seed = 0; seed < 60; ++seed) {
        World world(seed);
        for (int step = 0; step < 20; ++step) {
            INFO("seed " << seed << ", step " << step);
            world.late_tick();
            REQUIRE(world.correct());
            world.edit();
        }
    }
}

TEST_CASE("Warmed folds of a phase make no heap allocation", "[runtime][sibling-fold]") {
    World world(7);
    world.late_tick();
    world.late_tick();
    std::size_t allocations = 0;
    {
        const cactus_test::AllocationCount counting;
        world.late_tick();
        world.late_tick();
        allocations = cactus_test::AllocationCount::count();
    }
    CHECK(allocations == 0);
    CHECK(world.correct());
}

TEST_CASE("A kept buffer frees what its last run no longer needed", "[runtime][sibling-fold]") {
    std::vector<int> buffer(100'000);
    rt::restart_buffer(buffer);
    CHECK(buffer.capacity() == 100'000);
    buffer.resize(10);
    rt::restart_buffer(buffer);
    CHECK(buffer.empty());
    CHECK(buffer.capacity() <= 1024);
}

TEST_CASE("An event handler with a fold can start itself", "[runtime][sibling-fold]") {
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);
    const auto make = [&](entt::entity parent) {
        const auto entity = create(registry);
        registry.emplace<game::Echo>(entity);
        registry.emplace<core::Parent>(entity, core::Parent{.parent = parent});
        return entity;
    };
    const auto top = create(registry);
    std::vector<entt::entity> children;
    for (int made = 0; made < 4; ++made) {
        children.push_back(make(top));
    }
    rt::generated_run_boundary_activation(registry, game::AskEvent{.depth = 2});
    for (int frame = 0; frame < 4; ++frame) {
        cactus_headless_test::drive_frame(registry);
    }
    for (int index = 0; index < 4; ++index) {
        CHECK(registry.get<game::Echo>(children[static_cast<std::size_t>(index)]).total == 3 * index);
    }
}
