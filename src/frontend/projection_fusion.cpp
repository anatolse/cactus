#include "frontend/projection_fusion.hpp"

#include "frontend/archetype_reachability.hpp"
#include "frontend/execution_graph_scheduler.hpp"
#include "frontend/keep_inputs.hpp"
#include "frontend/single_traits.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <deque>
#include <ranges>
#include <string>
#include <tuple>
#include <unordered_map>

namespace cactus {

std::unordered_set<SymbolId> frame_only_traits(const DecoratedProgram& program) {
    std::unordered_set<SymbolId> projected;
    std::unordered_set<SymbolId> owned;
    for (const auto& handler : program.execution_graph.handlers) {
        const auto& projects = handler.contract.projects;
        projected.insert(projects.begin(), projects.end());
        // A projection is also a write of its handler.
        for (const auto& trait :
             handler.contract.writes | std::views::filter([&](const SymbolId& t) { return !projects.contains(t); })) {
            owned.insert(trait);
        }
        for (const auto& command : handler.contract.commands) {
            if (command.kind == HandlerCommandKind::Add && command.target.has_value()) {
                owned.insert(*command.target);
            }
        }
    }
    for (const auto& node : program.persistence.archetypes) {
        for (const auto& baseline : node.baseline_traits) {
            owned.insert(baseline.trait);
        }
    }
    const auto singles = single_trait_ids(program);
    owned.insert(singles.begin(), singles.end());
    const auto native = native_created_traits();
    std::erase_if(projected, [&](const SymbolId& trait) {
        return owned.contains(trait) || native.contains(make_canonical_id(trait));
    });
    return projected;
}

const FusionPlan* fusion_plan_of(const DecoratedProgram& program, const SymbolId& trait) {
    const auto found = std::ranges::find(program.fusion, trait, &FusionPlan::trait);
    return found == program.fusion.end() ? nullptr : &*found;
}

bool is_fused_projector(const DecoratedProgram& program, const HandlerIdentity& handler) {
    return std::ranges::contains(program.fusion, handler, &FusionPlan::projector);
}

std::vector<const FusionPlan*> fused_reads_of(const DecoratedProgram& program, const HandlerIdentity& reader) {
    std::vector<const FusionPlan*> plans;
    for (const auto& plan : program.fusion) {
        if (std::ranges::contains(plan.readers, reader)) {
            plans.push_back(&plan);
        }
    }
    return plans;
}

namespace {

using HandlerSet = std::unordered_set<HandlerIdentity, HandlerIdentityHash>;
using Edges      = std::unordered_map<HandlerIdentity, std::vector<HandlerIdentity>, HandlerIdentityHash>;

// Extern rules whose picture reads the backend lowers itself, through a fallback it can replace.
bool lowered_picture_reader(const SymbolId& rule) {
    static const std::array<SymbolId, 7> kReaders{
        make_symbol_id(SymbolKind::Rule, "std.render.meshes", "MeshRenderer"),
        make_symbol_id(SymbolKind::Rule, "std.render.meshes", "BillboardRenderer"),
        make_symbol_id(SymbolKind::Rule, "std.render.meshes", "PointLightRender"),
        make_symbol_id(SymbolKind::Rule, "std.render.meshes", "DirectionalLightRender"),
        make_symbol_id(SymbolKind::Rule, "std.render.models", "ModelRender"),
        make_symbol_id(SymbolKind::Rule, "std.render.text", "TextRenderer2D"),
        make_symbol_id(SymbolKind::Rule, "std.render.text", "TextRenderer3D"),
    };
    return std::ranges::contains(kReaders, rule);
}

// The backend reads these outside any handler (the 3D camera follows the drawn pose).
bool read_by_backend(const SymbolId& trait) {
    return trait == make_symbol_id(SymbolKind::Trait, "std.transform.volume", "DrawnPose");
}

const EventHandlerNode* find_handler(const RuleNode& rule, const ResolvedHandlerTrigger& trigger) {
    const auto found = std::ranges::find(rule.handlers, std::optional(trigger), &EventHandlerNode::resolved_trigger);
    return found == rule.handlers.end() ? nullptr : &*found;
}

bool projects_on_own_row(const InferredProjection& projection) {
    return std::ranges::all_of(projection.entities,
                               [](const EntityTarget& target) { return target.kind == EntityTargetKind::Self; });
}

bool names_in(const NamedFieldTable& table, const SymbolId& trait) {
    return std::ranges::any_of(table, [&](const auto& entry) { return entry.second.contains(trait); });
}

bool scans(const HandlerContract& contract, const SymbolId& trait) {
    return std::ranges::any_of(contract.world_scans,
                               [&](const WorldScan& scan) { return std::ranges::contains(scan.filter, trait); });
}

// Each handler run visits one row of a unary domain, all of it.
bool single_row_rule(const RuleNode& rule) {
    return !rule.pairs.has_value() && !rule.rows.has_value() && !rule.cells.has_value() && !rule.limit.has_value() &&
           !rule.reduce.has_value() && !rule.keep.has_value() && !rule.repeat.has_value();
}

bool filter_alias(const RuleNode& rule, const std::string& name) {
    return std::ranges::any_of(rule.filter.entries, [&](const FilterEntry& entry) { return entry.alias == name; });
}

// The value depends only on the row's own traits, constants and literals.
struct OwnRowPure {
    const RuleNode* rule = nullptr;

