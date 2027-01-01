#include "frontend/program_linker.hpp"

#include "frontend/archetype_reachability.hpp"
#include "frontend/blend_weights.hpp"
#include "frontend/encoding_diagnostics.hpp"
#include "frontend/delivery_cycles.hpp"
#include "frontend/execution_graph_scheduler.hpp"
#include "frontend/hierarchy_forest.hpp"
#include "frontend/module_artifact.hpp"
#include "frontend/pair_plans.hpp"
#include "frontend/projection_fusion.hpp"
#include "frontend/projection_rules.hpp"
#include "frontend/query_costs.hpp"
#include "frontend/ranged_fields.hpp"
#include "frontend/required_links.hpp"
#include "frontend/self_command_order.hpp"
#include "frontend/single_traits.hpp"
#include "frontend/state_transitions.hpp"
#include "frontend/symbol_identity.hpp"
#include "frontend/trait_writers.hpp"

#include <algorithm>
#include <format>
#include <functional>

namespace cactus {

namespace {

bool declaration_precedes(const HandlerNode& left, const HandlerNode& right) {
    const auto& lhs = left.declaration_order;
    const auto& rhs = right.declaration_order;
    if (lhs.module_index != rhs.module_index) {
        return lhs.module_index < rhs.module_index;
    }
    if (lhs.declaration_index != rhs.declaration_index) {
        return lhs.declaration_index < rhs.declaration_index;
    }
    if (lhs.handler_index != rhs.handler_index) {
        return lhs.handler_index < rhs.handler_index;
    }
    return left.identity.canonical_id() < right.identity.canonical_id();
}

// Phase-lineage cycle checking operates on string-keyed PhaseNode names with
// 2-state coloring, a different shape from the HandlerIdentity-keyed
// handler-cycle DFS inside compute_handler_schedule, so it stays a separate
// helper rather than folding into the shared core (see design.md's Non-Goals).
void check_phase_lineage_cycles(const std::vector<PhasePlan>& phases, ErrorReporter& errors) {
    std::unordered_map<SymbolId, std::vector<SymbolId>> phase_adjacency;
    for (const auto& phase : phases) {
        for (const auto& upstream : phase.completion_dependencies) {
            phase_adjacency[upstream].push_back(phase.phase);
        }
        for (const auto& source : phase.source_dependencies) {
            if (source.kind == HandlerTriggerKind::Phase) {
                phase_adjacency[source.symbol].push_back(phase.phase);
            }
        }
    }
    enum class Color : std::uint8_t { White, Gray, Black };
    std::unordered_map<SymbolId, Color> phase_color;
    for (const auto& phase : phases) {
        phase_color[phase.phase] = Color::White;
    }
    std::function<void(const SymbolId&)> phase_dfs = [&](const SymbolId& phase) {
        phase_color[phase] = Color::Gray;
        for (const auto& downstream : phase_adjacency[phase]) {
            if (!phase_color.contains(downstream)) {
                continue;
            }
            if (phase_color[downstream] == Color::Gray) {
                errors.error({}, "phase cycle: " + make_canonical_id(phase) + " -> " + make_canonical_id(downstream));
            } else if (phase_color[downstream] == Color::White) {
                phase_dfs(downstream);
            }
        }
        phase_color[phase] = Color::Black;
    };
    for (const auto& phase : phases) {
        if (phase_color[phase.phase] == Color::White) {
            phase_dfs(phase.phase);
        }
    }
}

// Constants keep their module identity, so same-named constants of two modules coexist.
void merge_consts(DecoratedProgram& target, const DecoratedProgram& src) {
    for (const auto& symbol : src.const_order) {
        const auto& constant                 = src.consts.at(symbol.local_name);
        target.consts[constant.canonical_id] = constant;
        target.const_order.push_back(symbol);
    }
}

void merge_module_imports(ExecutionGraph& target, const ExecutionGraph& src) {
    for (const auto& entry : src.module_imports) {
        if (!std::ranges::contains(target.module_imports, entry)) {
            target.module_imports.push_back(entry);
        }
    }
}

// Merges without a conflict check: a state's slot trait claims the state's canonical name.
template <typename Declarations>
void merge_by_canonical_id(Declarations& target, const Declarations& source) {
    for (const auto& [name, declaration] : source) {
        target[declaration.canonical_id.empty() ? name : declaration.canonical_id] = declaration;
    }
}

template <typename Declarations, typename CheckConflict>
bool merge_declarations(Declarations& target,
                        const Declarations& source,
                        std::unordered_map<std::string, std::string>& origins,
                        const std::string& module_name,
                        ErrorReporter& errors,
                        CheckConflict check_conflict) {
    bool ok = true;
    for (const auto& [name, declaration] : source) {
        if (check_conflict(declaration)) {
            const auto key = declaration.canonical_id.empty() ? make_canonical_id(module_name, declaration.name)
                                                              : declaration.canonical_id;
            const auto [origin, inserted] = origins.emplace(key, module_name);
            if (!inserted) {
                errors.error({},
                             std::format("duplicate canonical symbol '{}' defined in module '{}' and module '{}'",
                                         key,
                                         origin->second,
                                         module_name));
                ok = false;
                continue;
            }
        }
        target[declaration.canonical_id.empty() ? name : declaration.canonical_id] = declaration;
    }
    return ok;
}

std::string kept_by_both(const std::string& relation, const std::string& first, const std::string& second) {
    return "'" + relation + "' is kept by both '" + first + "' and '" + second + "'";
}

}  // namespace

ProgramLinker::ProgramLinker(ErrorReporter& errors)
    : errors_(errors) {}

// ── 5.2: Incremental merge ───────────────────────────────────────────────────

bool ProgramLinker::merge_into(DecoratedProgram& target,
                               const DecoratedProgram& src,
                               const std::string& src_module_name) {
    if (merged_modules_.contains(src_module_name)) {
        return true;
    }

    // Map insertion key: prefer canonical_id so same-local-named declarations from
    // different modules (e.g. flat.WorldTransform vs volume.WorldTransform) coexist;
    // fall back to the source map key (simple name) when canonical_id is absent.
    auto insert_key = [](const auto& decl, const std::string& src_key) -> std::string {
        return decl.canonical_id.empty() ? src_key : decl.canonical_id;
    };

    bool ok                 = true;
    const auto module_index = static_cast<std::uint64_t>(merged_modules_.size());

    ok &=
        merge_declarations(target.traits, src.traits, symbol_origins_, src_module_name, errors_, [](const auto& trait) {
            return trait.is_pub;
        });
    merge_by_canonical_id(target.states, src.states);
    merge_by_canonical_id(target.relations, src.relations);
    ok &= merge_imported_keepers(target, src);
    const auto check_all = [](const auto&) { return true; };
    ok &= merge_declarations(target.structs, src.structs, symbol_origins_, src_module_name, errors_, check_all);
    ok &= merge_declarations(target.enums, src.enums, symbol_origins_, src_module_name, errors_, check_all);

    for (const auto& [name, func] : src.funcs) {
        target.funcs[insert_key(func, name)] = func;
    }
    for (const auto& [name, event] : src.events) {
        target.events[insert_key(event, name)] = event;
    }
    for (const auto& [name, phase] : src.phases) {
        target.phases[insert_key(phase, name)] = phase;
    }
    target.pub_templates.insert(src.pub_templates.begin(), src.pub_templates.end());
    target.non_pub_templates.insert(src.non_pub_templates.begin(), src.non_pub_templates.end());
    target.pub_events.insert(src.pub_events.begin(), src.pub_events.end());

    // Re-sorting after the append keeps the linked order independent of module
    // link order.
    target.persistence.archetypes.insert(target.persistence.archetypes.end(),
                                         src.persistence.archetypes.begin(),
                                         src.persistence.archetypes.end());
    sort_archetype_descriptors(target.persistence.archetypes);
    target.persistence.attaches_persistent_trait |= src.persistence.attaches_persistent_trait;

    merge_consts(target, src);

    // ── 5.4 + 5.2: Merge dependency graph (append) ──────────────────────────
    for (const auto& dep : src.dependency_graph) {
        target.dependency_graph.push_back(dep);
    }
    target.handler_contracts.insert(
        target.handler_contracts.end(), src.handler_contracts.begin(), src.handler_contracts.end());
    for (auto phase : src.execution_graph.phases) {
        phase.declaration_order.module_index = module_index;
        target.execution_graph.phases.push_back(std::move(phase));
    }
    for (auto handler : src.execution_graph.handlers) {
        handler.declaration_order.module_index = module_index;
        target.execution_graph.handlers.push_back(std::move(handler));
    }
    target.execution_graph.drawing_rules.insert(target.execution_graph.drawing_rules.end(),
                                                src.execution_graph.drawing_rules.begin(),
                                                src.execution_graph.drawing_rules.end());
    target.execution_graph.group_declarations.insert(target.execution_graph.group_declarations.end(),
                                                     src.execution_graph.group_declarations.begin(),
                                                     src.execution_graph.group_declarations.end());
    target.execution_graph.group_orderings.insert(target.execution_graph.group_orderings.end(),
                                                  src.execution_graph.group_orderings.begin(),
                                                  src.execution_graph.group_orderings.end());
    merge_module_imports(target.execution_graph, src.execution_graph);
    // ExplicitGroup edges are not kept: rebuild_execution_graph regenerates them
    // from group_orderings once every member handler is linked.
    for (const auto& edge : src.execution_graph.schedule_edges) {
        if (edge.kind != ScheduleEdgeKind::ExplicitHandler && edge.kind != ScheduleEdgeKind::ExplicitRule) {
            continue;
        }
        if (std::ranges::none_of(linked_explicit_edges_, [&](const ScheduleEdge& existing) {
                return existing.before == edge.before && existing.after == edge.after && existing.kind == edge.kind;
            })) {
            linked_explicit_edges_.push_back(edge);
        }
    }

    // ── 5.5: Merge string pool ────────────────────────────────────────────────
    // StringPool has no iteration API, so merging is done at the source level.
    // The linker integrates interned string names from declaration names instead.
    // Intern all known symbol names into the target pool as a practical merge.
    for (const auto& [name, _] : src.traits) {
        target.string_pool.intern(name);
    }
    for (const auto& [name, _] : src.structs) {
        target.string_pool.intern(name);
    }
    for (const auto& [name, _] : src.enums) {
        target.string_pool.intern(name);
    }
    for (const auto& dep : src.dependency_graph) {
        target.string_pool.intern(dep.rule_name);
    }

    ok = ok && apply_imported_keepers(target);
    if (ok) {
        merged_modules_.insert(src_module_name);
        ok = rebuild_execution_graph(target, nullptr);
    }
    return ok;
}

bool ProgramLinker::rebuild_execution_graph(DecoratedProgram& program,
                                           std::optional<ArchetypeReachability>* final_run) {
    auto& graph = program.execution_graph;
    graph.schedule_edges.clear();
    graph.phase_barriers.clear();
    graph.event_flows.clear();
    graph.lifecycle_flows.clear();
    graph.activation_depths.clear();
    graph.keep_rounds.clear();
    graph.stable_topological_order.clear();
    graph.dependency_levels.clear();
    graph.tree_walks.clear();

    std::ranges::sort(graph.phases, [](const PhasePlan& left, const PhasePlan& right) {
        if (left.declaration_order.module_index != right.declaration_order.module_index) {
            return left.declaration_order.module_index < right.declaration_order.module_index;
        }
        return left.declaration_order.declaration_index < right.declaration_order.declaration_index;
    });
    std::ranges::sort(graph.handlers, declaration_precedes);

    std::unordered_map<HandlerIdentity, const HandlerNode*, HandlerIdentityHash> nodes;
    for (const auto& handler : graph.handlers) {
        if (!nodes.emplace(handler.identity, &handler).second) {
            errors_.error(handler.location, "duplicate linked handler '" + handler.identity.canonical_id() + "'");
        }
    }

    const auto edge_exists = [&](const ScheduleEdge& candidate) {
        return std::ranges::any_of(graph.schedule_edges, [&](const ScheduleEdge& edge) {
            return edge.before == candidate.before && edge.after == candidate.after && edge.kind == candidate.kind;
        });
    };
    for (const auto& edge : linked_explicit_edges_) {
        if (!nodes.contains(edge.after)) {
            continue;
        }
        if (!nodes.contains(edge.before)) {
            if (final_run != nullptr && edge.kind == ScheduleEdgeKind::ExplicitHandler) {
                const auto& dependent = *nodes.at(edge.after);
                errors_.error(dependent.location,
                              "unknown linked handler '" + edge.before.canonical_id() + "' required by '" +
                                  edge.after.canonical_id() + "'");
            }
            continue;
        }
        if (!edge_exists(edge)) {
            graph.schedule_edges.push_back(edge);
        }
    }

    expand_group_orderings(graph);
    derive_link_losses(graph.handlers, program.traits);
    // Only the final link sees every module; reachability is costly, so earlier rebuilds defer to it.
    if (final_run != nullptr) {
        final_run->emplace(program);
    }
    const bool schedule_ok =
        compute_handler_schedule(graph,
                                 template_trait_lookup(program.persistence),
                                 single_trait_facts(program),
                                 final_run != nullptr ? find_commit_checks(program) : CommitChecks{},
                                 final_run != nullptr ? &(*final_run)->facts() : nullptr,
                                 errors_);
    check_phase_lineage_cycles(graph.phases, errors_);
    validate_lifecycle_trigger_traits(graph, errors_);

    return schedule_ok && !errors_.has_errors();
}

// ── 5.1: Link from artifact files ───────────────────────────────────────────

std::optional<DecoratedProgram> ProgramLinker::link(const std::vector<std::filesystem::path>& artifact_paths,
                                                    ProgramNode* ast) {
    DecoratedProgram merged;

    for (const auto& path : artifact_paths) {
        ErrorReporter artifact_errors;
        ModuleArtifact artifact(artifact_errors);

        std::string module_name;
        auto prog = artifact.load(path, module_name);

        if (!prog) {
            // Forward artifact load errors
            for (const auto& d : artifact_errors.diagnostics()) {
                errors_.error(d.location, d.message);
            }
            return std::nullopt;
        }

        if (!merge_into(merged, *prog, module_name)) {
            // merge_into already reported the duplicate error
            return std::nullopt;
        }
    }

    merged.ast = ast;
    std::optional<ArchetypeReachability> reachability;
    if (!rebuild_execution_graph(merged, &reachability)) {
        return std::nullopt;
    }
    run_whole_program_passes(merged, errors_, &*reachability);

    validate_persistence_requires_graph_scheduler(merged);
    validate_set_requires_graph_scheduler(merged);

    if (errors_.has_errors()) {
        return std::nullopt;
    }
    return merged;
}

void run_whole_program_passes(DecoratedProgram& program,
                              ErrorReporter& errors,
                              ArchetypeReachability* reachability) {
    resolve_self_command_order(program);
    if (reachability != nullptr) {
        reachability->finish(errors);
    } else {
        derive_archetype_reachability(program, errors);
    }
    validate_required_links(program, errors);
    finalize_pair_plans(program, errors);
    check_query_costs(program, errors);
    check_blend_weights(program, errors);
    check_encodings(program, errors);
    validate_container_traits(program, errors);
    validate_state_transitions(program, errors);
    validate_single_traits(program, errors);
    report_delayed_cycles(program, errors);
    derive_projection_phases(program, errors);
    check_projected_storage(program, errors);
    if (!errors.has_errors()) {
        plan_projection_fusion(program);
        record_member_writers(program);
    }
}

bool ProgramLinker::merge_imported_keepers(DecoratedProgram& target, const DecoratedProgram& src) {
    bool ok = true;
    for (const auto& [relation, rule] : src.imported_keepers) {
        const auto [existing, fresh] = target.imported_keepers.emplace(relation, rule);
        if (!fresh && existing->second != rule) {
            errors_.error({}, kept_by_both(relation, make_canonical_id(existing->second), make_canonical_id(rule)));
            ok = false;
        }
    }
    return ok;
}

bool ProgramLinker::apply_imported_keepers(DecoratedProgram& program) {
    bool ok = true;
    for (const auto& [canonical, keeper] : program.imported_keepers) {
        const auto relation = program.relations.find(canonical);
        if (relation == program.relations.end()) {
            continue;
        }
        if (relation->second.kept_by.has_value() && relation->second.kept_by != keeper.local_name) {
            errors_.error({}, kept_by_both(canonical, *relation->second.kept_by, make_canonical_id(keeper)));
            ok = false;
            continue;
        }
        relation->second.kept_by = keeper.local_name;
        const auto symbol        = relation->second.symbol_id;
        const auto changes       = [&](const InferredHandlerCommand& command) {
            return command.target == symbol && command.kind != HandlerCommandKind::Set;
        };
        for (const auto& handler : program.execution_graph.handlers) {
            if (handler.identity.rule != keeper && std::ranges::any_of(handler.contract.commands, changes)) {
                errors_.error(handler.location,
                              "'" + relation->second.name + "' is kept by rule '" + make_canonical_id(keeper) +
                                  "'; rule '" + handler.identity.rule.local_name + "' can't change it");
                ok = false;
            }
        }
    }
    return ok;
}

void ProgramLinker::validate_persistence_requires_graph_scheduler(const DecoratedProgram& program) {
    const bool uses_persistence = std::ranges::any_of(program.events, [](const auto& entry) {
        return entry.second.symbol_id.has_value() && entry.second.symbol_id->module.name == "std.persistence";
    });
    if (!uses_persistence || !program.execution_graph.phases.empty()) {
        return;
    }
    errors_.error({},
                  "std.persistence requires the graph-driven scheduler (this program declares no `pub phase`); "
                  "a save request on the legacy frame path would never be processed");
}

void ProgramLinker::validate_set_requires_graph_scheduler(const DecoratedProgram& program) {
    if (!program.execution_graph.phases.empty()) {
        return;
    }
    for (const auto& handler : program.execution_graph.handlers) {
        const bool uses_set = std::ranges::any_of(handler.contract.commands, [](const InferredHandlerCommand& command) {
            return command.kind == HandlerCommandKind::Set;
        });
        if (uses_set) {
            errors_.error(handler.location,
                          "`set` requires the graph-driven phase scheduler (this program declares no `pub phase`); "
                          "the legacy frame path has no activation commit to apply the patch at");
        }
    }
}

}  // namespace cactus
