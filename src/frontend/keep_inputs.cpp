#include "frontend/keep_inputs.hpp"

#include "common/ast_expressions.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <stdexcept>
#include <tuple>
#include <unordered_set>

namespace cactus {

namespace {

struct InputSets {
    std::unordered_set<SymbolId> traits;
    std::unordered_set<SymbolId> relations;
    std::map<std::pair<std::string, std::string>, TraitFieldRef> fields;
};

bool is_derived(const SymbolId& relation, const RelationLookup& find_relation) {
    const auto* declaration = find_relation(relation);
    return declaration != nullptr && declaration->derivation.has_value();
}

void add_relation(InputSets& sets, const SymbolId& relation, const RelationLookup& find_relation) {
    const auto* declaration = find_relation(relation);
    if (declaration == nullptr || !declaration->derivation.has_value()) {
        sets.relations.insert(relation);
        return;
    }
    // Derived rows change with their source's rows and, for closure and components, with the end trait's members.
    sets.traits.insert(declaration->from.trait);
    add_relation(sets, declaration->derivation->source, find_relation);
}

void add_var_fields(std::vector<TraitFieldRef>& out,
                    const SymbolId& trait,
                    const FieldAccess& access,
                    const TraitLookup& find_trait) {
    const auto* declaration = find_trait(trait);
    if (declaration == nullptr) {
        return;
    }
    for (const auto& field : declaration->fields) {
        if (!field.is_let && access.covers(field.name)) {
            out.push_back({.trait = trait, .field = field.name});
        }
    }
}

void add_fields(InputSets& sets, const SymbolId& trait, const FieldAccess& access, const TraitLookup& find_trait) {
    std::vector<TraitFieldRef> fields;
    add_var_fields(fields, trait, access, find_trait);
    for (auto& ref : fields) {
        sets.fields.try_emplace(keep_field_key(ref), std::move(ref));
    }
}

template <typename Symbols>
std::vector<SymbolId> sorted(const Symbols& symbols) {
    std::vector<SymbolId> result(symbols.begin(), symbols.end());
    std::ranges::sort(result, {}, [](const SymbolId& symbol) { return make_canonical_id(symbol); });
    return result;
}

}  // namespace

KeepInputs keep_inputs(const HandlerContract& contract,
                       const TraitLookup& find_trait,
                       const RelationLookup& find_relation) {
    InputSets sets;
    for (const auto& table : tables_read_by(contract)) {
        if (table.kind == SymbolKind::Relation) {
            add_relation(sets, table, find_relation);
        } else {
            sets.traits.insert(table);
        }
    }
    sets.traits.insert(contract.observed_membership.begin(), contract.observed_membership.end());
    for (const auto& read : contract.reads) {
        if (read.kind != SymbolKind::Relation) {
            add_fields(sets, read, field_access(contract.read_fields, read), find_trait);
        }
    }
    KeepInputs inputs{.traits = sorted(sets.traits), .relations = sorted(sets.relations)};
    for (auto& [key, ref] : sets.fields) {
        inputs.fields.push_back(std::move(ref));
    }
    return inputs;
}

std::vector<TraitFieldRef> written_fields(const HandlerContract& contract, const TraitLookup& find_trait) {
    std::vector<TraitFieldRef> fields;
    for (const auto& trait : contract.writes) {
        add_var_fields(fields, trait, field_access(contract.write_fields, trait), find_trait);
    }
    return fields;
}

std::string field_spelling(const SymbolId& trait, const std::optional<std::string>& field) {
    return trait.local_name + (field.has_value() ? "." + *field : std::string{});
}

std::pair<std::string, std::string> keep_field_key(const TraitFieldRef& ref) {
    return {make_canonical_id(ref.trait), ref.field.value_or("")};
}

namespace {

// The names a pair pass binds: to one entity of its row, and to one relation row.
struct BindingNames {
    std::unordered_set<std::string> entities;
    std::unordered_set<std::string> rows;
};

BindingNames binding_names(const HandlerContract& contract) {
    BindingNames names;
    for (const auto& binding : contract.pair_bindings) {
        (binding.relation.has_value() ? names.rows : names.entities).insert(binding.name);
    }
    return names;
}

const IdentExpr* binding_name(const ExprNode* expression) {
    const auto* name = expression == nullptr ? nullptr : std::get_if<IdentExpr>(&expression->expr);
    return name != nullptr && !name->resolved_entity_id.has_value() && !name->resolved_const_id.has_value() ? name
                                                                                                            : nullptr;
}

struct MemberEnd {
    std::string_view binding;
    RelationEndpoint end = RelationEndpoint::From;
};

// `b.from` or `b.to`, for a name `b`.
std::optional<MemberEnd> member_end(const ExprNode* end) {
    const auto* member = end == nullptr ? nullptr : std::get_if<MemberExpr>(&end->expr);
    const auto* name   = member == nullptr ? nullptr : binding_name(member->object.get());
    if (name == nullptr || (member->member != "from" && member->member != "to")) {
        return std::nullopt;
    }
    return MemberEnd{.binding = name->name, .end = member->member == "from" ? RelationEndpoint::From : RelationEndpoint::To};
}

bool binds_end(const ExprNode* end, const BindingNames& bindings) {
    if (end != nullptr && std::holds_alternative<SelfExpr>(end->expr)) {
        return true;
    }
    const auto* name = binding_name(end);
    const auto row   = member_end(end);
    return (name != nullptr && bindings.entities.contains(name->name)) ||
           (row.has_value() && bindings.rows.contains(std::string(row->binding)));
}

// A row change of a stored relation reaches a test through the end the row binds.
bool bound_test(const RelationTestExpr& test, const BindingNames& bindings, const RelationLookup& find_relation) {
    return !is_derived(test.relation, find_relation) &&
           (binds_end(test.from.get(), bindings) || binds_end(test.to.get(), bindings));
}

// The first construct in `expression` that reads beyond the row's own bindings.
std::optional<KeepEvaluation> foreign_read(const ExprNode& expression,
                                           const BindingNames& bindings,
                                           const RelationLookup& find_relation) {
    std::optional<KeepEvaluation> found;
    visit_expression(expression, [&](const ExprNode& node) {
        if (found.has_value()) {
            return;
        }
        if (const auto* access = std::get_if<TraitAccessExpr>(&node.expr)) {
            if (access->short_form) {
                found = KeepEvaluation{.level    = KeepLevel::Full,
                                       .reason   = "the single trait read `" + access->trait_name + "[...]`",
                                       .location = access->location};
            } else if (access->resolved_entity_id.has_value()) {
                found = KeepEvaluation{.level    = KeepLevel::Full,
                                       .reason   = "the named entity read `" + access->resolved_entity_id->local_name +
                                                 "[" + access->trait_name + "]`",
                                       .location = access->location};
            } else if (access->link_target.has_value()) {
                found = KeepEvaluation{.level    = KeepLevel::Full,
                                       .reason   = (access->link_holder.has_value() ? "the read through link `"
                                                                                    : "the read through relation end `") +
                                                 access->link_field + "`",
                                       .location = access->location};
            }
            return;
        }
        if (const auto* test = std::get_if<RelationTestExpr>(&node.expr);
            test != nullptr && !bound_test(*test, bindings, find_relation)) {
            const bool derived = is_derived(test->relation, find_relation);
            found = KeepEvaluation{.level    = KeepLevel::Full,
                                   .reason   = (derived ? "the derived relation `" : "the relation test `") +
                                             test->relation_name + "`",
                                   .location = test->location};
        }
    });
    return found;
}

std::vector<const ExprNode*> keep_clause_expressions(const RuleNode& rule) {
    std::vector<const ExprNode*> expressions;
    if (rule.where_clause.has_value()) {
        for (const auto& predicate : rule.where_clause->predicates) {
            expressions.push_back(predicate.get());
        }
    }
    if (rule.reduce.has_value()) {
        for_each_reducer_expr(*rule.reduce, [&](const ExprNode& expression) { expressions.push_back(&expression); });
    }
    if (rule.keep.has_value()) {
        if (rule.keep->condition != nullptr) {
            expressions.push_back(rule.keep->condition.get());
        }
        for (const auto& field : rule.keep->fields) {
            expressions.push_back(field.value.get());
        }
    }
    return expressions;
}

bool has_row_binding(const HandlerContract& contract) {
    return std::ranges::any_of(contract.pair_bindings,
                               [](const RelationBinding& binding) { return binding.relation.has_value(); });
}

// An equality join of entities with no `or` branches: the backend keeps its keys per binding.
bool entity_equality_join(const HandlerContract& contract) {
    return !has_row_binding(contract) && contract.equality_join.has_value() &&
           contract.equality_join->branches.empty();
}

KeepEvaluation unlinked_pair(const RuleNode& rule, const HandlerContract& contract) {
    const auto* plan = contract.spatial_join.has_value() ? "the spatial join" : "the pair plan";
    return {.level    = KeepLevel::Full,
            .reason   = std::string(plan) + ", which can't look up rows from both bindings",
            .location = rule.pairs->location};
}

// A phase handler finds the partners of a changed entity only through an equality join.
std::optional<KeepEvaluation> pair_plan_limit(const RuleNode& rule, const HandlerContract& contract) {
    if (!rule.pairs.has_value()) {
        return std::nullopt;
    }
    for (const auto& binding : contract.pair_bindings) {
        if (binding.relation.has_value()) {
            return KeepEvaluation{.level    = KeepLevel::Full,
                                  .reason   = "the row binding `" + binding.name + "`",
                                  .location = rule.pairs->location};
        }
    }
    if (entity_equality_join(contract)) {
        return std::nullopt;
    }
    return unlinked_pair(rule, contract);
}

// The element end `expression` names: a binding's entity, or an end of a binding's row.
std::optional<KeepElementEnd> element_end(const ExprNode* expression, const HandlerContract& contract) {
    const auto* name = binding_name(expression);
    const auto row   = member_end(expression);
    for (std::size_t index = 0; index < contract.pair_bindings.size(); ++index) {
        const auto& binding = contract.pair_bindings[index];
        if (binding.relation.has_value() && row.has_value() && row->binding == binding.name) {
            return KeepElementEnd{.binding = index, .end = row->end};
        }
        if (!binding.relation.has_value() && name != nullptr && name->name == binding.name) {
            return KeepElementEnd{.binding = index};
        }
    }
    return std::nullopt;
}

void collect_chain(const ExprNode& expression, std::string_view op, std::vector<const ExprNode*>& parts) {
    const auto* binary = std::get_if<BinaryExpr>(&expression.expr);
    if (binary == nullptr || binary->op != op) {
        parts.push_back(&expression);
        return;
    }
    collect_chain(*binary->left, op, parts);
    collect_chain(*binary->right, op, parts);
}

std::optional<KeepJoinLink> join_link(const ExprNode& conjunct,
                                      const HandlerContract& contract,
                                      const RelationLookup& find_relation) {
    const ExprNode* left  = nullptr;
    const ExprNode* right = nullptr;
    std::optional<SymbolId> relation;
    if (const auto* test = std::get_if<RelationTestExpr>(&conjunct.expr)) {
        if (is_derived(test->relation, find_relation)) {
            return std::nullopt;
        }
        left     = test->from.get();
        right    = test->to.get();
        relation = test->relation;
    } else if (const auto* binary = std::get_if<BinaryExpr>(&conjunct.expr); binary != nullptr && binary->op == "==") {
        left  = binary->left.get();
        right = binary->right.get();
    }
    const auto from = element_end(left, contract);
    const auto to   = element_end(right, contract);
    if (!from.has_value() || !to.has_value() || from->binding == to->binding) {
        return std::nullopt;
    }
    return KeepJoinLink{.relation = relation, .from = *from, .to = *to};
}

// The first link among the `and` parts of `expression`.
std::optional<KeepJoinLink> chain_link(const ExprNode& expression,
                                       const HandlerContract& contract,
                                       const RelationLookup& find_relation) {
    std::vector<const ExprNode*> parts;
    collect_chain(expression, "and", parts);
    for (const auto* part : parts) {
        if (auto link = join_link(*part, contract, find_relation)) {
            return link;
        }
    }
    return std::nullopt;
}

// One link of the `and` parts of `where:`, else one per branch of an `or` predicate whose every branch links.
std::vector<KeepJoinLink> join_branches(const RuleNode& rule,
                                        const HandlerContract& contract,
                                        const RelationLookup& find_relation) {
    if (!rule.where_clause.has_value()) {
        return {};
    }
    const auto& predicates = rule.where_clause->predicates;
    for (const auto& predicate : predicates) {
        if (auto link = chain_link(*predicate, contract, find_relation)) {
            return {*link};
        }
    }
    for (const auto& predicate : predicates) {
        std::vector<const ExprNode*> branches;
        collect_chain(*predicate, "or", branches);
        if (branches.size() < 2) {
            continue;
        }
        std::vector<KeepJoinLink> links;
        for (const auto* branch : branches) {
            auto link = chain_link(*branch, contract, find_relation);
            if (!link.has_value()) {
                break;
            }
            links.push_back(*link);
        }
        if (links.size() == branches.size()) {
            return links;
        }
    }
    return {};
}

std::vector<KeepTestEnds> bound_tests(const RuleNode& rule,
                                      const HandlerContract& contract,
                                      const RelationLookup& find_relation) {
    std::vector<KeepTestEnds> tests;
    for (const auto* expression : keep_clause_expressions(rule)) {
        visit_expression(*expression, [&](const ExprNode& node) {
            const auto* test = std::get_if<RelationTestExpr>(&node.expr);
            if (test == nullptr || is_derived(test->relation, find_relation)) {
                return;
            }
            KeepTestEnds ends{.relation = test->relation,
                              .from     = element_end(test->from.get(), contract),
                              .to       = element_end(test->to.get(), contract)};
            if (ends.from.has_value() || ends.to.has_value()) {
                tests.push_back(std::move(ends));
            }
        });
    }
    const auto key = [](const KeepTestEnds& ends) {
        return std::tuple{make_canonical_id(ends.relation), ends.from, ends.to};
    };
    std::ranges::sort(tests, {}, key);
    const auto repeats = std::ranges::unique(tests, {}, key);
    tests.erase(repeats.begin(), repeats.end());
    return tests;
}

}  // namespace

std::unordered_map<SymbolId, const RuleNode*> rules_by_id(const ProgramNode* ast) {
    std::unordered_map<SymbolId, const RuleNode*> rules;
    if (ast == nullptr) {
        return rules;
    }
    for (const auto& declaration : ast->declarations) {
        const auto* rule = std::get_if<RuleNode>(&declaration);
        if (rule != nullptr && rule->resolved_rule_id.has_value()) {
            rules.emplace(*rule->resolved_rule_id, rule);
        }
    }
    return rules;
}

KeepEvaluation classify_keep(const RuleNode& rule,
                             const HandlerContract& contract,
                             const RelationLookup& find_relation) {
    if (rule.rows.has_value() && is_derived(rule.rows->relation, find_relation)) {
        return {.level    = KeepLevel::Full,
                .reason   = "the row domain over the derived relation `" + rule.rows->relation_name + "`",
                .location = rule.rows->location};
    }
    if (rule.pairs.has_value()) {
        for (const auto& binding : rule.pairs->bindings) {
            if (binding.resolved_relation_id.has_value() && is_derived(*binding.resolved_relation_id, find_relation)) {
                return {.level    = KeepLevel::Full,
                        .reason   = "the derived relation `" + binding.relation_name + "`",
                        .location = binding.location};
            }
        }
    }
    const auto bindings = binding_names(contract);
    for (const auto* expression : keep_clause_expressions(rule)) {
        if (auto found = foreign_read(*expression, bindings, find_relation)) {
            return *found;
        }
    }
    if (!rule.pairs.has_value() || entity_equality_join(contract) ||
        keep_join_plan(rule, contract, find_relation).has_value()) {
        return {};
    }
    return unlinked_pair(rule, contract);
}

std::optional<KeepJoinPlan> keep_join_plan(const RuleNode& rule,
                                           const HandlerContract& contract,
                                           const RelationLookup& find_relation) {
    if (!rule.pairs.has_value() || !rule.keep.has_value() || contract.spatial_join.has_value() ||
        contract.pair_bindings.size() != 2 || entity_equality_join(contract)) {
        return std::nullopt;
    }
    auto branches = join_branches(rule, contract, find_relation);
    if (branches.empty()) {
        return std::nullopt;
    }
    return KeepJoinPlan{.branches = std::move(branches), .tests = bound_tests(rule, contract, find_relation)};
}

namespace {

HandlerEvaluation handler_level(HandlerLevel level, std::string reason, SourceLocation location) {
    return {.level = level, .reason = std::move(reason), .location = std::move(location)};
}

HandlerEvaluation every_activation(std::string reason, SourceLocation location) {
    return handler_level(HandlerLevel::EveryActivation, std::move(reason), std::move(location));
}

// What one field assignment of a phase handler changes, and whether it keeps the handler incremental.
struct FieldWrite {
    std::optional<std::size_t> binding;  // a pair binding; unset for the unary row
    std::optional<HandlerEvaluation> blocker;
};

// The aliases of trait-match arms: each names whatever entity the match subject holds.
std::unordered_set<std::string> trait_arm_aliases(const std::vector<std::unique_ptr<StmtNode>>& body) {
    std::vector<const MatchStmt*> matches;
    collect_statements(body, matches);
    std::unordered_set<std::string> aliases;
    for (const auto* match : matches) {
        for (const auto& arm : match->arms) {
            if (match->kind == MatchKind::Trait && arm.alias.has_value()) {
                aliases.insert(*arm.alias);
            }
        }
    }
    return aliases;
}

FieldWrite classify_field_write(const VarAssign& assign,
                                const HandlerContract& contract,
                                const std::unordered_set<std::string>& arm_aliases) {
    const auto spelling = assign.accumulation.has_value()
                              ? field_spelling(assign.accumulation->trait, assign.accumulation->field)
                              : field_spelling(assign.field_write->trait, assign.field_write->field);
    if (assign.accumulation.has_value() || assign.op != "=") {
        return {.blocker = every_activation("the compound assignment to `" + spelling + "`", assign.location)};
    }
    const auto& written = *assign.field_write;
    if (assign.target == nullptr && arm_aliases.contains(assign.name)) {
        return {.blocker = every_activation(
                    "the write to `" + assign.name + "." + written.field.value_or("") + "`, outside its own rows",
                    assign.location)};
    }
    // A join's read of its own field is no input: the written field is one already.
    const auto kind = written.field.has_value() ? write_kind(contract, written.trait, *written.field).kind
                                                : WriteKind::General;
    if (kind != WriteKind::Assign && kind != WriteKind::Join) {
        return {.blocker = every_activation("the read of written field `" + spelling + "`", assign.location)};
    }
    const auto target = assign.target == nullptr ? std::nullopt : trait_field_path(std::as_const(*assign.target));
    if (!target.has_value()) {
        return {};
    }
    const auto& access = *target->first;
    if (access.short_form || access.resolved_entity_id.has_value() || access.link_target.has_value()) {
        return {.blocker = every_activation(
                    "the write to `" + expression_spelling(*assign.target, assign.name) + "`, outside its own rows",
                    assign.location)};
    }
    return {.binding = access.pair_binding_index};
}

// The first statement other than a field assignment that changes the world.
std::optional<HandlerEvaluation> statement_blocker(const StmtNode& stmt) {
    return std::visit(
        [&](const auto& node) -> std::optional<HandlerEvaluation> {
            using Node = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<Node, EmitStmt>) {
                return every_activation("the emit of `" + node.event_name + "`", node.location);
            } else if constexpr (std::is_same_v<Node, SpawnStmt>) {
                return every_activation("the spawn of `" + node.template_name + "`", node.location);
            } else if constexpr (std::is_same_v<Node, DestroyStmt>) {
                return every_activation("the destroy", node.location);
            } else if constexpr (std::is_same_v<Node, LoadStmt>) {
                return every_activation("the load of `" + node.module_name + "`", node.location);
            } else if constexpr (std::is_same_v<Node, AddTraitStmt>) {
                return every_activation("the add of `" + node.trait_name + "`", node.location);
            } else if constexpr (std::is_same_v<Node, RemoveTraitStmt>) {
                return every_activation("the remove of `" + node.trait_name + "`", node.location);
            } else if constexpr (std::is_same_v<Node, ProjectTraitStmt>) {
                return every_activation("the projection of `" + node.trait_name + "`", node.location);
            } else if constexpr (std::is_same_v<Node, SetTraitStmt>) {
                return every_activation("the set of `" + node.trait_name + "`", node.location);
            } else if constexpr (std::is_same_v<Node, AddRelationStmt>) {
                return every_activation("the add of a `" + node.relation_name + "` row", node.location);
            } else if constexpr (std::is_same_v<Node, RemoveRelationStmt>) {
                return every_activation("the remove of a `" + node.relation_name + "` row", node.location);
            } else {
                return std::nullopt;
            }
        },
        stmt.stmt);
}

// The first read that differs between activations with the same world: the phase payload, input state,
// a world scan, or a function that is not pure.
std::optional<HandlerEvaluation> varying_read(const ExprNode& expression,
                                              const std::string& payload,
                                              const FuncLookup& find_func) {
    std::optional<HandlerEvaluation> found;
    visit_expression(expression, [&](const ExprNode& node) {
        if (found.has_value()) {
            return;
        }
        if (const auto* member = std::get_if<MemberExpr>(&node.expr)) {
            const auto* object = std::get_if<IdentExpr>(&member->object->expr);
            if (member->resolved_phase_dt.has_value() || (object != nullptr && object->name == payload)) {
                found = every_activation("the phase payload read `" + expression_spelling(node, payload) + "`",
                                         member->location);
            } else if (object != nullptr && object->name == "input") {
                found = every_activation("the input read `" + expression_spelling(node, payload) + "`", member->location);
            }
        } else if (const auto* ident = std::get_if<IdentExpr>(&node.expr); ident != nullptr && ident->name == payload) {
            found = every_activation("the phase payload read `" + payload + "`", ident->location);
        } else if (const auto* query = std::get_if<QueryCallExpr>(&node.expr)) {
            found = every_activation("the world scan `" + expression_spelling(*query->callee, "query") + "`",
                                     query->location);
        } else if (const auto* spawn = std::get_if<SpawnExpr>(&node.expr)) {
            found = every_activation("the spawn of `" + spawn->template_name + "`", spawn->location);
        } else if (const auto* call = std::get_if<CallExpr>(&node.expr); call != nullptr && call->resolved_callee_id.has_value()) {
            const auto* func = find_func(*call->resolved_callee_id);
            if (func == nullptr || !func->effect_summary.has_value() || !func->effect_summary->empty()) {
                found = every_activation("the call to `" + expression_spelling(*call->callee, func != nullptr ? func->name : "") +
                                             "`, which is not pure",
                                         call->location);
            }
        }
    });
    return found;
}

// `exists(x)` sees whether another entity is alive.
std::optional<HandlerEvaluation> liveness_test(const ExprNode& expression) {
    std::optional<HandlerEvaluation> found;
    visit_expression(expression, [&](const ExprNode& node) {
        const auto* call  = std::get_if<CallExpr>(&node.expr);
        const auto* ident = call == nullptr ? nullptr : std::get_if<IdentExpr>(&call->callee->expr);
        if (!found.has_value() && ident != nullptr && ident->name == "exists") {
            found = handler_level(HandlerLevel::Full, "the `exists` test", call->location);
        }
    });
    return found;
}

HandlerEvaluation as_full(const KeepEvaluation& keep) {
    return handler_level(HandlerLevel::Full, keep.reason, keep.location);
}

// A pass shape that can't run for changed entities only.
std::optional<HandlerEvaluation> shape_limit(const RuleNode& rule) {
    if (rule.rows.has_value()) {
        return handler_level(HandlerLevel::Full, "the row domain over `" + rule.rows->relation_name + "`", rule.rows->location);
    }
    if (rule.cells.has_value()) {
        return handler_level(HandlerLevel::Full, "the pass over cells of `" + rule.cells->trait_name + "`",
                             rule.cells->location);
    }
    if (rule.reduce.has_value()) {
        return handler_level(HandlerLevel::Full, "the reduction", rule.reduce->per_location);
    }
    if (rule.repeat.has_value()) {
        return handler_level(HandlerLevel::Full, "`repeat:`", rule.repeat->location);
    }
    if (!rule.order_by.empty()) {
        return handler_level(HandlerLevel::Full, "`order by:`", rule.order_by.front().location);
    }
    return std::nullopt;
}

// A delta pass runs every row of a written entity, so only a limit of one row per written entity keeps its choice.
bool limits_each_written_entity(const RuleNode& rule, std::optional<std::size_t> written) {
    if (!rule.limit.has_value()) {
        return true;
    }
    if (!rule.pairs.has_value() || !written.has_value() || rule.limit->parts.size() != 1) {
        return false;
    }
    const auto& part = rule.limit->parts.front();
    return part.provably_one && !part.from_endpoint.has_value() &&
           part.binding == rule.pairs->bindings.at(*written).name;
}

}  // namespace

