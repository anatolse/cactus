#include "frontend/pair_plans.hpp"

#include "common/ast_expressions.hpp"
#include "frontend/archetype_reachability.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <utility>

namespace cactus {

namespace {

void bound_product(const ReachabilityFacts& facts, HandlerContract& contract) {
    auto& plan = contract.pair_plan;
    if (contract.pair_bindings.size() != 2 || plan.kind != PairPlanKind::Product) {
        return;
    }
    for (std::size_t binding = 0; binding < contract.pair_bindings.size(); ++binding) {
        if (const auto bound = named_bound(facts, contract.pair_bindings[binding])) {
            plan.kind    = PairPlanKind::BoundedProduct;
            plan.bounded = BoundedProductPlan{.binding = binding, .bound = *bound};
            return;
        }
    }
}

struct PrefixOperand {
    const ExprNode* expr = nullptr;
    bool key             = false;
};

std::vector<PrefixOperand> prefix_operands(const RuleNode& rule, const HandlerContract& contract) {
    std::vector<PrefixOperand> operands;
    const auto& predicates = rule.where_clause->predicates;
    for (std::size_t index = 0; index < predicates.size(); ++index) {
        for (const auto& path : chain_paths(*predicates[index], {}, "and")) {
            const bool key = contract.equality_join.has_value() &&
                             std::ranges::any_of(contract.equality_join->keys, [&](const EqualityJoinKey& candidate) {
                                 // A key that names the member itself finds one match, so there is nothing to share.
                                 return candidate.predicate_index == index && candidate.trait.has_value() &&
                                        std::ranges::equal(path, std::span(candidate.member).first(candidate.member.size() - 1));
                             });
            operands.push_back({.expr = resolve_expr_path(*predicates[index], path), .key = key});
        }
    }
    return operands;
}

bool keeps_result_in_any_order(const ReducerDecl& reducer) {
    switch (reducer.kind) {
        case ReducerKind::Count:
        case ReducerKind::Sum:
        case ReducerKind::Min:
        case ReducerKind::Max:
        case ReducerKind::Any:
            return true;
        case ReducerKind::Product:
            return reducer.result_type.kind == TypeKind::Int;
        case ReducerKind::FirstHit:
        case ReducerKind::Best:
            return false;
    }
    std::unreachable();
}

}  // namespace

std::optional<PrefixFold> derive_prefix_fold(const RuleNode& rule,
                                             const EventHandlerNode& handler,
                                             const HandlerContract& contract) {
    if (!rule.pairs.has_value() || !rule.where_clause.has_value() || !contract.reduction.has_value() ||
        !contract.reduction->group_binding.has_value() || contract.pair_bindings.size() != 2) {
        return std::nullopt;
    }
    const auto group = *contract.reduction->group_binding;
    const std::array<std::string_view, 2> names{contract.pair_bindings[0].name, contract.pair_bindings[1].name};
    const auto group_bit = 1U << group;
    const auto both      = 3U;

    std::optional<PrefixFold> fold;
    const auto block = [&](std::string reason, const SourceLocation& location) {
        if (fold->blocker.empty()) {
            fold->blocker          = std::move(reason);
            fold->blocker_location = location;
        }
    };
    const auto operands = prefix_operands(rule, contract);
    for (const auto& operand : operands) {
        visit_expression(*operand.expr, [&](const ExprNode& node) {
            if (const auto* call = as_older_call(node); call != nullptr && !fold.has_value()) {
                const auto* first = std::get_if<IdentExpr>(&call->args.front()->expr);
                fold = PrefixFold{.older = call->location, .newest_first = first != nullptr && first->name == names[group]};
            }
        });
    }
    if (!fold.has_value()) {
        return std::nullopt;
    }
    if (rule.keep.has_value()) {
        block("`keep`", rule.keep->location);
    } else if (!handler.resolved_trigger.has_value() || handler.resolved_trigger->kind != HandlerTriggerKind::Phase) {
        block("the trigger `on " + handler.event_name + "`, which is no phase", handler.location);
    }
    bool found = false;
    for (const auto& operand : operands) {
        if (as_older_call(*operand.expr) != nullptr && !found) {
            found = true;
        } else if (!operand.key && row_key_dependencies(*operand.expr, names) == both) {
            block("a `where:` operand that reads both bindings", operand.expr->location);
        }
    }
    for (const auto& reducer : rule.reduce->reducers) {
        for (const auto* input : {reducer.input.get(), reducer.key.get()}) {
            if (input != nullptr && (row_key_dependencies(*input, names) & group_bit) != 0) {
                block("reducer `" + reducer.name + "`, which reads `" + std::string(names[group]) + "`", input->location);
            }
        }
        if (fold->newest_first && !keeps_result_in_any_order(reducer)) {
            block("reducer `" + reducer.name + "`, which depends on the order of its rows", reducer.location);
        }
    }
    return fold;
}

void finalize_pair_plans(DecoratedProgram& program, ErrorReporter& errors) {
    std::set<std::string> warned;
    for (auto& contract : program.handler_contracts) {
        bound_product(program.reachability, contract);
        const auto& plan = contract.pair_plan;
        if (contract.pair_bindings.size() != 2 || plan.kind != PairPlanKind::Product || plan.warned || folds_in_one_walk(contract) ||
            !warned.insert(make_canonical_id(contract.rule)).second) {
            continue;
        }
        const auto& bindings = contract.pair_bindings;
        errors.warning(plan.location,
                       "pair rule '" + contract.rule.local_name +
                           "' is not accelerated: no recognized overlap predicate in where:, so every (" +
                           bindings[0].name + ", " + bindings[1].name + ") tuple is checked");
    }
    for (auto& handler : program.execution_graph.handlers) {
        bound_product(program.reachability, handler.contract);
    }
}

}  // namespace cactus