    bool operator()(const ExprNode& expr) const {
        return std::visit([&](const auto& node) { return (*this)(node); }, expr.expr);
    }
    bool operator()(const LiteralExpr& /*node*/) const {
        return true;
    }
    bool operator()(const IdentExpr& node) const {
        return node.resolved_const_id.has_value() ||
               (!node.resolved_entity_id.has_value() && !node.template_slot.has_value() && filter_alias(*rule, node.name));
    }
    bool operator()(const MemberExpr& node) const {
        if (node.resolved_entity_id.has_value() || node.resolved_phase_dt.has_value()) {
            return false;
        }
        return node.resolved_const_id.has_value() || node.resolved_enum_member.has_value() ||
               node.resolved_asset_id.has_value() || (*this)(*node.object);
    }
    bool operator()(const BinaryExpr& node) const {
        return (*this)(*node.left) && (*this)(*node.right);
    }
    bool operator()(const UnaryExpr& node) const {
        return (*this)(*node.operand);
    }
    bool operator()(const CallExpr& node) const {
        return std::ranges::all_of(node.args, [&](const auto& arg) { return (*this)(*arg); });
    }
    bool operator()(const IfExpr& node) const {
        return (*this)(*node.condition) && (*this)(*node.then_expr) && (*this)(*node.else_expr);
    }
    bool operator()(const MatchExpr& node) const {
        return !node.on_state_slot && (*this)(*node.subject) &&
               std::ranges::all_of(node.arms, [&](const MatchArm& arm) { return (*this)(*arm.body); });
    }
    bool operator()(const ListExpr& node) const {
        return std::ranges::all_of(node.elements, [&](const auto& element) { return (*this)(*element); });
    }
    bool operator()(const SelfExpr& /*node*/) const {
        return false;
    }
    bool operator()(const SpawnExpr& /*node*/) const {
        return false;
    }
    bool operator()(const QueryCallExpr& /*node*/) const {
        return false;
    }
    bool operator()(const TraitAccessExpr& /*node*/) const {
        return false;
    }
    bool operator()(const RelationTestExpr& /*node*/) const {
        return false;
    }
};

// Whether `expr` names `alias`, the binding of a fused trait.
bool names_alias(const ExprNode& expr, const std::string& alias) {
    bool found = false;
    const auto visit = [&](this const auto& self, const ExprNode& node) -> void {
        if (found) {
            return;
        }
        if (const auto* ident = std::get_if<IdentExpr>(&node.expr); ident != nullptr) {
            found = ident->name == alias;
            return;
        }
        if (const auto* member = std::get_if<MemberExpr>(&node.expr); member != nullptr) {
            self(*member->object);
        } else if (const auto* binary = std::get_if<BinaryExpr>(&node.expr); binary != nullptr) {
            self(*binary->left);
            self(*binary->right);
        } else if (const auto* unary = std::get_if<UnaryExpr>(&node.expr); unary != nullptr) {
            self(*unary->operand);
        } else if (const auto* call = std::get_if<CallExpr>(&node.expr); call != nullptr) {
            std::ranges::for_each(call->args, [&](const auto& arg) { self(*arg); });
        } else {
            // Any other form is treated as naming it.
            found = !std::holds_alternative<LiteralExpr>(node.expr);
        }
    };
    visit(expr);
    return found;
}

bool phase_runs_once_per_frame(const PhasePlan& phase) {
    return !phase.every_seconds.has_value() && !phase.rate.has_value() && !phase.max_repetitions.has_value();
}

class FusionPlanner {
public:
    explicit FusionPlanner(DecoratedProgram& program)
        : program_(&program)
        , graph_(&program.execution_graph)
        , rules_(rules_by_id(program.ast)) {
        for (const auto& handler : graph_->handlers) {
            nodes_.emplace(handler.identity, &handler);
        }
        for (const auto& edge : graph_->schedule_edges) {
            after_[edge.before].push_back(edge.after);
            before_[edge.after].push_back(edge.before);
        }
        for (const auto& flow : graph_->event_flows) {
            delivers_[flow.producer].push_back(flow.consumer);
        }
        for (const auto& flow : graph_->lifecycle_flows) {
            delivers_[flow.producer].push_back(flow.consumer);
        }
    }