const ResolvedFunc* find_program_func(const DecoratedProgram& program, const SymbolId& symbol) {
    const auto canonical = make_canonical_id(symbol);
    if (const auto found = program.funcs.find(canonical); found != program.funcs.end()) {
        return &found->second;
    }
    for (const auto& [_, func] : program.funcs) {
        if ((func.symbol_id.has_value() && *func.symbol_id == symbol) || func.canonical_id == canonical) {
            return &func;
        }
    }
    return nullptr;
}

const ResolvedTrait* find_program_trait(const DecoratedProgram& program, const std::string& name) {
    auto it = program.traits.find(name);
    if (it != program.traits.end()) {
        return &it->second;
    }
    // Canonical-id request: exact canonical match wins; otherwise fall through
    // to the simple-name scan so metadata-less single-module programs resolve.
    std::string simple = name;
    if (const auto dot = name.rfind('.'); dot != std::string::npos) {
        for (const auto& [_, t] : program.traits) {
            if (t.canonical_id == name) {
                return &t;
            }
        }
        simple = name.substr(dot + 1U);
    }
    const ResolvedTrait* match = nullptr;
    for (const auto& [_, t] : program.traits) {
        if (t.name != simple) {
            continue;
        }
        if (match != nullptr && match->canonical_id != t.canonical_id) {
            // Picking either variant would depend on map iteration order; the
            // silent wrong pick is exactly what disabled the editor glue.
            throw std::runtime_error(
                "internal error: trait lookup '" + name + "' is ambiguous in the merged program (candidates include '" +
                (match->canonical_id.empty() ? match->name : match->canonical_id) + "' and '" +
                (t.canonical_id.empty() ? t.name : t.canonical_id) + "'); codegen must look it up by canonical id");
        }
        if (match == nullptr) {
            match = &t;
        }
    }
    return match;
}

