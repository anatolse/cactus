#pragma once

#include "frontend/hierarchy_forest.hpp"
#include "frontend/semantic_analyzer.hpp"

#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cactus {

struct RowEndTraits {
    SymbolId from;
    SymbolId to;
};

// What a structural command checks when it applies at a commit. Known only for the linked
// program; without it the scheduler orders no command by its checks.
struct CommitChecks {
    std::optional<ParentLinks> links;
    std::unordered_map<SymbolId, RowEndTraits, SymbolIdHash> row_ends;  // by relation
    // By trait or template: the container traits its ranged fields read.
    std::unordered_map<SymbolId, std::vector<SymbolId>, SymbolIdHash> containers;
    std::vector<SymbolId> all_containers;
    // End traits some handler can take off a live entity.
    std::unordered_set<SymbolId, SymbolIdHash> lost_ends;
    std::vector<InferredHandlerCommand> named_spawns;

    // The container traits an `add` or `spawn` reads; empty for any other command.
    [[nodiscard]] const std::vector<SymbolId>& containers_of(const InferredHandlerCommand& command) const;
    // The handler's own commands, then the creations of its native calls.
    [[nodiscard]] std::vector<const InferredHandlerCommand*> issued(const HandlerContract& contract) const;
};

// Whether the handler calls a native function that spawns a public template by name.
[[nodiscard]] bool spawns_by_name(const HandlerContract& contract);

// A spawn of each public template of the program.
[[nodiscard]] std::vector<InferredHandlerCommand> find_named_spawns(const DecoratedProgram& program);

[[nodiscard]] CommitChecks find_commit_checks(const DecoratedProgram& program);

}  // namespace cactus
