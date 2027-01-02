#pragma once

#include "common/error_reporter.hpp"
#include "frontend/semantic_analyzer.hpp"

#include <cstddef>
#include <optional>
#include <string_view>
#include <vector>

namespace cactus {

// The binding whose `Parent.parent` the expression reads.
[[nodiscard]] std::optional<std::size_t> parent_link_holder(const ExprNode& expr);

// How a pair rule that projects reads traits; nullopt for any other rule. Needs the contract's
// projections, reduction and effects.
[[nodiscard]] std::optional<TreeAccess> derive_tree_access(const RuleNode& rule,
                                                           const EventHandlerNode& handler,
                                                           const HandlerContract& contract);

// Handlers of one trigger that read each other's projections in a cycle.
struct ProjectionCycle {
    std::vector<std::size_t> members;  // indices into the graph's handlers, ascending
    bool valid         = false;        // a tree walk; otherwise an error was reported
    bool parents_first = false;
};

// The cycles that read along `Parent`, and the pair rules that read their own projection.
[[nodiscard]] std::vector<ProjectionCycle> find_projection_cycles(const ExecutionGraph& graph, ErrorReporter& errors);

// Gives every rule of a walk the schedule edges that the other rules have to handlers outside it, and
// reports a handler that would run between two rules.
void order_walks_as_one_step(ExecutionGraph& graph, const std::vector<ProjectionCycle>& cycles, ErrorReporter& errors);

// Records the valid cycles with their rules in the order of `graph.stable_topological_order`.
void record_tree_walks(ExecutionGraph& graph, const std::vector<ProjectionCycle>& cycles);

[[nodiscard]] const TreeWalk* tree_walk_of(const ExecutionGraph& graph, const HandlerIdentity& handler);

// "parents first" or "children first".
[[nodiscard]] std::string_view walk_direction(const TreeWalk& walk);

}  // namespace cactus