const EventHandlerNode* rule_handler(const RuleNode& rule, const ResolvedHandlerTrigger& trigger) {
    const auto found = std::ranges::find_if(rule.handlers, [&](const EventHandlerNode& handler) {
        return handler.resolved_trigger.has_value() && *handler.resolved_trigger == trigger;
    });
    return found == rule.handlers.end() ? nullptr : &*found;
}

namespace {

// The expressions a phase handler evaluates per row: its body and its `where:`.
std::vector<const ExprNode*> row_expressions(const RuleNode& rule, const EventHandlerNode& handler) {
    std::vector<const ExprNode*> rows;
    for_each_statement_expression(handler.body, [&](const ExprNode& expression) { rows.push_back(&expression); });
    if (rule.where_clause.has_value()) {
        for (const auto& predicate : rule.where_clause->predicates) {
            rows.push_back(predicate.get());
        }
    }
    return rows;
}

// Row expressions and the clauses that choose rows once per activation. `when:` is not one:
// a closed gate runs nothing, and an open one runs the rows changed since the last run.
std::vector<const ExprNode*> activation_expressions(const RuleNode& rule, std::vector<const ExprNode*> rows) {
    for (const auto& key : rule.order_by) {
        rows.push_back(key.expression.get());
    }
    if (rule.limit.has_value() && rule.limit->count != nullptr) {
        rows.push_back(rule.limit->count.get());
    }
    return rows;
}

// A read of a trait a user extern rule writes: nothing reports those writes.
std::optional<HandlerEvaluation> external_read(const HandlerContract& contract,
                                               const std::map<std::string, std::string>& writers,
                                               const SourceLocation& location) {
    for (const auto& trait : sorted(contract.reads)) {
        if (const auto writer = writers.find(make_canonical_id(trait)); writer != writers.end()) {
            return every_activation(
                "the read of `" + trait.local_name + "`, which extern rule `" + writer->second + "` writes", location);
        }
    }
    return std::nullopt;
}

std::optional<HandlerEvaluation> every_activation_blocker(const RuleNode& rule,
                                                          const EventHandlerNode& handler,
                                                          const HandlerContract& contract,
                                                          const std::vector<FieldWrite>& writes,
                                                          const std::vector<const ExprNode*>& rows,
                                                          const HandlerLookups& lookups) {
    // An effect names the reason before an assignment does: it is what the author would remove.
    std::optional<HandlerEvaluation> blocker;
    for_each_nested_statement(handler.body, [&](const StmtNode& stmt) {
        if (!blocker.has_value()) {
            blocker = statement_blocker(stmt);
        }
    });
    if (blocker.has_value()) {
        return blocker;
    }
    if (const auto write = std::ranges::find_if(writes, [](const FieldWrite& w) { return w.blocker.has_value(); });
        write != writes.end()) {
        return write->blocker;
    }
    const auto payload = handler.alias.value_or(handler.event_name);
    for (const auto* expression : activation_expressions(rule, rows)) {
        if (auto found = varying_read(*expression, payload, lookups.find_func)) {
            return found;
        }
    }
    if (!contract.world_scans.empty()) {
        const auto& scan = contract.world_scans.front();
        return every_activation("the world scan `" + scan.callee.local_name + "`", scan.location);
    }
    return external_read(contract, lookups.external_writers, handler.location);
}

std::optional<HandlerEvaluation> full_blocker(const RuleNode& rule,
                                              const HandlerContract& contract,
                                              const std::vector<const ExprNode*>& rows,
                                              const RelationLookup& find_relation) {
    if (auto shape = shape_limit(rule)) {
        return shape;
    }
    const auto bindings = binding_names(contract);
    for (const auto* expression : rows) {
        if (auto found = foreign_read(*expression, bindings, find_relation)) {
            return as_full(*found);
        }
        if (auto found = liveness_test(*expression)) {
            return found;
        }
    }
    if (auto limit = pair_plan_limit(rule, contract)) {
        return as_full(*limit);
    }
    return std::nullopt;
}

// A pair pass runs the rows of changed entities only when it writes one binding.
HandlerEvaluation pair_written_binding(const std::vector<const VarAssign*>& assignments,
                                       const std::vector<FieldWrite>& writes) {
    HandlerEvaluation evaluation;
    for (std::size_t index = 0; index < writes.size(); ++index) {
        const auto binding = writes[index].binding;
        if (evaluation.written_binding.has_value() && binding != evaluation.written_binding) {
            return handler_level(HandlerLevel::Full, "the writes to both bindings", assignments[index]->location);
        }
        evaluation.written_binding = binding;
    }
    return evaluation;
}

}  // namespace

