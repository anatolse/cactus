#pragma once

// A loaded tests/fixtures/perf/perf_tree_walk.cactus world; include after the generated C++.

#include "perf_benchmark_support.hpp"

#include <cstddef>
#include <map>
#include <optional>

namespace tree_walk_test {

namespace game    = cactus_gen::perf_tree_walk;
namespace backend = cactus::runtime::entt_backend;

enum class Shape : std::uint8_t { Wide, Chain };

struct Result {
    int total = 0;
    int depth = 0;
    int above = 0;

    friend bool operator==(const Result&, const Result&) = default;
};

struct World {
    entt::registry registry;
    Shape shape;
    int size;

    World(Shape tree_shape, int node_count) : shape(tree_shape), size(node_count) {
        cactus_perf::load_sized(registry, [&](entt::registry& reg) {
            auto& settings = reg.get<game::Shape>(cactus_gen::detail::generated_named_slots().perf_tree_walk.Root);
            settings.size  = size;
            settings.chain = shape == Shape::Chain;
        });
        tick();
    }

    void tick() {
        cactus_headless_test::drive_frame(registry);
    }

    [[nodiscard]] std::map<std::uint64_t, Result> results() const {
        std::map<std::uint64_t, Result> found;
        for (const auto [entity, total, place] : registry.view<const game::Total, const game::Place>().each()) {
            found[registry.get<const backend::CreationOrdinal>(entity).value] = {total.weight, place.depth, place.above};
        }
        return found;
    }

    // Every node weighs 1, so the values follow from the shape alone.
    [[nodiscard]] bool correct() const {
        const auto found = results();
        int position     = 0;
        for (const auto& [ordinal, result] : found) {
            const bool chain    = shape == Shape::Chain;
            const int below     = chain || position == 0 ? size - position : 0;
            const int depth     = chain ? position : (position == 0 ? 0 : 1);
            if (result != Result{.total = below + 1, .depth = depth, .above = depth}) {
                return false;
            }
            ++position;
        }
        return position == size + 1;
    }
};

}  // namespace tree_walk_test