    void plan() {
        if (program_->ast == nullptr || !program_->reachability.derived) {
            return;
        }
        const auto frame_only = frame_only_traits(*program_);
        std::vector<FusionPlan> plans;
        for (const auto& handler : graph_->handlers) {
            auto plan = candidate(handler);
            if (plan.has_value() && frame_only.contains(plan->trait) && !read_by_backend(plan->trait) &&
                fusable(*plan)) {
                plans.push_back(std::move(*plan));
            }
        }
        // One plan per trait: the broadest domain, usually the plain case that excludes what drives the others.
        std::ranges::sort(plans, {}, [](const FusionPlan& plan) {
            return std::tuple(make_canonical_id(plan.trait),
                              plan.selection.size(),
                              -static_cast<std::ptrdiff_t>(plan.exclusion.size()),
                              plan.projector.canonical_id());
        });
        for (auto& plan : plans) {
            if (program_->fusion.empty() || program_->fusion.back().trait != plan.trait) {
                program_->fusion.push_back(std::move(plan));
            }
        }
    }

private:
    [[nodiscard]] const PhasePlan* phase_of(const HandlerIdentity& handler) const {
        if (handler.trigger.kind != HandlerTriggerKind::Phase) {
            return nullptr;
        }
        const auto found = std::ranges::find(graph_->phases, handler.trigger.symbol, &PhasePlan::phase);
        return found == graph_->phases.end() ? nullptr : &*found;
    }

    [[nodiscard]] const RuleNode* rule_of(const SymbolId& rule) const {
        const auto found = rules_.find(rule);
        return found == rules_.end() ? nullptr : found->second;
    }

    // One unary phase handler, one `project T` statement onto its own row, each field own-row and pure.
    [[nodiscard]] std::optional<FusionPlan> candidate(const HandlerNode& handler) const {
        const auto& contract = handler.contract;
        const auto* phase    = phase_of(handler.identity);
        if (handler.implementation != HandlerImplementationKind::Cactus || phase == nullptr ||
            !phase_runs_once_per_frame(*phase) || contract.domain_kind != HandlerDomainKind::Unary ||
            contract.projects.size() != 1) {
            return std::nullopt;
        }
        const auto* rule      = rule_of(handler.identity.rule);
        const auto* event     = rule == nullptr ? nullptr : find_handler(*rule, handler.identity.trigger);
        const auto* statement = event == nullptr || event->body.size() != 1
                                    ? nullptr
                                    : std::get_if<ProjectTraitStmt>(&event->body.front()->stmt);
        if (statement == nullptr || statement->target_expr.has_value() || !statement->resolved_trait_id.has_value() ||
            !plain_rule(*rule) || !plain_contract(contract, *statement->resolved_trait_id)) {
            return std::nullopt;
        }
        const OwnRowPure pure{.rule = rule};
        if (!std::ranges::all_of(statement->args, [&](const FieldAssignment& arg) { return pure(*arg.value); }) ||
            ranged(*statement->resolved_trait_id)) {
            return std::nullopt;
        }
        return FusionPlan{.trait      = *statement->resolved_trait_id,
                          .projector  = handler.identity,
                          .rule       = rule,
                          .statement  = statement,
                          .selection  = contract.selection,
                          .exclusion  = contract.exclusion,
                          .readers    = {}};
    }