std::map<std::string, std::string> external_writers(const ExecutionGraph& graph) {
    std::map<std::string, std::string> writers;
    for (const auto& handler : graph.handlers) {
        // A stdlib extern body reports each entity it changes.
        if (handler.implementation != HandlerImplementationKind::External ||
            module_name_is_stdlib(handler.identity.rule.module.name)) {
            continue;
        }
        for (const auto& trait : handler.contract.writes) {
            const auto [found, added] = writers.try_emplace(make_canonical_id(trait), handler.identity.rule.local_name);
            if (!added) {
                found->second = std::min(found->second, handler.identity.rule.local_name);
            }
        }
    }
    return writers;
}

HandlerLookups handler_lookups(const DecoratedProgram& program, RelationLookup find_relation) {
    auto writers = external_writers(program.execution_graph);
    // A fused projection is computed from its projector's row, so a write there is a write of it.
    for (const auto& plan : program.fusable) {
        for (const auto& source : plan.selection) {
            if (const auto writer = writers.find(make_canonical_id(source)); writer != writers.end()) {
                writers.try_emplace(make_canonical_id(plan.trait), writer->second);
            }
        }
    }
    return {.find_relation    = std::move(find_relation),
            .find_func        = [program = &program](const SymbolId& func) { return find_program_func(*program, func); },
            .external_writers = std::move(writers)};
}

