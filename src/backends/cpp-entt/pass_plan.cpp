#include "backends/cpp-entt/pass_plan.hpp"

#include "common/ast_expressions.hpp"
#include "common/codegen_error.hpp"
#include "frontend/pair_plans.hpp"
#include "frontend/projection_fusion.hpp"
#include "frontend/trait_writers.hpp"
#include "frontend/tree_walks.hpp"

#include "backends/cpp-entt/type_utils.hpp"

#include <algorithm>
#include <functional>
#include <iterator>
#include <span>
#include <utility>

namespace cactus {
namespace {

// A spatial pair pass whose plan bounds the binding other than `group` by its
// own fixed values can keep that binding in a SpatialBindingIndex3D.
std::optional<SpatialIndexPlan> spatial_index_plan(const RuleNode& rule,
                                                   const HandlerContract* contract,
                                                   const DecoratedProgram& program,
                                                   std::size_t group) {
    if (!program.index_pair_joins || contract == nullptr || !contract->spatial_join.has_value() ||
        !rule.pairs.has_value() || contract->pair_bindings.size() != 2) {
        return std::nullopt;
    }
    const auto& join = *contract->spatial_join;
    if (join.dimension != SpatialJoinDimension::Volume3D) {
        return std::nullopt;
    }
    SpatialIndexPlan plan;
    plan.indexed       = 1 - group;
    plan.indexed_shape = join.left.binding_index == plan.indexed ? &join.left : &join.right;
    plan.query_shape   = join.left.binding_index == plan.indexed ? &join.right : &join.left;
    if (plan.indexed_shape->binding_index != plan.indexed || plan.query_shape->binding_index != group ||
        plan.indexed_shape->kind == SpatialShapeKind::SweptCollider) {
        return std::nullopt;
    }
    const auto& member_writers = contract->member_writers.at(plan.indexed);
    if (!member_writers.has_value()) {
        return std::nullopt;
    }
    const auto& proxy_traits = member_writers->bound_traits;
    plan.writers             = member_writers->writers;
    const auto& required     = contract->pair_bindings[plan.indexed].required_traits;
    const auto covers_all    = [&](const std::vector<SymbolId>& set) {
        return std::ranges::all_of(set, [&](const SymbolId& trait) { return std::ranges::contains(required, trait); });
    };
    if (std::ranges::any_of(plan.writers.target_sets, covers_all)) {
        return std::nullopt;
    }
    plan.watched  = required;
    plan.required = required;
    std::ranges::copy(contract->pair_bindings[plan.indexed].excluded_traits, std::back_inserter(plan.watched));
    std::ranges::copy(proxy_traits, std::back_inserter(plan.watched));
    for (const auto& set : plan.writers.target_sets) {
        std::ranges::copy(set, std::back_inserter(plan.watched));
    }
    std::ranges::sort(plan.watched, std::less{}, [](const SymbolId& trait) { return make_canonical_id(trait); });
    const auto [first, last] = std::ranges::unique(plan.watched);
    plan.watched.erase(first, last);
    return plan;
}

// The dense layout of a key whose parts all address known ranges with at most
// one block entity; nullopt when the key must be hashed.
std::optional<DenseKeyShape> dense_key_shape(const std::vector<EqualityKeyPart>& parts,
                                             const DecoratedProgram& program) {
    if (program.force_hashed_keys) {
        return std::nullopt;
    }
    DenseKeyShape shape;
    std::vector<std::size_t> entities;
    for (std::size_t index = 0; index < parts.size(); ++index) {
        const auto& key = *parts[index].key;
        switch (key.domain) {
            case KeyDomain::Unbounded:
                return std::nullopt;
            case KeyDomain::Entity:
                entities.push_back(index);
                break;
            case KeyDomain::RangedByContainer:
                if (shape.ranged != nullptr &&
                    (shape.ranged->trait != key.trait || shape.ranged->container != key.container)) {
                    return std::nullopt;
                }
                shape.ranged = &key;
                shape.values.push_back(index);
                break;
            case KeyDomain::Finite:
                shape.values.push_back(index);
                break;
        }
    }
    for (const auto index : entities) {
        const auto& key = *parts[index].key;
        const bool names_container =
            shape.ranged != nullptr && key.trait == shape.ranged->trait && key.field == shape.ranged->container;
        if (shape.block_part.has_value() || (shape.ranged != nullptr && !names_container)) {
            return std::nullopt;
        }
        shape.block_part = index;
    }
    return shape;
}

std::optional<EqualityIndexPlan> equality_index_plan(const RuleNode& rule,
                                                     const HandlerContract* contract,
                                                     const DecoratedProgram& program) {
    if (!rule.pairs.has_value() || !program.index_pair_joins || contract == nullptr ||
        !contract->equality_join.has_value() || !rule.where_clause.has_value()) {
        return std::nullopt;
    }
    const auto& join = *contract->equality_join;
    const auto side  = [&](const EqualityJoinKey& key, const ExprPath& path) {
        return resolve_expr_path(*rule.where_clause->predicates.at(key.predicate_index), path);
    };
    EqualityIndexPlan plan;
    plan.indexed        = join.lookup_sides.front();
    const auto add_part = [&](const EqualityJoinKey& key) {
        plan.parts.push_back(EqualityKeyPart{.member = side(key, key.member), .key = &key});
    };
    std::ranges::for_each(join.keys, add_part);
    if (!join.branches.empty()) {
        std::ranges::for_each(join.branches.front(), add_part);
    }
    const auto lookup = [&](std::span<const EqualityJoinKey> branch) {
        EqualityLookup queries;
        for (const auto& key : join.keys) {
            queries.push_back(side(key, key.query));
        }
        for (const auto& key : branch) {
            queries.push_back(side(key, key.query));
        }
        return queries;
    };
    if (join.branches.empty()) {
        plan.lookups.push_back(lookup({}));
    }
    for (const auto& branch : join.branches) {
        plan.lookups.push_back(lookup(branch));
    }
    const auto missing = [](const ExprNode* expr) { return expr == nullptr; };
    if (std::ranges::any_of(plan.parts, missing, &EqualityKeyPart::member) ||
        std::ranges::any_of(plan.lookups,
                            [&](const EqualityLookup& queries) { return std::ranges::any_of(queries, missing); })) {
        return std::nullopt;
    }
    const auto& indexed_name = rule.pairs->bindings.at(plan.indexed).name;
    const auto identity      = std::ranges::find_if(plan.parts, [&](const EqualityKeyPart& part) {
        const auto* ident = std::get_if<IdentExpr>(&part.member->expr);
        return ident != nullptr && ident->name == indexed_name;
    });
    if (identity != plan.parts.end()) {
        plan.identity = static_cast<std::size_t>(identity - plan.parts.begin());
        return plan;
    }
    plan.dense = dense_key_shape(plan.parts, program);
    return plan;
}

// The plan a pass enumerates its tuples by, or null when it runs the full product.
const PairPlan* planned_pass(const HandlerContract* contract, const DecoratedProgram& program, PairPlanKind kind) {
    return program.index_pair_joins && contract != nullptr && contract->pair_plan.kind == kind ? &contract->pair_plan
                                                                                               : nullptr;
}

const GridRegionPlan* grid_region_plan(const HandlerContract* contract, const DecoratedProgram& program) {
    const auto* planned = planned_pass(contract, program, PairPlanKind::GridRegion);
    return planned == nullptr || !planned->grid.has_value() || planned->grid->region_binding != 1 ||
                   program.force_hashed_keys
               ? nullptr
               : &*planned->grid;
}

JoinMethod equality_method(const EqualityIndexPlan& plan) {
    if (plan.identity.has_value()) {
        return JoinMethod::Identity;
    }
    return plan.dense.has_value() ? JoinMethod::DenseIndex : JoinMethod::HashedIndex;
}

// Whether the one key equates `Parent.parent` of both bindings.
bool joins_siblings(const std::optional<EqualityIndexPlan>& plan, const DecoratedProgram& program) {
    return plan.has_value() && !program.force_hashed_keys && plan->parts.size() == 1 && plan->lookups.size() == 1 &&
           parent_link_holder(*plan->parts.front().member).has_value() &&
           parent_link_holder(*plan->lookups.front().front()).has_value();
}

// The join of a pair pass that reduces: an index may keep either binding.
void plan_reduced_join(PassPlan& plan,
                       const RuleNode& rule,
                       const HandlerContract* contract,
                       const DecoratedProgram& program) {
    if (contract != nullptr && contract->reduction.has_value() && contract->reduction->group_binding.has_value()) {
        plan.spatial = spatial_index_plan(rule, contract, program, *contract->reduction->group_binding);
    }
    if (plan.spatial.has_value()) {
        plan.join = JoinMethod::StaticStore;
        return;
    }
    plan.equality = equality_index_plan(rule, contract, program);
    if (plan.equality.has_value()) {
        plan.join = equality_method(*plan.equality);
    }
    const bool keyed = contract != nullptr && contract->equality_join.has_value();
    if (program.index_pair_joins && contract != nullptr && folds_in_one_walk(*contract) &&
        plan.equality.has_value() == keyed) {
        plan.join = joins_siblings(plan.equality, program) ? JoinMethod::SiblingFold : JoinMethod::PrefixFold;
    }
}

// The join of a pair pass that runs per tuple: the left snapshot drives it, so an index
// keeps the right binding.
void plan_tuple_join(PassPlan& plan,
                     const RuleNode& rule,
                     const HandlerContract* contract,
                     const DecoratedProgram& program) {
    plan.grid = grid_region_plan(contract, program);
    if (spatial_join_root(rule, contract) != nullptr) {
        plan.spatial = spatial_index_plan(rule, contract, program, 0);
        plan.join    = plan.spatial.has_value() ? JoinMethod::StaticStore : JoinMethod::Sap;
        return;
    }
    if (auto equality = equality_index_plan(rule, contract, program); equality.has_value() && equality->indexed == 1) {
        plan.join     = equality_method(*equality);
        plan.equality = std::move(equality);
        return;
    }
    if (const auto* rows = planned_pass(contract, program, PairPlanKind::RelationRows);
        rows != nullptr && rows->rows.has_value()) {
        plan.pair_plan = rows;
        plan.join      = JoinMethod::RelationRows;
    } else if (const auto* branches = planned_pass(contract, program, PairPlanKind::Union); branches != nullptr) {
        plan.pair_plan = branches;
        plan.join      = JoinMethod::Union;
    } else {
        plan.join = plan.grid != nullptr ? JoinMethod::GridRegion : JoinMethod::NestedLoop;
    }
}

void plan_pair_join(PassPlan& plan,
                    const RuleNode& rule,
                    const HandlerContract* contract,
                    const DecoratedProgram& program) {
    if (rule.reduce.has_value()) {
        plan_reduced_join(plan, rule, contract, program);
        if (plan.join != JoinMethod::None) {
            return;
        }
        if (spatial_join_root(rule, contract) != nullptr) {
            plan.join = JoinMethod::Sap;
            return;
        }
    }
    plan_tuple_join(plan, rule, contract, program);
}

// A pass over relation rows: two row bindings join through their ends; one is scanned,
// or looked up by the end a `where:` equates with the entity binding.
void plan_row_join(PassPlan& plan, const RuleNode& rule, const DecoratedProgram& program) {
    std::vector<std::pair<bool, std::optional<SymbolId>>> bindings;  // is a row, its relation
    if (rule.pairs.has_value()) {
        for (const auto& binding : rule.pairs->bindings) {
            bindings.emplace_back(binding.is_row(), binding.resolved_relation_id);
        }
    }
    if (rule.rows.has_value()) {
        bindings.emplace_back(true, rule.rows->relation);
    }
    if (bindings.size() == 2 && bindings[0].first && bindings[1].first) {
        plan.rows = PassRows::JoinedRows;
        plan.join = JoinMethod::RowJoin;
        return;
    }
    plan.rows               = PassRows::RelationRows;
    const bool unary        = bindings.size() == 1;
    const bool row_first    = unary || bindings[0].first;
    const auto& relation    = bindings[row_first ? 0 : 1].second;
    const auto* declaration = relation.has_value() ? EnttCodegenUtils::find_relation(program, *relation) : nullptr;
    const bool keyed        = declaration != nullptr && declaration->derived_by_key();
    const bool looked_up    = unary ? keyed : (!row_first || keyed);
    plan.join = find_row_end_join(rule).has_value() && looked_up ? JoinMethod::RowEndLookup : JoinMethod::RowScan;
}

// The first top-level `where:` conjunct `R(n, self)` or `R(self, n)` of a stored relation.
std::optional<HeldConjunct> held_conjunct(const RuleNode& rule, const DecoratedProgram& program) {
    if (!rule.where_clause.has_value()) {
        return std::nullopt;
    }
    const auto& predicates = rule.where_clause->predicates;
    for (std::size_t index = 0; index < predicates.size(); ++index) {
        for (const auto& path : chain_paths(*predicates[index], {}, "and")) {
            const auto* test = std::get_if<RelationTestExpr>(&resolve_expr_path(*predicates[index], path)->expr);
            if (test == nullptr || test->from == nullptr || test->to == nullptr) {
                continue;
            }
            const auto* declaration = EnttCodegenUtils::find_relation(program, test->relation);
            if (declaration == nullptr || declaration->derivation.has_value()) {
                continue;
            }
            const bool self_to   = std::holds_alternative<SelfExpr>(test->to->expr);
            const bool self_from = std::holds_alternative<SelfExpr>(test->from->expr);
            if (self_to == self_from || !names_entity(self_to ? *test->from : *test->to)) {
                continue;
            }
            return HeldConjunct{.predicate  = index,
                                .path       = path,
                                .test       = test,
                                .fixed      = self_to ? test->from.get() : test->to.get(),
                                .fixed_from = self_to};
        }
    }
    return std::nullopt;
}

// A unary pass with no key order, limit or fused read may visit only the rows a held conjunct admits.
bool plan_held_rows(PassPlan& plan, const RuleNode& rule, const DecoratedProgram& program, bool fixed_rows) {
    if (!rule.order_by.empty() || plan.limited || fixed_rows || !plan.fused.empty() || program.always_sort_rows) {
        return false;
    }
    plan.held = held_conjunct(rule, program);
    if (!plan.held.has_value()) {
        return false;
    }
    plan.rows = PassRows::Maintained;
    return true;
}

// The rows of a unary pass over its filter domain.
void plan_filtered_rows(PassPlan& plan,
                        const RuleNode& rule,
                        const std::optional<HandlerIdentity>& identity,
                        const HandlerContract* contract,
                        const DecoratedProgram& program) {
    const bool creation   = plan.order == PassOrder::Creation;
    const bool fixed_rows = contract != nullptr && contract->observes_own_projection();
    if (identity.has_value() && plan_held_rows(plan, rule, program, fixed_rows)) {
        return;
    }
    if (creation && rule.order_by.empty() && !plan.limited && !fixed_rows && identity.has_value()) {
        plan.walked = EnttCodegenUtils::walked_storage(program, rule, *identity);
        if (plan.walked.has_value()) {
            plan.rows = PassRows::StorageWalk;
            return;
        }
    }
    if (!plan.fused.empty()) {
        plan.rows = PassRows::Fused;
    } else if (!rule.order_by.empty()) {
        plan.rows = fixed_rows ? PassRows::SortedSnapshot : PassRows::Sorted;
    } else {
        plan.rows = creation ? PassRows::CreationView : PassRows::View;
    }
}

bool is_row_pass(const RuleNode& rule) {
    return rule.rows.has_value() ||
           (rule.pairs.has_value() && std::ranges::any_of(rule.pairs->bindings, &PairBindingNode::is_row));
}

// Rows of a pass that neither reduces nor keeps, in the order the backend's pass shapes take precedence.
void plan_selected_rows(PassPlan& plan,
                        const RuleNode& rule,
                        bool lifecycle,
                        const std::optional<HandlerIdentity>& identity,
                        const HandlerContract* contract,
                        const DecoratedProgram& program) {
    const bool pair = rule.pairs.has_value() && contract != nullptr && contract->domain_kind == HandlerDomainKind::Pair;
    if (lifecycle) {
        plan.rows = PassRows::Lifecycle;
    } else if (pair) {
        plan.rows = PassRows::PairSnapshots;
        plan_pair_join(plan, rule, contract, program);
    } else if (contract != nullptr && contract->is_selectionless()) {
        plan.rows = PassRows::Selectionless;
    } else if (!rule.filter.entries.empty() || !rule.filter.trait_names.empty()) {
        plan_filtered_rows(plan, rule, identity, contract, program);
    } else {
        plan.rows = PassRows::EntityScan;
    }
}

// Rows and sink of a pass, in the order the backend's pass shapes take precedence.
void plan_shape(PassPlan& plan,
                const RuleNode& rule,
                const EventHandlerNode& handler,
                const std::optional<HandlerIdentity>& identity,
                const HandlerContract* contract,
                const DecoratedProgram& program) {
    const bool lifecycle = handler.has_lifecycle_trigger();
    if (rule.cells.has_value() && !lifecycle) {
        if (rule.keep.has_value()) {
            throw CodegenError(rule.location,
                               "rule '" + rule.name + "' keeps over cells, which the cpp-entt backend cannot run");
        }
        plan.rows = PassRows::Cells;
        plan.sink = rule.reduce.has_value() ? PassSink::Reduce : PassSink::Body;
        return;
    }
    if (is_row_pass(rule) && !lifecycle) {
        plan.sink = rule.keep.has_value() ? PassSink::KeepRelation : PassSink::Body;
        plan_row_join(plan, rule, program);
        return;
    }
    if (rule.reduce.has_value()) {
        plan.sink = PassSink::Reduce;
        plan.rows = rule.pairs.has_value() ? PassRows::PairSnapshots : PassRows::CreationView;
        if (rule.pairs.has_value()) {
            plan_pair_join(plan, rule, contract, program);
        }
        return;
    }
    if (rule.keep.has_value()) {
        const bool relation = !rule.keep->arguments.empty();
        plan.sink           = relation ? PassSink::KeepRelation : PassSink::Keep;
        plan.rows           = relation ? PassRows::PairSnapshots : PassRows::CreationView;
        if (relation) {
            plan_pair_join(plan, rule, contract, program);
        }
        return;
    }
    plan_selected_rows(plan, rule, lifecycle, identity, contract, program);
}

std::optional<HandlerIdentity> identity_of(const RuleNode& rule, const std::optional<ResolvedHandlerTrigger>& trigger) {
    if (!rule.resolved_rule_id.has_value() || !trigger.has_value()) {
        return std::nullopt;
    }
    return HandlerIdentity{.rule = *rule.resolved_rule_id, .trigger = *trigger};
}

}  // namespace

PassPlan plan_pass(const RuleNode& rule,
                   const EventHandlerNode& handler,
                   const HandlerContract* contract,
                   const DecoratedProgram& program) {
    const auto identity = identity_of(rule, handler.resolved_trigger);
    PassPlan plan;
    if (const auto* walk = identity.has_value() ? tree_walk_of(program.execution_graph, *identity) : nullptr;
        walk != nullptr) {
        plan.rows  = PassRows::TreeWalk;
        plan.join  = walk->parents_first ? JoinMethod::Identity : JoinMethod::Children;
        plan.order = PassOrder::Creation;
        plan.sink  = rule.reduce.has_value() ? PassSink::Reduce : PassSink::Body;
        return plan;
    }
    plan.limited = rule.limit.has_value();
    if (!rule.order_by.empty()) {
        plan.order = PassOrder::Sorted;
    } else if (contract != nullptr && contract->iteration_order != IterationOrder::Free) {
        plan.order = PassOrder::Creation;
    }
    if (identity.has_value()) {
        plan.fused = fused_reads_of(program, *identity);
    }
    plan_shape(plan, rule, handler, identity, contract, program);
    return plan;
}

PassPlan plan_drawn_rows(const RuleNode& rule, const DecoratedProgram& program) {
    PassPlan plan;
    plan.order          = PassOrder::Creation;
    const auto identity = identity_of(rule, std::optional{drawing_rule_trigger()});
    if (identity.has_value()) {
        plan.fused = fused_reads_of(program, *identity);
        if (plan_held_rows(plan, rule, program, false)) {
            return plan;
        }
        plan.walked = EnttCodegenUtils::walked_storage(program, rule, *identity);
    }
    if (plan.walked.has_value()) {
        plan.rows = PassRows::StorageWalk;
    } else if (!plan.fused.empty()) {
        plan.rows = PassRows::Fused;
    } else {
        plan.rows = rule.order_by.empty() ? PassRows::View : PassRows::Sorted;
    }
    return plan;
}

std::vector<PassAdvice> pass_advice(const RuleNode& rule, const PassPlan& plan) {
    std::vector<PassAdvice> advice;
    if (plan.join != JoinMethod::HashedIndex || !plan.equality.has_value()) {
        return advice;
    }
    for (const auto& part : plan.equality->parts) {
        const auto& key = *part.key;
        if (key.domain != KeyDomain::Unbounded || !key.trait.has_value()) {
            continue;
        }
        advice.push_back(PassAdvice{
            .location = part.member->location,
            .message  = "pair rule '" + rule.name + "' hashes its equality key on the int field '" +
                        key.trait->local_name + "." + key.field +
                        "': no range fixes it by constants or one container, and a declared `in range(...)` would "
                        "allow dense addressing"});
    }
    return advice;
}

std::string method_text(const PassPlan& plan) {
    switch (plan.join) {
        case JoinMethod::None:
            break;
        case JoinMethod::NestedLoop:
            return "nested loop";
        case JoinMethod::Sap:
            return "SAP";
        case JoinMethod::StaticStore:
            return "shared static store";
        case JoinMethod::DenseIndex:
            return "dense index";
        case JoinMethod::HashedIndex:
            return "hashed index";
        case JoinMethod::Identity:
            return "entity lookup";
        case JoinMethod::RelationRows:
            return "relation rows";
        case JoinMethod::Union:
            return "union";
        case JoinMethod::GridRegion:
            return "grid";
        case JoinMethod::RowScan:
            return "relation rows, scan";
        case JoinMethod::RowEndLookup:
            return "relation rows, end lookup";
        case JoinMethod::PrefixFold:
            return "prefix fold";
        case JoinMethod::SiblingFold:
            return "sibling fold";
        case JoinMethod::RowJoin:
            return "relation rows, joined";
        case JoinMethod::Children:
            return "child lookup";
    }
    switch (plan.rows) {
        case PassRows::Selectionless:
            return "single run";
        case PassRows::Lifecycle:
            return "trigger entity";
        case PassRows::View:
            return "view";
        case PassRows::CreationView:
            return "view, creation order";
        case PassRows::StorageWalk:
            return "storage walk";
        case PassRows::Maintained:
            return "held rows";
        case PassRows::Sorted:
        case PassRows::SortedSnapshot:
            return "sort";
        case PassRows::Fused:
            return "fused projection";
        case PassRows::EntityScan:
            return "entity scan";
        case PassRows::Cells:
            return "cells";
        case PassRows::TreeWalk:
            return "tree walk";
        case PassRows::PairSnapshots:
            return "pair snapshots";
        case PassRows::RelationRows:
        case PassRows::JoinedRows:
            return "relation rows";
    }
    std::unreachable();
}

}  // namespace cactus