    static bool plain_rule(const RuleNode& rule) {
        return single_row_rule(rule) && !rule.where_clause.has_value() && !rule.when_clause.has_value() &&
               rule.order_by.empty();
    }

    static bool plain_contract(const HandlerContract& contract, const SymbolId& trait) {
        const std::unordered_set<SymbolId> domain(contract.selection.begin(), contract.selection.end());
        const auto own_read = [&](const SymbolId& read) {
            return read == trait || (domain.contains(read) && contract.own_row_traits.contains(read));
        };
        const auto domain_or_excluded = [&](const SymbolId& observed) {
            return domain.contains(observed) || std::ranges::contains(contract.exclusion, observed);
        };
        return contract.projects.contains(trait) && std::ranges::all_of(contract.projections, projects_on_own_row) &&
               std::ranges::all_of(contract.writes, [&](const SymbolId& write) { return write == trait; }) &&
               std::ranges::all_of(contract.reads, own_read) &&
               std::ranges::all_of(contract.observed_membership, domain_or_excluded) && contract.named_reads.empty() &&
               contract.named_writes.empty() && contract.world_scans.empty() && contract.key_lookups.empty() &&
               contract.commands.empty() && contract.emits.empty() && contract.effects.empty() &&
               contract.native_spawns.empty() && contract.pair_bindings.empty();
    }

    [[nodiscard]] bool ranged(const SymbolId& trait) const {
        const auto found = program_->traits.find(make_canonical_id(trait));
        if (found == program_->traits.end()) {
            return true;
        }
        return std::ranges::any_of(found->second.fields, [](const ResolvedField& field) {
            return field.range.has_value() || field.clamp.has_value();
        });
    }

    // Every other handler that names the trait either projects it onto a disjoint domain or reads it on its own row.
    [[nodiscard]] bool fusable(FusionPlan& plan) const {
        const auto& projector = nodes_.at(plan.projector)->contract;
        for (const auto& handler : graph_->handlers) {
            if (handler.identity == plan.projector || !names_trait(handler, plan.trait)) {
                continue;
            }
            if (handler.contract.projects.contains(plan.trait)) {
                if (!disjoint_projector(handler, projector, plan.trait)) {
                    return false;
                }
                continue;
            }
            if (!fusable_reader(handler, plan.trait) || !runs_after(plan.projector, handler.identity) ||
                window_changes_inputs(plan, handler.identity)) {
                return false;
            }
            plan.readers.push_back(handler.identity);
        }
        std::ranges::sort(plan.readers, {}, &HandlerIdentity::canonical_id);
        return !plan.readers.empty();
    }

    static bool names_trait(const HandlerNode& handler, const SymbolId& trait) {
        const auto& contract = handler.contract;
        const auto lifecycle = (handler.identity.trigger.kind == HandlerTriggerKind::TraitAdded ||
                                handler.identity.trigger.kind == HandlerTriggerKind::TraitRemoved) &&
                               handler.identity.trigger.symbol == trait;
        return lifecycle || contract.reads.contains(trait) || contract.writes.contains(trait) ||
               contract.projects.contains(trait) || contract.observes_membership(trait) ||
               contract.own_row_traits.contains(trait) ||
               std::ranges::contains(contract.bound_reads, trait, &BoundTraitAccess::trait) ||
               names_in(contract.named_reads, trait) || names_in(contract.named_writes, trait) ||
               scans(contract, trait) ||
               std::ranges::any_of(contract.commands, [&](const InferredHandlerCommand& command) {
                   return command.target == trait;
               });
    }

