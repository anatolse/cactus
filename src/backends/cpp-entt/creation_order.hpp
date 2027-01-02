#pragma once

#include "backends/cpp-entt/perf_counters.hpp"

#include <entt/entt.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace cactus::runtime::entt_backend {

// Monotonic, non-reused per-entity creation order: pair handlers sort their
// binding snapshots by this ordinal so tuple and emitted-event order is
// deterministic and backend-independent. Assigned once at every entity's
// creation site, never reassigned.
struct CreationOrdinal {
    std::uint64_t value{};
};

[[nodiscard]] std::uint64_t generated_next_creation_ordinal() noexcept;

[[nodiscard]] inline std::uint64_t creation_ordinal(const entt::registry& registry, entt::entity entity) {
    return registry.get<CreationOrdinal>(entity).value;
}

[[nodiscard]] inline bool older(const entt::registry& registry, entt::entity left, entt::entity right) {
    return creation_ordinal(registry, left) < creation_ordinal(registry, right);
}

// Empties a buffer that is kept between runs, and frees it when it has grown far
// beyond what the last run used.
template <typename T>
void restart_buffer(std::vector<T>& buffer) {
    constexpr std::size_t kAlwaysKept = 1024;
    if (buffer.capacity() > std::max(kAlwaysKept, 4 * buffer.size())) {
        std::vector<T>().swap(buffer);
    }
    buffer.clear();
}

// Replaces `out` with the entities `range` yields, oldest first, whatever order storage holds them in.
template <typename Range>
void order_by_creation(const entt::registry& registry, const Range& range, std::vector<entt::entity>& out) {
    static thread_local std::vector<std::pair<std::uint64_t, entt::entity>> ordered;
    restart_buffer(ordered);
    if constexpr (requires { range.size(); }) {
        ordered.reserve(range.size());
    } else if constexpr (requires { range.size_hint(); }) {
        ordered.reserve(range.size_hint());
    }
    for (const auto entity : range) {
        ordered.emplace_back(creation_ordinal(registry, entity), entity);
    }
    count_ordering();
    std::ranges::sort(ordered);
    out.clear();
    out.reserve(ordered.size());
    for (const auto& [ordinal, entity] : ordered) {
        out.push_back(entity);
    }
}

template <typename Range>
[[nodiscard]] std::vector<entt::entity> creation_ordered(const entt::registry& registry, const Range& range) {
    std::vector<entt::entity> result;
    order_by_creation(registry, range, result);
    return result;
}

// Sorts rows keyed by entity oldest first; each entity appears in at most one row.
template <typename Tag>
void sort_in_creation_order(const entt::registry& registry, std::vector<std::pair<entt::entity, Tag>>& rows) {
    std::vector<std::pair<std::uint64_t, std::pair<entt::entity, Tag>>> ordered;
    ordered.reserve(rows.size());
    for (const auto& row : rows) {
        ordered.emplace_back(creation_ordinal(registry, row.first), row);
    }
    count_ordering();
    std::ranges::sort(ordered, {}, &std::pair<std::uint64_t, std::pair<entt::entity, Tag>>::first);
    for (std::size_t index = 0; index < rows.size(); ++index) {
        rows[index] = ordered[index].second;
    }
}

// Sorts `entities` oldest first and drops repeats.
inline void sort_unique_in_creation_order(const entt::registry& registry, std::vector<entt::entity>& entities) {
    std::vector<std::pair<std::uint64_t, entt::entity>> ordered;
    ordered.reserve(entities.size());
    for (const auto entity : entities) {
        ordered.emplace_back(creation_ordinal(registry, entity), entity);
    }
    std::ranges::sort(ordered);
    const auto repeats = std::ranges::unique(ordered);
    ordered.erase(repeats.begin(), repeats.end());
    entities.clear();
    for (const auto& [ordinal, entity] : ordered) {
        entities.push_back(entity);
    }
}

}  // namespace cactus::runtime::entt_backend