std::optional<HandlerEvaluation> classify_phase_handler(const HandlerNode& handler,
                                                        const RuleNode* rule,
                                                        const HandlerLookups& lookups) {
    if (rule == nullptr || handler.implementation != HandlerImplementationKind::Cactus) {
        return std::nullopt;
    }
    const auto* node = rule_handler(*rule, handler.identity.trigger);
    return node == nullptr ? std::nullopt : classify_phase_handler(*rule, *node, handler.contract, lookups);
}

std::optional<HandlerEvaluation> classify_phase_handler(const RuleNode& rule,
                                                        const EventHandlerNode& handler,
                                                        const HandlerContract& contract,
                                                        const HandlerLookups& lookups) {
    if (rule.keep.has_value() || !handler.resolved_trigger.has_value() ||
        handler.resolved_trigger->kind != HandlerTriggerKind::Phase) {
        return std::nullopt;
    }
    std::vector<const VarAssign*> assignments;
    collect_statements(handler.body, assignments);
    std::erase_if(assignments, [](const VarAssign* assign) {
        return !assign->field_write.has_value() && !assign->accumulation.has_value();
    });
    if (assignments.empty()) {
        return std::nullopt;
    }
    const auto arm_aliases = trait_arm_aliases(handler.body);
    std::vector<FieldWrite> writes;
    writes.reserve(assignments.size());
    for (const auto* assign : assignments) {
        writes.push_back(classify_field_write(*assign, contract, arm_aliases));
    }
    const auto rows = row_expressions(rule, handler);
    if (auto blocker = every_activation_blocker(rule, handler, contract, writes, rows, lookups)) {
        return blocker;
    }
    auto evaluation = rule.pairs.has_value() ? pair_written_binding(assignments, writes) : HandlerEvaluation{};
    if (auto blocker = full_blocker(rule, contract, rows, lookups.find_relation)) {
        blocker->written_binding = evaluation.written_binding;
        return blocker;
    }
    if (evaluation.level == HandlerLevel::Delta && !limits_each_written_entity(rule, evaluation.written_binding)) {
        return handler_level(HandlerLevel::Full, "`limit:`", rule.limit->location);
    }
    return evaluation;
}