    [[nodiscard]] bool disjoint_projector(const HandlerNode& other,
                                          const HandlerContract& projector,
                                          const SymbolId& trait) const {
        const auto& contract = other.contract;
        const bool own_rows  = std::ranges::all_of(contract.projections, [&](const InferredProjection& projection) {
            return projection.trait != trait || projects_on_own_row(projection);
        });
        return own_rows && contract.domain_kind == HandlerDomainKind::Unary &&
               !std::ranges::contains(contract.selection, trait) && !std::ranges::contains(contract.exclusion, trait) &&
               !contract.observed_membership.contains(trait) &&
               proven_disjoint_domains(program_->reachability, contract, projector);
    }

    // A phase pass, drawing rule or lowered renderer that reads the trait only on its own row.
    [[nodiscard]] bool fusable_reader(const HandlerNode& handler, const SymbolId& trait) const {
        const auto& contract = handler.contract;
        const bool plain_use = handler.identity.trigger.kind == HandlerTriggerKind::Phase &&
                               !names_in(contract.named_reads, trait) && !names_in(contract.named_writes, trait) &&
                               contract.domain_kind == HandlerDomainKind::Unary && contract.pair_bindings.empty() &&
                               !contract.writes.contains(trait) && !contract.projects.contains(trait) &&
                               !std::ranges::contains(contract.exclusion, trait) &&
                               !std::ranges::contains(contract.bound_reads, trait, &BoundTraitAccess::trait) &&
                               !scans(contract, trait);
        if (!plain_use) {
            return false;
        }
        if (handler.implementation == HandlerImplementationKind::External) {
            return lowered_picture_reader(handler.identity.rule) && !std::ranges::contains(contract.selection, trait);
        }
        const auto* rule = rule_of(handler.identity.rule);
        return rule != nullptr && std::ranges::contains(contract.selection, trait) &&
               contract.own_row_traits.contains(trait) && single_row_rule(*rule) && !keys_read(*rule, trait);
    }

    static bool keys_read(const RuleNode& rule, const SymbolId& trait) {
        const auto entry = std::ranges::find(rule.filter.entries, std::optional(trait), &FilterEntry::resolved_trait_id);
        if (entry == rule.filter.entries.end() || !entry->alias.has_value()) {
            return false;
        }
        return std::ranges::any_of(
            rule.order_by, [&](const SortKey& key) { return names_alias(*key.expression, *entry->alias); });
    }

    [[nodiscard]] static HandlerSet reach(const HandlerIdentity& start, const Edges& edges) {
        HandlerSet seen;
        std::deque<HandlerIdentity> queue{start};
        while (!queue.empty()) {
            const auto current = queue.front();
            queue.pop_front();
            const auto found = edges.find(current);
            if (found == edges.end()) {
                continue;
            }
            for (const auto& next : found->second) {
                if (seen.insert(next).second) {
                    queue.push_back(next);
                }
            }
        }
        return seen;
    }

    // `later` follows `earlier` in the frame's phase order.
    [[nodiscard]] bool phase_follows(const SymbolId& later, const SymbolId& earlier) const {
        std::unordered_set<SymbolId> seen;
        std::deque<SymbolId> queue{later};
        while (!queue.empty()) {
            const auto current = queue.front();
            queue.pop_front();
            const auto found = std::ranges::find(graph_->phases, current, &PhasePlan::phase);
            if (found == graph_->phases.end()) {
                continue;
            }
            for (const auto& upstream : found->completion_dependencies) {
                if (upstream == earlier) {
                    return true;
                }
                if (seen.insert(upstream).second) {
                    queue.push_back(upstream);
                }
            }
        }
        return false;
    }

