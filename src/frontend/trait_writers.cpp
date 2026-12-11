#include "frontend/trait_writers.hpp"

#include "common/ast_expressions.hpp"
#include "frontend/keep_inputs.hpp"

#include <algorithm>
#include <iterator>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace cactus {

namespace {

// Extern rules without `each:` whose writes still only reach entities carrying
// known traits.
std::vector<SymbolId> native_write_selection(const SymbolId& rule) {
    if (make_canonical_id(rule) == "std.physics.volume.FollowBodies") {
        const ModuleId transform{.name = "std.transform.volume"};
        return {make_symbol_id(SymbolKind::Trait, transform, "LocalTransform"),
                make_symbol_id(SymbolKind::Trait, transform, "WorldTransform")};
    }
    return {};
}

class WriterCollector {
public:
    WriterCollector(const HandlerNode& handler, const TraitWriterFilter& filter)
        : handler_(&handler), contract_(&handler.contract), filter_(&filter) {}

    void collect(const SymbolId& trait, TraitWriters& out) const {
        if (contract_->effect_acts.contains("editor")) {
            out.target_sets.push_back({trait});
        }
        if (contract_->writes.contains(trait) && counts(trait, field_access(contract_->write_fields, trait))) {
            collect_write(trait, out);
        }
        for (const auto& command : contract_->commands) {
            if (command.kind == HandlerCommandKind::Set && command.target == trait &&
                counts(trait, command.patched.value_or(all_fields()))) {
                collect_targets(trait, command.entities, out);
            }
        }
        if (!filter_->projections) {
            return;
        }
        for (const auto& projection : contract_->projections) {
            if (projection.trait == trait) {
                collect_targets(trait, projection.entities, out);
            }
        }
    }

private:
    [[nodiscard]] bool counts(const SymbolId& trait, const FieldAccess& fields) const {
        return !filter_->fields || filter_->fields(trait, fields);
    }

    void collect_write(const SymbolId& trait, TraitWriters& out) const {
        bool explained = false;
        for (const auto& [entity, traits] : contract_->named_writes) {
            const auto found = traits.find(trait);
            if (found != traits.end() && counts(trait, found->second)) {
                out.named_entities.push_back(entity);
                explained = true;
            }
        }
        if (contract_->domain_kind == HandlerDomainKind::Unary && std::ranges::contains(contract_->selection, trait)) {
            out.target_sets.push_back(contract_->selection);
            explained = true;
        }
        for (const auto& binding : contract_->pair_bindings) {
            if (std::ranges::contains(binding.required_traits, trait)) {
                out.target_sets.push_back(binding.required_traits);
                explained = true;
            }
        }
        if (handler_->implementation == HandlerImplementationKind::External &&
            contract_->domain_kind == HandlerDomainKind::Selectionless) {
            auto selection = native_write_selection(handler_->identity.rule);
            out.target_sets.push_back(selection.empty() ? std::vector{trait} : std::move(selection));
            explained = true;
        }
        if (!explained) {
            out.target_sets.push_back({trait});
        }
    }

    void collect_targets(const SymbolId& trait,
                         const std::vector<EntityTarget>& entities,
                         TraitWriters& out) const {
        for (const auto& target : entities) {
            switch (target.kind) {
                case EntityTargetKind::Self:
                    out.target_sets.push_back(contract_->selection.empty() ? std::vector{trait} : contract_->selection);
                    break;
                case EntityTargetKind::PairBinding:
                    out.target_sets.push_back(target.binding_index < contract_->pair_bindings.size()
                                                  ? contract_->pair_bindings[target.binding_index].required_traits
                                                  : std::vector{trait});
                    break;
                case EntityTargetKind::Named:
                    if (target.symbol.has_value()) {
                        out.named_entities.push_back(*target.symbol);
                    }
                    break;
                case EntityTargetKind::Spawned:
                    // Patches an entity created by the same commit, before anything reads it.
                    break;
                case EntityTargetKind::Unknown:
                    out.target_sets.push_back({trait});
                    break;
            }
        }
        if (entities.empty()) {
            out.target_sets.push_back({trait});
        }
    }

    const HandlerNode* handler_;
    const HandlerContract* contract_;
    const TraitWriterFilter* filter_;
};

void sort_symbols(std::vector<SymbolId>& symbols) {
    std::ranges::sort(symbols, std::less{}, [](const SymbolId& symbol) { return make_canonical_id(symbol); });
    const auto [first, last] = std::ranges::unique(symbols);
    symbols.erase(first, last);
}

// Whether `expr` depends on nothing but constants and the values `binding` reads
// from its own entity.
bool fixed_for_member(const ExprNode& expr,  // NOLINT(misc-no-recursion) -- expression tree
                      std::size_t binding,
                      const std::unordered_set<std::string>& names) {
    const auto fixed = [&](const std::unique_ptr<ExprNode>& child) {
        return child != nullptr && fixed_for_member(*child, binding, names);
    };
    return std::visit(
        [&](const auto& node) -> bool {
            using E = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<E, LiteralExpr>) {
                return true;
            } else if constexpr (std::is_same_v<E, IdentExpr>) {
                return node.resolved_const_id.has_value() || names.contains(node.name);
            } else if constexpr (std::is_same_v<E, MemberExpr>) {
                if (node.resolved_const_id.has_value() || node.resolved_enum_member.has_value()) {
                    return true;
                }
                return !node.resolved_entity_id.has_value() && !node.resolved_phase_dt.has_value() && fixed(node.object);
            } else if constexpr (std::is_same_v<E, TraitAccessExpr>) {
                return node.pair_binding_index == binding;
            } else if constexpr (std::is_same_v<E, BinaryExpr>) {
                return fixed(node.left) && fixed(node.right);
            } else if constexpr (std::is_same_v<E, UnaryExpr>) {
                return fixed(node.operand);
            } else if constexpr (std::is_same_v<E, CallExpr>) {
                return (node.resolved_callee_id.has_value() || node.resolved_struct_id.has_value()) &&
                       std::ranges::all_of(node.args, fixed);
            } else {
                return false;
            }
        },
        expr.expr);
}