namespace {

std::vector<RelationEnds> bound_relation_ends(const std::vector<const ExprNode*>& expressions,
                                              const HandlerContract& contract,
                                              const RelationLookup& find_relation) {
    const auto bindings = binding_names(contract);
    std::map<std::string, RelationEnds> found;
    for (const auto* expression : expressions) {
        visit_expression(*expression, [&](const ExprNode& node) {
            const auto* test = std::get_if<RelationTestExpr>(&node.expr);
            if (test == nullptr || !bound_test(*test, bindings, find_relation)) {
                return;
            }
            auto& ends = found.try_emplace(make_canonical_id(test->relation), RelationEnds{.relation = test->relation})
                             .first->second;
            ends.from = ends.from || binds_end(test->from.get(), bindings);
            ends.to   = ends.to || binds_end(test->to.get(), bindings);
        });
    }
    std::vector<RelationEnds> ends;
    ends.reserve(found.size());
    for (auto& [canonical, entry] : found) {
        ends.push_back(std::move(entry));
    }
    return ends;
}

}  // namespace

std::vector<RelationEnds> keep_relation_ends(const RuleNode& rule,
                                             const HandlerContract& contract,
                                             const RelationLookup& find_relation) {
    return bound_relation_ends(keep_clause_expressions(rule), contract, find_relation);
}

std::vector<RelationEnds> handler_relation_ends(const RuleNode& rule,
                                                const EventHandlerNode& handler,
                                                const HandlerContract& contract,
                                                const RelationLookup& find_relation) {
    return bound_relation_ends(row_expressions(rule, handler), contract, find_relation);
}

}  // namespace cactus
