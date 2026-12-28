#pragma once

#include "common/error_reporter.hpp"
#include "frontend/commit_checks.hpp"
#include "frontend/delivery_cycles.hpp"
#include "frontend/semantic_analyzer.hpp"

namespace cactus {

// Shared handler-scheduling core used by both single-module semantic analysis
// (SemanticAnalyzer::build_dependency_graph + validate_after_clauses) and
// cross-module program linking (ProgramLinker::rebuild_execution_graph).
//
// Operates purely on graph.handlers, graph.phases, and whatever explicit
// schedule_edges the caller has already inserted (from AST `after:` clauses
// or from cross-module linking) — it does not know or care which. Computes:
//   - phase-barrier and event-flow edges (from graph.phases/graph.handlers)
//   - lifecycle flows, delayed edges and activation depths (classify_delivery_cycles)
//   - data/effect/channel conflict edges between co-triggered handlers,
//     including occurrence races between the runs they reach
//   - handler dependency cycles (each distinct cycle reported once)
//   - per-activation topological dependency levels
//
// The program's `single` traits, as the scheduler needs them.
struct SingleTraitFacts {
    std::vector<SymbolId> traits;               // sorted by canonical id
    std::vector<SymbolId> pub_template_traits;  // the ones some `pub template` tree carries
};

// Two handlers that can each give one of `singles.traits` to an entity conflict.
// Unary handlers whose domains no reachable trait set joins don't conflict on what
// they touch only through their own rows, except for commands on parent links.
// A null `reachability` means more modules are still to be linked: unary pairs count as
// disjoint unless nested, and the final link reports the rest.
// Returns false if any error was reported to `errors` during scheduling.
bool compute_handler_schedule(ExecutionGraph& graph,
                              const TemplateTraitLookup& templates,
                              const SingleTraitFacts& singles,
                              const CommitChecks& checks,
                              const ReachabilityFacts* reachability,
                              ErrorReporter& errors);

// The phases in the order one root occurrence activates them: dependencies first,
// then declaration order, then canonical id.
[[nodiscard]] std::vector<const PhasePlan*> phase_activation_order(const ExecutionGraph& graph);

// Whether the phase runs activations: a periodic one keeps its clock and `render` draws, even with no handler.
[[nodiscard]] bool phase_activates(const ExecutionGraph& graph, const PhasePlan& phase);

// Adds one ExplicitGroup edge per member handler for each of graph.group_orderings.
// Run before compute_handler_schedule, on a module graph or on the linked program.
void expand_group_orderings(ExecutionGraph& graph);

// No entity of the linked program can match both unary domains; `where:` is not consulted.
[[nodiscard]] bool proven_disjoint_domains(const ReachabilityFacts& facts,
                                           const HandlerContract& left,
                                           const HandlerContract& right);

// Why the runs of two handlers do not commute: each conflicting field with both
// handlers' access to it, then the conflicting channels and effects.
[[nodiscard]] std::vector<std::string> conflict_reasons(const HandlerNode& first,
                                                        const HandlerNode& second,
                                                        const std::vector<FieldProvenance>& fields,
                                                        const std::vector<std::string>& channels,
                                                        const std::vector<std::string>& effects);

// Rejects `on added T` / `on removed T` when some handler in the graph projects T.
void validate_lifecycle_trigger_traits(const ExecutionGraph& graph, ErrorReporter& errors);

}  // namespace cactus