    // Every run of `reader` in a frame comes after the projector's run of that frame.
    [[nodiscard]] bool runs_after(const HandlerIdentity& projector, const HandlerIdentity& reader) const {
        const auto* first  = phase_of(projector);
        const auto* second = phase_of(reader);
        if (first == nullptr || second == nullptr || !first->runtime_root.has_value() ||
            first->runtime_root != second->runtime_root ||
            make_canonical_id(*first->runtime_root) != "std.core.frame") {
            return false;
        }
        if (first == second) {
            return reach(projector, after_).contains(reader);
        }
        return phase_follows(second->phase, first->phase);
    }

    // A handler that may run between the projector and `reader`, or commit after the projector, changes
    // the rows of its domain or the values its fields read.
    [[nodiscard]] bool window_changes_inputs(const FusionPlan& plan, const HandlerIdentity& reader) const {
        std::unordered_set<SymbolId> inputs(plan.selection.begin(), plan.selection.end());
        inputs.insert(plan.exclusion.begin(), plan.exclusion.end());
        const auto* first        = phase_of(plan.projector);
        const auto* second       = phase_of(reader);
        const auto before_first  = reach(plan.projector, before_);
        const auto after_reader  = reach(reader, after_);
        HandlerSet window;
        for (const auto& handler : graph_->handlers) {
            const auto& identity = handler.identity;
            const auto* phase    = phase_of(identity);
            if (identity == plan.projector || identity == reader || phase == nullptr) {
                continue;
            }
            // Commands and accumulations of the projector's phase commit after it ran.
            if (phase == first && defers_input_changes(handler.contract, inputs)) {
                return true;
            }
            const bool past_projector = phase == first ? !before_first.contains(identity)
                                                       : phase_follows(phase->phase, first->phase) || phase == second;
            const bool before_reader  = phase == second ? !after_reader.contains(identity)
                                                        : phase_follows(second->phase, phase->phase) || phase == first;
            if (past_projector && before_reader) {
                window.insert(identity);
            }
        }
        // Event and lifecycle handlers the window's handlers deliver to run inside it too.
        HandlerSet reached = window;
        for (const auto& handler : window) {
            const auto delivered = reach(handler, delivers_);
            reached.insert(delivered.begin(), delivered.end());
        }
        return std::ranges::any_of(reached, [&](const HandlerIdentity& identity) {
            const auto found = nodes_.find(identity);
            return identity != plan.projector && found != nodes_.end() &&
                   changes_inputs(found->second->contract, inputs);
        });
    }

    static bool defers_input_changes(const HandlerContract& contract, const std::unordered_set<SymbolId>& inputs) {
        const auto accumulates = std::ranges::any_of(contract.write_kinds, [&](const auto& entry) {
            return inputs.contains(entry.first) && std::ranges::any_of(entry.second, [](const auto& field) {
                       return field.second.kind == WriteKind::Accum;
                   });
        });
        return accumulates || commands_change(contract, inputs);
    }

    static bool commands_change(const HandlerContract& contract, const std::unordered_set<SymbolId>& inputs) {
        return !contract.native_spawns.empty() ||
               std::ranges::any_of(contract.commands, [&](const InferredHandlerCommand& command) {
                   return command.kind == HandlerCommandKind::Spawn ||
                          (command.kind != HandlerCommandKind::Destroy && command.target.has_value() &&
                           inputs.contains(*command.target));
               });
    }

    static bool changes_inputs(const HandlerContract& contract, const std::unordered_set<SymbolId>& inputs) {
        const auto touches = [&](const SymbolId& trait) { return inputs.contains(trait); };
        return std::ranges::any_of(contract.writes, touches) || std::ranges::any_of(contract.projects, touches) ||
               commands_change(contract, inputs);
    }

    DecoratedProgram* program_;
    const ExecutionGraph* graph_;
    std::unordered_map<SymbolId, const RuleNode*> rules_;
    std::unordered_map<HandlerIdentity, const HandlerNode*, HandlerIdentityHash> nodes_;
    Edges after_;
    Edges before_;
    Edges delivers_;
};

}  // namespace

void plan_projection_fusion(DecoratedProgram& program) {
    program.fusion.clear();
    FusionPlanner(program).plan();
}

}  // namespace cactus
