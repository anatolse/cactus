#pragma once

// Test only: a host edit addressed by names, creation ranks and plain values, applied as the
// generated `reference_diff_host_edit` host-clock activation of a reference-comparison build.

#include "backends/cpp-entt/relation_store.hpp"
#include "backends/cpp-entt/runtime.hpp"
#include "backends/cpp-entt/world_dump.hpp"
#include "common/cactus_runtime.hpp"
#include "common/duration.hpp"

#include <entt/entt.hpp>

#include <concepts>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace cactus::runtime::entt_backend {

// An `entity_id` value by creation rank; 0 is the null handle.
struct EntityRank {
    std::uint64_t rank = 0;
};

// An enum value by its member's name.
struct EnumMember {
    std::string name;
};

using HostValue =
    std::variant<bool, std::int64_t, double, EnumMember, EntityRank, Duration, Vector2, Vector3, CactusColor>;
using HostFields = std::vector<std::pair<std::string, HostValue>>;

struct HostCommand {
    enum class Kind : std::uint8_t { Set, Add, Remove, AddRow, RemoveRow };
    Kind kind          = Kind::Set;
    std::uint64_t rank = 0;  // the entity, or the row's from end
    std::string trait;       // canonical id; Set, Add, Remove
    HostFields fields;       // Set: the fields written; Add, AddRow: the values given
    std::string relation;    // canonical id; AddRow, RemoveRow
    std::uint64_t to_rank = 0;
};

inline void assign_host_value(const EntityRanks& /*ranks*/, const HostValue& value, bool& out) {
    out = std::get<bool>(value);
}

template <typename T>
    requires(std::integral<T> && !std::same_as<T, bool>)
void assign_host_value(const EntityRanks& /*ranks*/, const HostValue& value, T& out) {
    out = static_cast<T>(std::get<std::int64_t>(value));
}

inline void assign_host_value(const EntityRanks& /*ranks*/, const HostValue& value, float& out) {
    out = static_cast<float>(std::get<double>(value));
}

inline void assign_host_value(const EntityRanks& ranks, const HostValue& value, entt::entity& out) {
    out = ranks.entity(std::get<EntityRank>(value).rank);
}

template <typename T>
    requires(std::same_as<T, Duration> || std::same_as<T, Vector2> || std::same_as<T, Vector3> ||
             std::same_as<T, CactusColor>)
void assign_host_value(const EntityRanks& /*ranks*/, const HostValue& value, T& out) {
    out = std::get<T>(value);
}

// Queues one trait command of a host edit. `host_fields`, generated per trait, writes the named fields;
// a write goes through `patch`, so every incremental reader sees it.
template <typename T, typename Queue>
void queue_host_trait_command(const EntityRanks& ranks, const HostCommand& command, const Queue& queue) {
    const auto target = ranks.entity(command.rank);
    switch (command.kind) {
        case HostCommand::Kind::Set:
            if constexpr (!std::is_empty_v<T>) {
                queue(StructuralCommand::Kind::Set,
                      [&ranks, target, fields = command.fields](entt::registry& registry) {
                          if (registry.valid(target) && registry.all_of<T>(target)) {
                              registry.patch<T>(target, [&](T& value) { host_fields(ranks, fields, value); });
                          }
                      });
            }
            return;
        case HostCommand::Kind::Add:
            if constexpr (std::is_empty_v<T>) {
                queue(StructuralCommand::Kind::Add, [target](entt::registry& registry) {
                    if (registry.valid(target)) {
                        registry.emplace_or_replace<T>(target);
                    }
                });
            } else {
                T value{};
                host_fields(ranks, command.fields, value);
                queue(StructuralCommand::Kind::Add, [target, value](entt::registry& registry) {
                    if (registry.valid(target)) {
                        registry.emplace_or_replace<T>(target, value);
                    }
                });
            }
            return;
        case HostCommand::Kind::Remove:
            queue(StructuralCommand::Kind::Remove, [target](entt::registry& registry) {
                if (registry.valid(target) && registry.all_of<T>(target)) {
                    registry.remove<T>(target);
                }
            });
            return;
        case HostCommand::Kind::AddRow:
        case HostCommand::Kind::RemoveRow:
            break;
    }
    throw std::invalid_argument("a row command names the trait " + command.trait);
}

// Queues one row command of a host edit on a stored relation.
template <typename Row, typename Queue>
void queue_host_row_command(const EntityRanks& ranks, const HostCommand& command, const Queue& queue) {
    const auto from = ranks.entity(command.rank);
    const auto to   = ranks.entity(command.to_rank);
    if (command.kind == HostCommand::Kind::RemoveRow) {
        queue(StructuralCommand::Kind::Remove,
              [from, to](entt::registry& registry) { uncompacted_relation_store<Row>(registry).erase(from, to); });
        return;
    }
    if (command.kind != HostCommand::Kind::AddRow) {
        throw std::invalid_argument("a trait command names the relation " + command.relation);
    }
    Row row{};
    host_fields(ranks, command.fields, row);
    queue(StructuralCommand::Kind::Add,
          [from, to, row](entt::registry& registry) { add_relation_row<Row>(registry, from, to, row); });
}

}  // namespace cactus::runtime::entt_backend