std::vector<SymbolId> collider_proxy_traits() {
    std::vector<SymbolId> traits{
        make_symbol_id(SymbolKind::Trait, ModuleId{.name = std::string(kTransformVolumeModule)}, "WorldTransform"),
        make_symbol_id(SymbolKind::Trait, ModuleId{.name = std::string(kPhysicsVolumeModule)}, "Collider")};
    std::ranges::move(collider_shape_traits(), std::back_inserter(traits));
    return traits;
}

void add_unique(std::vector<SymbolId>& into, const SymbolId& trait) {
    if (!std::ranges::contains(into, trait)) {
        into.push_back(trait);
    }
}

// The traits a slot expression reads through `binding`, by bracket access or
// through one of `aliases` (alias name -> trait).
void collect_slot_traits(const ExprNode& expr,
                         std::size_t binding,
                         const std::unordered_map<std::string, SymbolId>& aliases,
                         std::vector<SymbolId>& traits) {
    visit_expression(expr, [&](const ExprNode& node) {
        if (const auto* access = std::get_if<TraitAccessExpr>(&node.expr);
            access != nullptr && access->pair_binding_index == binding && access->resolved_trait_id.has_value()) {
            add_unique(traits, *access->resolved_trait_id);
        }
        if (const auto* ident = std::get_if<IdentExpr>(&node.expr); ident != nullptr) {
            if (const auto found = aliases.find(ident->name); found != aliases.end()) {
                add_unique(traits, found->second);
            }
        }
    });
}

// The traits `shape`'s bounds read, when they read only its binding's own traits and constants.
std::optional<std::vector<SymbolId>> bound_traits(const RuleNode& rule, const ExprNode& root, const SpatialShape& shape) {
    if (!rule.pairs.has_value() || shape.binding_index >= rule.pairs->bindings.size() ||
        shape.kind == SpatialShapeKind::SweptCollider) {
        return std::nullopt;
    }
    const auto& binding = rule.pairs->bindings[shape.binding_index];
    std::unordered_set<std::string> names{binding.name};
    std::unordered_map<std::string, SymbolId> aliases;
    for (const auto& entry : binding.traits) {
        if (entry.alias.has_value() && entry.resolved_trait_id.has_value()) {
            names.insert(*entry.alias);
            aliases.emplace(*entry.alias, *entry.resolved_trait_id);
        }
    }
    std::vector<SymbolId> traits;
    if (shape.kind == SpatialShapeKind::Collider) {
        traits = collider_proxy_traits();
    }
    for (const auto& slot : shape.slots) {
        const auto* argument = resolve_expr_path(root, slot);
        if (argument == nullptr || !fixed_for_member(*argument, shape.binding_index, names)) {
            return std::nullopt;
        }
        collect_slot_traits(*argument, shape.binding_index, aliases, traits);
    }
    return traits;
}

}  // namespace

TraitWriters trait_writers(const DecoratedProgram& program,
                           const std::vector<SymbolId>& traits,
                           const TraitWriterFilter& filter) {
    TraitWriters result;
    for (const auto& handler : program.execution_graph.handlers) {
        const WriterCollector collector(handler, filter);
        for (const auto& trait : traits) {
            collector.collect(trait, result);
        }
    }
    for (auto& set : result.target_sets) {
        sort_symbols(set);
    }
    std::ranges::sort(result.target_sets, std::less{}, [](const std::vector<SymbolId>& set) {
        std::vector<std::string> ids;
        ids.reserve(set.size());
        for (const auto& symbol : set) {
            ids.push_back(make_canonical_id(symbol));
        }
        return ids;
    });
    const auto [first, last] = std::ranges::unique(result.target_sets);
    result.target_sets.erase(first, last);
    sort_symbols(result.named_entities);
    return result;
}

const ExprNode* spatial_join_root(const RuleNode& rule, const HandlerContract* contract) {
    if (contract == nullptr || !contract->spatial_join.has_value()) {
        return nullptr;
    }
    const auto& plan = *contract->spatial_join;
    if (plan.source == SpatialJoinSource::Reduce) {
        return rule.reduce.has_value() ? rule.reduce->reducers[plan.matched_predicate_index].input.get() : nullptr;
    }
    return rule.where_clause.has_value() ? rule.where_clause->predicates[plan.matched_predicate_index].get() : nullptr;
}

void record_member_writers(DecoratedProgram& program) {
    const auto rules = rules_by_id(program.ast);
    for (auto& handler : program.execution_graph.handlers) {
        auto& contract = handler.contract;
        contract.member_writers = {};
        const auto rule = rules.find(handler.identity.rule);
        const auto* root = rule == rules.end() ? nullptr : spatial_join_root(*rule->second, &contract);
        if (root == nullptr) {
            continue;
        }
        for (const auto* shape : {&contract.spatial_join->left, &contract.spatial_join->right}) {
            auto traits = bound_traits(*rule->second, *root, *shape);
            if (traits.has_value() && shape->binding_index < contract.member_writers.size()) {
                auto writers = trait_writers(program, *traits);
                contract.member_writers.at(shape->binding_index) =
                    MemberWriters{.bound_traits = std::move(*traits), .writers = std::move(writers)};
            }
        }
    }
}

}  // namespace cactus
