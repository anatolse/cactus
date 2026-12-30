// Run from formal/.
#define CACTUS_TEST_SOURCE_DIR ".."
#include "frontend/execution_graph_scheduler.hpp"
#include "frontend/keep_inputs.hpp"
#include "frontend/projection_fusion.hpp"

#include "../../tests/linked_program.hpp"
#include "backends/cpp-entt/keep_slots.hpp"
#include "backends/cpp-entt/type_utils.hpp"
#include "backends/interp/program_index.hpp"
#include "program_facts.hpp"

#include <functional>
#include <iostream>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
using namespace cactus;
using namespace program_facts;

using Statements = std::vector<std::unique_ptr<StmtNode>>;
using Functions  = std::map<std::string, const FuncNode*>;

std::string node(const std::string& kind, const std::vector<std::string>& parts) {
    std::string text = "[" + quoted(kind);
    for (const auto& part : parts) {
        text += "," + part;
    }
    return text + "]";
}

std::string input(const std::string& name) {
    return node("input", {quoted(name)});
}

std::string pair(const std::string& left, const std::string& right) {
    return node("pair", {left, right});
}

std::string call(const std::string& name, const std::string& argument) {
    return node("call", {quoted(name), argument});
}

std::string call(const std::string& name, const std::vector<std::string>& arguments) {
    if (arguments.empty()) {
        return call(name, input("()"));
    }
    auto packed = arguments.back();
    for (auto next = std::next(arguments.rbegin()); next != arguments.rend(); ++next) {
        packed = pair(*next, packed);
    }
    return call(name, packed);
}

// A whole relation is one place of this owner.
constexpr const char* kRelations = "relation";

// The owner of a place that the body reaches through a binding of a pair.
std::string side(const std::string& binding) {
    return "@" + binding;
}

// How the exports name the entity that an input or a command stands for.
std::string own_target() {
    return node("own", {});
}
std::string named_target(const std::string& entity) {
    return node("named", {quoted(entity)});
}
std::string fresh_target(const std::string& spawned) {
    return node("fresh", {quoted(spawned)});
}

// Marks beside the field names of a command: what else it changes.
constexpr const char* kParent = "std.core.Parent";

std::string state_mark(const std::string& state) {
    return "state " + state;
}

std::optional<std::string> state_of(const SymbolId& trait) {
    const auto state = state_of_variant_trait(trait);
    return state.has_value() ? std::optional(make_canonical_id(*state)) : std::nullopt;
}

template <typename Fields>
std::vector<std::string> field_names(const Fields& fields) {
    std::vector<std::string> names;
    for (const auto& field : fields) {
        names.push_back(field.name);
    }
    return names;
}

template <typename Names>
std::string quoted_names(const Names& names) {
    return json_list(names, [](const std::string& name) { return quoted(name); });
}

// Copies a resolved body. It takes accesses from names and resolved ids, never from the marks
// that contract inference leaves in the tree.
class BodyExport {
public:
    // A name in scope: a numbered local, or an input when it has no number.
    using Scope = std::map<std::string, std::optional<std::size_t>>;

    BodyExport(const interp::ProgramIndex& index, const Functions& functions, std::set<std::string>& reasons)
        : index_(&index)
        , program_(&index.program())
        , functions_(&functions)
        , reasons_(&reasons) {}

    // A rule with only a `without:` has a row too.
    void bind(const FilterClause& clause, bool excludes) {
        has_row_ = excludes || !clause.entries.empty();
        for (const auto& entry : clause.entries) {
            if (!entry.resolved_trait_id.has_value()) {
                reject("an unresolved trait");
                continue;
            }
            row_traits_.push_back(*entry.resolved_trait_id);
            name_trait(entry.resolved_trait_id->local_name, *entry.resolved_trait_id);
            if (entry.alias.has_value()) {
                name_trait(*entry.alias, *entry.resolved_trait_id);
            }
        }
    }

    void bind(const PairClause& pairs) {
        for (const auto& binding : pairs.bindings) {
            bindings_.push_back(binding.name);
            for (const auto& entry : binding.traits) {
                if (entry.alias.has_value() && entry.resolved_trait_id.has_value()) {
                    name_trait(*entry.alias, *entry.resolved_trait_id, side(binding.name));
                }
            }
        }
    }

    // The result of a reducer is a local that has its value before the body starts.
    void add_local(const std::string& name, Scope& scope) {
        scope.insert_or_assign(name, next_slot_++);
    }

    // The inputs that hold an entity, with the entity.
    [[nodiscard]] const std::map<std::string, std::string>& handles() const {
        return handles_;
    }

    std::string statements(const Statements& body, Scope scope) {
        return json_list(body, [&](const auto& statement) { return this->statement(*statement, scope); });
    }

    std::string expression(const ExprNode& expr, const Scope& scope) {
        return std::visit([&](const auto& item) { return value(item, scope); }, expr.expr);
    }

    // Inputs with one value in every activation of a row, `self` included. A phase payload is not listed.
    [[nodiscard]] const std::set<std::string>& constants() const {
        return constants_;
    }

private:
    std::string constant(const std::string& name) {
        constants_.insert(name);
        return input(name);
    }

    std::string entity(const std::string& name, const std::string& target) {
        handles_.emplace(name, target);
        return constant(name);
    }

    std::string reject(const std::string& reason) {
        reasons_->insert(reason);
        return input("?");
    }

    // A trait of the row, or of the entity that `owner` names.
    struct Alias {
        SymbolId trait;
        std::optional<std::string> owner;

        friend bool operator==(const Alias&, const Alias&) = default;
    };

    void name_trait(const std::string& name, const SymbolId& trait, const std::optional<std::string>& owner = {}) {
        const Alias alias{.trait = trait, .owner = owner};
        if (aliases_.emplace(name, alias).first->second != alias) {
            reject("one name for two traits");
        }
    }

    std::string place(const std::optional<std::string>& owner, const SymbolId& trait, const std::string& field) {
        const auto* record = find_program_trait(*program_, make_canonical_id(trait));
        if (record == nullptr || record->is_dimensioned() || record->lost_link.has_value() ||
            record->state.has_value()) {
            return reject("a trait with cells, links or states");
        }
        if (find_field(record->fields, field) == nullptr) {
            return reject("an unknown field");
        }
        const auto key = quoted(make_canonical_id(trait) + "." + field);
        return owner.has_value() ? node("named", {quoted(*owner), key}) : node("own", {key});
    }

    // A bare name means a field only when exactly one trait of the row has it.
    std::string bare_field(const std::string& name) {
        std::map<std::string, SymbolId> owners;
        for (const auto& trait : row_traits_) {
            const auto* record = find_program_trait(*program_, make_canonical_id(trait));
            if (record != nullptr && find_field(record->fields, name) != nullptr) {
                owners.emplace(make_canonical_id(trait), trait);
            }
        }
        return owners.size() == 1 ? place(std::nullopt, owners.begin()->second, name) : reject("an unresolved name");
    }

    std::string trait_access(const TraitAccessExpr& access, const std::string& field) {
        const bool bound = access.pair_binding_index.has_value();
        if (access.link_target.has_value() || access.cell || access.short_form || access.carrier_self ||
            !access.resolved_trait_id.has_value() || (!bound && !access.resolved_entity_id.has_value())) {
            return reject("an access through a link or a cell");
        }
        const auto owner =
            bound ? side(bindings_.at(*access.pair_binding_index)) : make_canonical_id(*access.resolved_entity_id);
        return place(owner, *access.resolved_trait_id, field);
    }

    std::string value(const LiteralExpr& literal, const Scope& /*scope*/) {
        return constant(literal.kind == LiteralExpr::Kind::String ? quoted(literal.value) : literal.value);
    }

    std::string value(const SelfExpr& /*self*/, const Scope& /*scope*/) {
        return entity("self", own_target());
    }

    std::string value(const IdentExpr& ident, const Scope& scope) {
        if (const auto found = scope.find(ident.name); found != scope.end()) {
            return found->second.has_value() ? node("slot", {std::to_string(*found->second)}) : input(ident.name);
        }
        if (ident.resolved_const_id.has_value()) {
            return constant(make_canonical_id(*ident.resolved_const_id));
        }
        if (ident.resolved_entity_id.has_value()) {
            const auto name = make_canonical_id(*ident.resolved_entity_id);
            return entity(name, named_target(name));
        }
        if (std::ranges::contains(bindings_, ident.name)) {
            return entity(side(ident.name), named_target(side(ident.name)));
        }
        return aliases_.contains(ident.name) ? reject("a whole trait as a value") : bare_field(ident.name);
    }

    std::string value(const BinaryExpr& binary, const Scope& scope) {
        const auto left  = expression(*binary.left, scope);
        const bool skips = binary.op == "and" || binary.op == "or";
        return call(binary.op, pair(left, skips ? maybe(*binary.right, scope) : expression(*binary.right, scope)));
    }

    std::string value(const UnaryExpr& unary, const Scope& scope) {
        return call("unary " + unary.op, expression(*unary.operand, scope));
    }

    std::string value(const IfExpr& choice, const Scope& scope) {
        return node(
            "choose",
            {expression(*choice.condition, scope), maybe(*choice.then_expr, scope), maybe(*choice.else_expr, scope)});
    }

    // An expression that a run may leave out.
    std::string maybe(const ExprNode& expr, const Scope& scope) {
        const bool before = std::exchange(may_skip_, true);
        auto text         = expression(expr, scope);
        may_skip_         = before;
        return text;
    }

    std::string value(const ListExpr& list, const Scope& scope) {
        return call("list", expressions(list.elements, scope));
    }

    std::string value(const MemberExpr& member, const Scope& scope) {
        if (member.resolved_enum_member.has_value()) {
            return constant(make_canonical_id(member.resolved_enum_member->enum_id) + "." +
                            member.resolved_enum_member->member);
        }
        if (member.resolved_entity_id.has_value()) {
            const auto name = make_canonical_id(*member.resolved_entity_id);
            return entity(name, named_target(name));
        }
        for (const auto& symbol : {member.resolved_const_id, member.resolved_asset_id}) {
            if (symbol.has_value()) {
                return constant(make_canonical_id(*symbol));
            }
        }
        if (member.resolved_phase_dt.has_value()) {
            const auto name = make_canonical_id(*member.resolved_phase_dt) + ".dt";
            return has_fixed_step(*member.resolved_phase_dt) ? constant(name) : input(name);
        }
        if (const auto* access = std::get_if<TraitAccessExpr>(&member.object->expr)) {
            return trait_access(*access, member.member);
        }
        if (const auto* owner = std::get_if<IdentExpr>(&member.object->expr);
            owner != nullptr && !scope.contains(owner->name) && aliases_.contains(owner->name)) {
            const auto& alias = aliases_.at(owner->name);
            return place(alias.owner, alias.trait, member.member);
        }
        return call("get " + member.member, expression(*member.object, scope));
    }

    std::string value(const CallExpr& call_expr, const Scope& scope) {
        const auto arguments = expressions(call_expr.args, scope);
        std::string names;
        for (const auto& name : call_expr.arg_names) {
            names += " " + name;
        }
        if (call_expr.resolved_struct_id.has_value()) {
            return call(make_canonical_id(*call_expr.resolved_struct_id) + names, arguments);
        }
        if (call_expr.resolved_callee_id.has_value()) {
            return call(operation(*call_expr.resolved_callee_id) + names, arguments);
        }
        if (is_builtin_value_constructor(call_expr)) {
            return call(std::get<IdentExpr>(call_expr.callee->expr).name + names, arguments);
        }
        if (index_->is_text_format(call_expr)) {
            return call("std.text.format" + names, arguments);
        }
        return reject("an unresolved call");
    }

    std::string value(const MatchExpr& match, const Scope& scope) {
        if (match.on_state_slot) {
            return reject("a state match");
        }
        const auto subject = expression(*match.subject, scope);
        auto result        = constant("no match");
        for (auto arm = match.arms.rbegin(); arm != match.arms.rend(); ++arm) {
            const auto body = maybe(*arm->body, scope);
            result = is_wildcard_pattern(*arm->pattern)
                         ? body
                         : node("choose", {call("==", pair(subject, maybe(*arm->pattern, scope))), body, result});
        }
        return result;
    }

    std::string value(const SpawnExpr& spawn, const Scope& scope) {
        if (in_function_) {
            return reject("commands in a function");
        }
        if (may_skip_) {
            return reject("a spawn that may not run");
        }
        before_.push_back(spawned(spawn, scope));
        const auto name = "spawned " + std::to_string(handles_.size());
        handles_.emplace(name, fresh_target(make_canonical_id(*spawn.resolved_template_id)));
        return input(name);
    }
    std::string value(const QueryCallExpr& /*query*/, const Scope& /*scope*/) {
        return reject("a world query");
    }
    std::string value(const TraitAccessExpr& /*access*/, const Scope& /*scope*/) {
        return reject("a whole trait as a value");
    }
    std::string value(const RelationTestExpr& test, const Scope& scope) {
        const auto end = [&](const auto& expr) { return expr == nullptr ? constant("any") : expression(*expr, scope); };
        return call("holds",
                    pair(node("named", {quoted(kRelations), quoted(make_canonical_id(test.relation))}),
                         pair(end(test.from), end(test.to))));
    }

    std::vector<std::string> expressions(const std::vector<std::unique_ptr<ExprNode>>& items, const Scope& scope) {
        std::vector<std::string> values;
        for (const auto& item : items) {
            values.push_back(expression(*item, scope));
        }
        return values;
    }

    // The name of a call that only computes a value. Any other function adds a reason.
    std::string operation(const SymbolId& callee) {
        const auto name    = make_canonical_id(callee);
        const auto& module = callee.module.name;
        if (module == "std.math" && (callee.local_name == "max" || callee.local_name == "min")) {
            return callee.local_name;
        }
        const auto* resolved = find_program_func(*program_, callee);
        const auto found     = functions_->find(name);
        if (resolved == nullptr || found == functions_->end()) {
            reject("an unknown function");
        } else if (resolved->is_extern) {
            if (!only_computes(module)) {
                reject("native call " + name);
            }
        } else if (checked_.insert(name).second) {
            check_function(*found->second, *resolved);
        }
        return name;
    }

    bool has_fixed_step(const SymbolId& phase) const {
        return std::ranges::any_of(program_->execution_graph.phases, [&](const PhasePlan& plan) {
            return plan.phase == phase && plan.every_seconds.has_value();
        });
    }

    // Kept apart from the compiler's own table of effects, which this check does not trust.
    static bool only_computes(const std::string& module) {
        return module == "std.math" || module.starts_with("std.math.") || module == "std.random";
    }

    void check_function(const FuncNode& function, const ResolvedFunc& resolved) {
        const auto of_trait = [](const auto& param) { return param.type.kind == TypeKind::TraitRef; };
        if (std::ranges::any_of(resolved.params, of_trait)) {
            reject("a trait parameter");
            return;
        }
        BodyExport body(*index_, *functions_, *reasons_);
        body.checked_     = checked_;
        body.in_function_ = true;
        Scope scope;
        for (const auto& param : function.params) {
            scope.emplace(param.name, std::nullopt);
        }
        (void)body.statements(function.body, scope);
        checked_ = std::move(body.checked_);
    }

    // A spawn inside an expression becomes a step before the statement.
    std::string statement(const StmtNode& statement, Scope& scope) {
        auto outer       = std::exchange(before_, {});
        const bool skips = std::exchange(may_skip_, false);
        auto text        = std::visit([&](const auto& item) { return step(item, scope); }, statement.stmt);
        may_skip_        = skips;
        std::string first;
        for (const auto& item : std::exchange(before_, std::move(outer))) {
            first += item + ",";
        }
        return first + text;
    }

    std::string issue(const std::string& kind,
                      const std::string& target,
                      const std::vector<std::string>& fields,
                      const std::vector<std::string>& entities,
                      const std::vector<std::string>& data,
                      const std::vector<std::string>& ends = {}) {
        return node("issue",
                    {quoted(kind),
                     quoted(target),
                     quoted_names(fields),
                     json_list(entities, std::identity{}),
                     quoted_names(ends),
                     data.empty() ? input("()") : call("data", data)});
    }

    std::vector<std::string> values(const std::vector<FieldAssignment>& assignments, const Scope& scope) {
        std::vector<std::string> data;
        for (const auto& assignment : assignments) {
            data.push_back(expression(*assignment.value, scope));
        }
        return data;
    }

    // Without a target a command acts on the own row, if there is one.
    std::string target_entity(const std::optional<std::unique_ptr<ExprNode>>& target, const Scope& scope) {
        if (target.has_value()) {
            return expression(**target, scope);
        }
        return has_row_ ? entity("self", own_target()) : input("no entity");
    }

    // Adds what the traits and the children name to `data`. True if one of them is linked to a parent.
    bool overrides(const std::vector<ArchetypeTraitEntry>& traits,
                   const std::vector<ChildOverrideNode>& children,
                   const Scope& scope,
                   std::vector<std::string>& data) {
        bool linked = false;
        for (const auto& trait : traits) {
            linked = linked ||
                     (trait.resolved_trait_id.has_value() && make_canonical_id(*trait.resolved_trait_id) == kParent);
            for (auto& value : values(trait.assignments, scope)) {
                data.push_back(std::move(value));
            }
        }
        for (const auto& child : children) {
            linked |= overrides(child.traits, child.children, scope, data);
        }
        return linked;
    }

    template <typename Spawn>
    std::string spawned(const Spawn& spawn, const Scope& scope) {
        if (!spawn.resolved_template_id.has_value()) {
            return reject("an unresolved template");
        }
        auto data         = values(spawn.arguments.values, scope);
        const bool linked = overrides(spawn.overrides, spawn.child_overrides, scope, data);
        return issue("spawn",
                     make_canonical_id(*spawn.resolved_template_id),
                     linked ? std::vector<std::string>{kParent} : std::vector<std::string>{},
                     {},
                     data);
    }

    // A change of a trait. A variant changes its whole state as well.
    std::string change(const char* kind,
                       const std::optional<SymbolId>& trait,
                       std::vector<std::string> fields,
                       const std::string& entity,
                       const std::vector<std::string>& data) {
        if (!trait.has_value()) {
            return reject("an unresolved trait");
        }
        if (const auto state = state_of(*trait); state.has_value()) {
            fields.push_back(state_mark(*state));
        }
        return issue(kind, make_canonical_id(*trait), fields, {entity}, data);
    }

    std::string row_change(const char* kind,
                           const std::optional<SymbolId>& relation,
                           const ExprNode& from,
                           const ExprNode& to,
                           const std::vector<FieldAssignment>* args,
                           const Scope& scope) {
        const auto* record = relation.has_value() ? EnttCodegenUtils::find_relation(*program_, *relation) : nullptr;
        if (record == nullptr) {
            return reject("an unresolved relation");
        }
        const auto end = [&](const ExprNode& expr) {
            return is_wildcard_pattern(expr) ? input("_") : expression(expr, scope);
        };
        const auto fields = args == nullptr ? std::vector<std::string>{} : field_names(record->fields);
        const std::vector<std::string> entities{end(from), end(to)};
        return issue(kind,
                     make_canonical_id(*relation),
                     fields,
                     entities,
                     args == nullptr ? std::vector<std::string>{} : values(*args, scope),
                     {make_canonical_id(record->from.trait), make_canonical_id(record->to.trait)});
    }

    std::string set(std::size_t slot, const std::string& value) {
        return node("set", {std::to_string(slot), value});
    }

    std::string step(const LetStmt& let, Scope& scope) {
        const auto value = expression(*let.value, scope);
        const auto slot  = next_slot_++;
        scope.insert_or_assign(let.name, slot);
        return set(slot, value);
    }

    std::string step(const ExprStmt& statement, Scope& scope) {
        return set(next_slot_++, expression(*statement.expr, scope));
    }

    std::string step(const ReturnStmt& statement, Scope& scope) {
        if (statement.value.has_value()) {
            (void)expression(**statement.value, scope);
        }
        return node("stop", {});
    }

    std::string step(const IfStmt& branch, Scope& scope) {
        auto otherwise = statements(branch.else_body, scope);
        for (auto next = branch.else_if_branches.rbegin(); next != branch.else_if_branches.rend(); ++next) {
            const auto condition = maybe(*next->condition, scope);
            otherwise            = "[" + node("branch", {condition, statements(next->body, scope), otherwise}) + "]";
        }
        return node("branch", {expression(*branch.condition, scope), statements(branch.then_body, scope), otherwise});
    }

    // `old` is the assigned place and `path` the component below it.
    std::string assigned(const VarAssign& assign,
                         const std::string& old,
                         const std::vector<std::string>& path,
                         const Scope& scope) {
        std::string component;
        for (const auto& part : path) {
            component += "." + part;
        }
        auto value = expression(*assign.value, scope);
        if (assign.op == "+=" || assign.op == "-=") {
            value = assign.op == "-=" ? call("negative", value) : value;
            return call("+", pair(old, component.empty() ? value : call("only " + component, value)));
        }
        if (assign.op != "=") {
            const auto current = component.empty() ? old : call("get " + component, old);
            value              = call(assign.op.substr(0, assign.op.size() - 1), pair(current, value));
        }
        return component.empty() ? value : call("with " + component, pair(old, value));
    }

    std::string step(const VarAssign& assign, Scope& scope) {
        if (assign.target != nullptr) {
            std::vector<std::string> path;
            const auto* base = assign.target.get();
            while (const auto* member = std::get_if<MemberExpr>(&base->expr)) {
                path.insert(path.begin(), member->member);
                base = member->object.get();
            }
            const auto* access = std::get_if<TraitAccessExpr>(&base->expr);
            return access == nullptr || path.empty()
                       ? reject("an unknown write target")
                       : write(assign, trait_access(*access, path.front()), {path.begin() + 1, path.end()}, scope);
        }
        if (const auto found = scope.find(assign.name); found != scope.end()) {
            if (!found->second.has_value()) {
                return reject("a write to an input");
            }
            const auto slot = *found->second;
            return set(slot, assigned(assign, node("slot", {std::to_string(slot)}), assign.path, scope));
        }
        if (const auto alias = aliases_.find(assign.name); alias != aliases_.end()) {
            return assign.path.empty() ? reject("a whole trait as a value")
                                       : write(assign,
                                               place(alias->second.owner, alias->second.trait, assign.path.front()),
                                               {assign.path.begin() + 1, assign.path.end()},
                                               scope);
        }
        return write(assign, bare_field(assign.name), assign.path, scope);
    }

    std::string write(const VarAssign& assign,
                      const std::string& target,
                      const std::vector<std::string>& path,
                      const Scope& scope) {
        return node("write", {target, assigned(assign, target, path, scope)});
    }

    // Inside a function only the reasons matter, so a loop just has its parts visited.
    std::string step(const ForeachStmt& loop, Scope& scope) {
        if (!in_function_) {
            return reject("a loop");
        }
        const auto* range = std::get_if<CallExpr>(&loop.iterable->expr);
        const auto* name  = range == nullptr ? nullptr : std::get_if<IdentExpr>(&range->callee->expr);
        if (name != nullptr && name->name == "range" && !range->resolved_callee_id.has_value()) {
            (void)expressions(range->args, scope);
        } else {
            (void)expression(*loop.iterable, scope);
        }
        auto inner = scope;
        inner.insert_or_assign(loop.var_name, std::nullopt);
        return statements(loop.body, inner);
    }

    // The arms become nested branches, so no arm can start another one.
    std::string step(const MatchStmt& match, Scope& scope) {
        const bool own_traits = match.kind == MatchKind::Trait && std::holds_alternative<SelfExpr>(match.subject->expr);
        if (match.kind != MatchKind::Value && !own_traits) {
            return reject(match.kind == MatchKind::State ? "a state match" : "a match on the traits of another entity");
        }
        const auto subject = own_traits ? std::string{} : expression(*match.subject, scope);
        const auto test    = [&](const MatchStmtArm& arm) {
            if (arm.is_wildcard()) {
                return constant("true");
            }
            return own_traits ? trait_test(arm) : call("==", pair(subject, maybe(*arm.pattern, scope)));
        };
        std::string chain;
        for (const auto& arm : match.arms | std::views::reverse) {
            const auto condition = test(arm);
            chain                = node("branch", {condition, statements(arm.body, scope), "[" + chain + "]"});
        }
        return chain;
    }

    std::string trait_test(const MatchStmtArm& arm) {
        if (!arm.resolved_trait_id.has_value()) {
            return reject("an unresolved trait");
        }
        if (arm.alias.has_value()) {
            name_trait(*arm.alias, *arm.resolved_trait_id);
        }
        return node("own", {quoted(make_canonical_id(*arm.resolved_trait_id))});
    }

    std::string step(const EmitStmt& emit, Scope& scope) {
        if (!emit.resolved_event_id.has_value()) {
            return reject("an unresolved event");
        }
        std::vector<std::string> entities;
        if (emit.target.has_value()) {
            entities.push_back(expression(**emit.target, scope));
        }
        return issue("emit", make_canonical_id(*emit.resolved_event_id), {}, entities, values(emit.payload, scope));
    }
    std::string step(const ProjectTraitStmt& /*project*/, Scope& /*scope*/) {
        return reject("projections");
    }

    std::string step(const LoadStmt& /*load*/, Scope& /*scope*/) {
        return reject("load, which no contract lists");
    }

    std::string step(const SpawnStmt& spawn, Scope& scope) {
        return spawned(spawn, scope);
    }

    std::string step(const DestroyStmt& destroy, Scope& scope) {
        return issue("destroy", "", {}, {target_entity(destroy.target_expr, scope)}, {});
    }

    // An added trait gets a value for each field.
    std::string step(const AddTraitStmt& add, Scope& scope) {
        const auto* record = add.resolved_trait_id.has_value()
                                 ? find_program_trait(*program_, make_canonical_id(*add.resolved_trait_id))
                                 : nullptr;
        if (record == nullptr) {
            return reject("an unresolved trait");
        }
        const auto entity = target_entity(add.target_expr, scope);
        return change("add", add.resolved_trait_id, field_names(record->fields), entity, values(add.args, scope));
    }

    std::string step(const RemoveTraitStmt& remove, Scope& scope) {
        return change("remove", remove.resolved_trait_id, {}, target_entity(remove.target_expr, scope), {});
    }

    std::string step(const SetTraitStmt& set, Scope& scope) {
        return change("set",
                      set.resolved_trait_id,
                      field_names(set.args),
                      expression(*set.target_expr, scope),
                      values(set.args, scope));
    }

    std::string step(const AddRelationStmt& add, Scope& scope) {
        return row_change("add", add.resolved_relation_id, *add.from, *add.to, &add.args, scope);
    }

    std::string step(const RemoveRelationStmt& remove, Scope& scope) {
        return row_change("remove", remove.resolved_relation_id, *remove.from, *remove.to, nullptr, scope);
    }

    const interp::ProgramIndex* index_;
    const DecoratedProgram* program_;
    const Functions* functions_;
    std::set<std::string>* reasons_;
    std::set<std::string> constants_{"()"};
    std::vector<SymbolId> row_traits_;
    std::map<std::string, Alias> aliases_;
    std::vector<std::string> bindings_;
    std::map<std::string, std::string> handles_;
    std::vector<std::string> before_;
    std::set<std::string> checked_;
    std::size_t next_slot_ = 0;
    bool in_function_      = false;
    bool has_row_          = false;
    bool may_skip_         = false;
};

void rule_reasons(const RuleNode& rule, std::set<std::string>& reasons) {
    const auto add_if = [&](bool used, const char* reason) {
        if (used) {
            reasons.insert(reason);
        }
    };
    const auto binds = [&](auto test) {
        return rule.pairs.has_value() && std::ranges::any_of(rule.pairs->bindings, test);
    };
    add_if(rule.rows.has_value() || rule.row_join.has_value() || binds(&PairBindingNode::is_row), "relation rows");
    add_if(rule.cells.has_value() || binds(&PairBindingNode::cell), "trait cells");
    add_if(rule.keep.has_value(), "a keep rule");
    add_if(!rule.pairs.has_value() && (rule.limit.has_value() || !rule.order_by.empty()), "a limit or row order");
    add_if(rule.repeat.has_value(), "a repeat clause");
    add_if(is_drawing_rule(rule), "a drawing rule");
}

struct Exported {
    std::string body    = "[]";
    std::string gate    = "[]";
    std::string where   = "[]";         // the conditions of a rule over pairs
    std::string clauses = "[]";         // what else chooses the pairs, and what gives the reducers their values
    std::string keys    = "[]";         // the equalities that the plan looks pairs up by, the indexed side first
    std::string picks   = "\"other\"";  // `all` pairs, or the side that takes one
    std::vector<std::string> bindings;
    std::set<std::string> constants;
    std::map<std::string, std::string> handles;
};

void add_pair_clauses(const RuleNode& rule,
                      BodyExport& body,
                      BodyExport::Scope& scope,
                      std::vector<std::string>& clauses) {
    const auto add = [&](const std::unique_ptr<ExprNode>& expression, const BodyExport::Scope& names) {
        if (expression != nullptr) {
            clauses.push_back(body.expression(*expression, names));
        }
    };
    if (rule.reduce.has_value()) {
        const auto of_pair = scope;
        for (const auto& reducer : rule.reduce->reducers) {
            add(reducer.input, of_pair);
            add(reducer.default_value, of_pair);
            add(reducer.key, of_pair);
            body.add_local(reducer.name, scope);
        }
    }
    for (const auto& key : rule.order_by) {
        add(key.expression, scope);
    }
    if (rule.limit.has_value()) {
        add(rule.limit->count, scope);
        for (const auto& part : rule.limit->parts) {
            add(part.count, scope);
        }
    }
}

// Which pairs that pass `where:` a pass runs: all, or one for each entity of a side.
std::string picks_of(const RuleNode& rule) {
    if (rule.reduce.has_value() || !rule.order_by.empty() || rule.repeat.has_value()) {
        return "other";
    }
    if (!rule.limit.has_value()) {
        return "all";
    }
    const auto& parts = rule.limit->parts;
    const bool one = parts.size() == 1 && parts.front().constant_count == 1 && !parts.front().from_endpoint.has_value();
    return one ? side(parts.front().binding) : "other";
}

Exported handler_body(const interp::ProgramIndex& index,
                      const Functions& functions,
                      const RuleNode& rule,
                      const EventHandlerNode& handler,
                      const HandlerContract* contract,
                      std::set<std::string>& reasons) {
    BodyExport body(index, functions, reasons);
    body.bind(rule.filter, !rule.exclude.entries.empty());
    if (rule.pairs.has_value()) {
        body.bind(*rule.pairs);
    }
    BodyExport::Scope scope{{handler.event_name, std::nullopt}};
    if (handler.alias.has_value()) {
        scope.emplace(*handler.alias, std::nullopt);
    }
    const auto conditions_of = [&](const auto& clause) {
        std::vector<std::string> conditions;
        if (clause.has_value()) {
            for (const auto& predicate : clause->predicates) {
                conditions.push_back(body.expression(*predicate, scope));
            }
        }
        return conditions;
    };
    const auto gate = conditions_of(rule.when_clause);
    auto conditions = conditions_of(rule.where_clause);
    std::vector<std::string> clauses;
    std::vector<std::string> keys;
    std::vector<std::string> bindings;
    if (rule.pairs.has_value()) {
        for (const auto& binding : rule.pairs->bindings) {
            bindings.push_back(side(binding.name));
        }
        if (contract != nullptr && contract->equality_join.has_value()) {
            for (const auto& key : contract->equality_join->keys) {
                const auto& predicate = *rule.where_clause->predicates.at(key.predicate_index);
                keys.push_back("[" + program_facts::quoted(bindings.at(key.binding)) + ",[" +
                               body.expression(*resolve_expr_path(predicate, key.member), scope) + "," +
                               body.expression(*resolve_expr_path(predicate, key.query), scope) + "]]");
            }
        }
        add_pair_clauses(rule, body, scope, clauses);
    }
    auto text = body.statements(handler.body, scope);
    if (!rule.pairs.has_value()) {
        for (const auto& condition : std::exchange(conditions, {}) | std::views::reverse) {
            text = "[" + node("branch", {condition, text, "[]"}) + "]";
        }
    }
    return {.body      = text,
            .gate      = json_list(gate, std::identity{}),
            .where     = json_list(conditions, std::identity{}),
            .clauses   = json_list(clauses, std::identity{}),
            .keys      = json_list(keys, std::identity{}),
            .picks     = quoted(picks_of(rule)),
            .bindings  = bindings,
            .constants = body.constants(),
            .handles   = body.handles()};
}

struct Facts {
    std::set<std::string> reads;
    std::map<std::string, std::string> writes;
    std::set<std::pair<std::string, std::string>> named_reads;
    std::set<std::pair<std::string, std::string>> named_writes;
};

template <typename Visit>
void each_field(const DecoratedProgram& program,
                const SymbolId& trait,
                const FieldAccess& access,
                std::set<std::string>& reasons,
                Visit visit) {
    const auto name    = make_canonical_id(trait);
    const auto* record = trait.kind == SymbolKind::Trait ? find_program_trait(program, name) : nullptr;
    if (record == nullptr) {
        reasons.insert("a contract on " + name);
        return;
    }
    for (const auto& field : record->fields) {
        if (access.covers(field.name)) {
            visit(name + "." + field.name, field.name);
        }
    }
}

// The contract does not say through which binding a pair rule reaches a trait, so each one that requires it counts.
void add_sides(const HandlerContract& contract, Facts& facts) {
    for (const auto& binding : contract.pair_bindings) {
        const auto required = [&](const std::string& field) {
            return std::ranges::any_of(binding.required_traits, [&](const SymbolId& trait) {
                return field.starts_with(make_canonical_id(trait) + ".");
            });
        };
        for (const auto& field : facts.reads | std::views::filter(required)) {
            facts.named_reads.emplace(side(binding.name), field);
        }
        for (const auto& field : facts.writes | std::views::keys | std::views::filter(required)) {
            facts.named_writes.emplace(side(binding.name), field);
        }
    }
}

Facts facts_of(const DecoratedProgram& program, const HandlerContract& contract, std::set<std::string>& reasons) {
    Facts facts;
    for (const auto& trait : contract.reads) {
        if (trait.kind == SymbolKind::Relation) {
            facts.reads.insert(make_canonical_id(trait));
            facts.named_reads.emplace(kRelations, make_canonical_id(trait));
            continue;
        }
        const auto access = field_access(contract.read_fields, trait);
        // A trait test is recorded as a read of the whole trait.
        if (access.all) {
            facts.reads.insert(make_canonical_id(trait));
        }
        each_field(program, trait, access, reasons, [&](const auto& key, const auto&) { facts.reads.insert(key); });
    }
    for (const auto& trait : contract.writes) {
        each_field(program,
                   trait,
                   field_access(contract.write_fields, trait),
                   reasons,
                   [&](const auto& key, const auto& field) {
                       facts.writes[key] = write_kind_name(write_kind(contract, trait, field));
                   });
    }
    const auto named = [&](const NamedFieldTable& table, auto& out) {
        for (const auto& [entity, traits] : table) {
            for (const auto& [trait, access] : traits) {
                each_field(program, trait, access, reasons, [&](const auto& key, const auto&) {
                    out.emplace(make_canonical_id(entity), key);
                });
            }
        }
    };
    named(contract.named_reads, facts.named_reads);
    named(contract.named_writes, facts.named_writes);
    add_sides(contract, facts);
    return facts;
}

std::string target_text(const HandlerContract& contract, const EntityTarget& target) {
    switch (target.kind) {
        case EntityTargetKind::Self:
            return own_target();
        case EntityTargetKind::PairBinding:
            return named_target(side(contract.pair_bindings.at(target.binding_index).name));
        case EntityTargetKind::Named:
            return named_target(make_canonical_id(target.symbol.value()));
        case EntityTargetKind::Spawned:
            return fresh_target(make_canonical_id(target.symbol.value()));
        case EntityTargetKind::Unknown:
            return "null";
    }
    std::unreachable();
}

std::set<std::string> assigned_fields(const DecoratedProgram& program, const InferredHandlerCommand& command) {
    std::set<std::string> fields;
    const auto add = [&](const auto* record) {
        for (const auto& field : record->fields) {
            if (command.patched->covers(field.name)) {
                fields.insert(field.name);
            }
        }
    };
    if (!command.patched.has_value() || !command.target.has_value()) {
        return fields;
    }
    if (command.target->kind == SymbolKind::Relation) {
        if (const auto* relation = EnttCodegenUtils::find_relation(program, *command.target); relation != nullptr) {
            add(relation);
        }
    } else if (const auto* trait = find_program_trait(program, make_canonical_id(*command.target)); trait != nullptr) {
        add(trait);
    }
    return fields;
}

// The commands and events of the contract. Each entry stands for all sites with its kind and target.
std::vector<std::string> entries_of(const DecoratedProgram& program, const HandlerContract& contract) {
    const auto entry = [&](const std::string& kind,
                           const std::string& target,
                           const std::set<std::string>& fields,
                           const std::string& targets,
                           const std::string& sure) {
        return "[" + quoted(kind) + "," + quoted(target) + "," + quoted_names(fields) + "," + targets + "," + sure +
               "]";
    };
    std::vector<std::string> entries;
    for (const auto& command : contract.commands) {
        auto fields = assigned_fields(program, command);
        if (command.attaches) {
            fields.insert(kParent);
        }
        if (command.target.has_value()) {
            const auto state = state_of_variant_trait(*command.target);
            if (state.has_value() && contract.storage_writes.contains(state_slot_trait(*state))) {
                fields.insert(state_mark(make_canonical_id(*state)));
            }
        }
        const bool row  = command.target.has_value() && command.target->kind == SymbolKind::Relation;
        const auto flag = [](bool sure) { return std::string(sure ? "true" : "false"); };
        entries.push_back(entry(
            handler_command_kind_name(command.kind),
            command.target.has_value() ? make_canonical_id(*command.target) : "",
            fields,
            json_list(command.entities, [&](const EntityTarget& target) { return target_text(contract, target); }),
            row ? "[" + flag(command.sure_ends.from) + "," + flag(command.sure_ends.to) + "]" : "[]"));
    }
    std::set<std::string> events;
    for (const auto& event : contract.emits) {
        events.insert(make_canonical_id(event));
    }
    for (const auto& event : events) {
        entries.push_back(entry("emit", event, {}, "[]", "[]"));
    }
    return entries;
}

// The traits that the source of a rule requires of its row or its bindings.
std::vector<std::string> carried(const RuleNode& rule) {
    std::vector<std::string> carries;
    const auto add = [&](const std::string& target, const std::vector<FilterEntry>& entries) {
        for (const auto& entry : entries) {
            if (entry.resolved_trait_id.has_value()) {
                carries.push_back("[" + target + "," + quoted(*entry.resolved_trait_id) + "]");
            }
        }
    };
    add(own_target(), rule.filter.entries);
    if (rule.pairs.has_value()) {
        for (const auto& binding : rule.pairs->bindings) {
            add(named_target(side(binding.name)), binding.traits);
        }
    }
    return carries;
}

// The traits and states of which something can see the order of changes: a handler that runs on each
// change, the fault of a second `single` carrier, or the list of children.
std::set<std::string> ordered_changes(const DecoratedProgram& program, const ProgramNode& ast) {
    std::set<std::string> names{kParent};
    each_rule(ast, [&](const auto& rule) {
        for (const auto& handler : rule.handlers) {
            if (handler.resolved_trigger.has_value() && handler.resolved_trigger->is_lifecycle()) {
                const auto& symbol = handler.resolved_trigger->symbol;
                const auto name    = make_canonical_id(symbol);
                names.insert(name);
                names.insert(state_mark(state_of(symbol).value_or(name)));
            }
        }
    });
    for (const auto& [_, trait] : program.traits) {
        if (trait.is_single && trait.symbol_id.has_value()) {
            names.insert(make_canonical_id(*trait.symbol_id));
        }
    }
    return names;
}

const HandlerContract* contract_of(const DecoratedProgram& program,
                                   const SymbolId& rule,
                                   const ResolvedHandlerTrigger& trigger) {
    const auto& handlers = program.execution_graph.handlers;
    const auto found     = std::ranges::find_if(handlers, [&](const HandlerNode& handler) {
        return handler.identity.rule == rule && handler.identity.trigger == trigger;
    });
    return found == handlers.end() ? nullptr : &found->contract;
}

// Only a pass over single entities has a row order of its own.
std::string row_order(const HandlerContract* contract) {
    if (contract == nullptr || contract->domain_kind != HandlerDomainKind::Unary) {
        return "none";
    }
    return contract->iteration_order == IterationOrder::Free ? "free" : "creation";
}

struct Domain {
    std::string side;  // empty for the own row
    std::span<const SymbolId> required;
    std::span<const SymbolId> excluded;
};

std::vector<Domain> domains_of(const HandlerContract& contract) {
    if (contract.domain_kind == HandlerDomainKind::Unary) {
        return {{.side = "", .required = contract.selection, .excluded = contract.exclusion}};
    }
    std::vector<Domain> domains;
    for (const auto& binding : contract.pair_bindings) {
        domains.push_back(
            {.side = side(binding.name), .required = binding.required_traits, .excluded = binding.excluded_traits});
    }
    return domains;
}

// No reachable entity lies in both domains. A domain that no entity matches proves nothing.
bool apart(const ReachabilityFacts& facts, const Domain& left, const Domain& right) {
    const auto matches = [](const Domain& domain) {
        return [&](const ReachableTraitSet& set) { return set.may_match(domain.required, domain.excluded); };
    };
    return facts.derived && std::ranges::any_of(facts.trait_sets, matches(left)) &&
           std::ranges::any_of(facts.trait_sets, matches(right)) &&
           std::ranges::none_of(facts.trait_sets | std::views::filter(matches(left)), matches(right));
}

// The fields whose write changes one of the slots.
std::set<std::string> fields_in(const DecoratedProgram& program,
                                const KeepSlotPlan& plan,
                                const std::vector<std::uint32_t>& slots) {
    const auto listed = [&](std::uint32_t slot) { return std::ranges::contains(slots, slot); };
    std::set<std::string> fields;
    for (const auto& [_, trait] : program.traits) {
        for (const auto& field : trait.fields) {
            if (trait.symbol_id.has_value() &&
                std::ranges::any_of(plan.write_slots(*trait.symbol_id, field.name), listed)) {
                fields.insert(make_canonical_id(*trait.symbol_id) + "." + field.name);
            }
        }
    }
    return fields;
}

std::string fold_of(const DecoratedProgram& program, const KeepSlotPlan& plan, const KeepSlotPlan::Handler& unit) {
    if (!unit.fold.has_value()) {
        return "null";
    }
    const auto& fold     = plan.folds().at(*unit.fold);
    const auto& trigger  = fold.members.front().trigger;
    const auto is_member = [&](const HandlerIdentity& handler) { return std::ranges::contains(fold.members, handler); };
    std::vector<HandlerIdentity> order;
    for (const auto& handler : program.execution_graph.stable_topological_order) {
        if (handler.trigger == trigger) {
            order.push_back(handler);
        }
    }
    const auto first = std::ranges::find_if(order, is_member);
    const auto last  = std::ranges::find_if(order | std::views::reverse, is_member).base();
    order            = std::vector<HandlerIdentity>(first, last);

    std::vector<std::string> disjoint;
    for (const auto& handler : order) {
        const auto* other = is_member(handler) ? nullptr : contract_of(program, handler.rule, trigger);
        if (other == nullptr) {
            continue;
        }
        for (const auto& member : fold.members) {
            const auto targets = domains_of(*contract_of(program, member.rule, trigger));
            for (const auto& domain : domains_of(*other)) {
                for (const auto& target : targets) {
                    if (apart(program.reachability, domain, target)) {
                        disjoint.push_back("[[" + quoted(handler.rule) + "," + quoted(domain.side) + "],[" +
                                           quoted(member.rule) + "," + quoted(target.side) + "]]");
                    }
                }
            }
        }
    }
    const auto follows = fields_in(program, plan, fold.field_slots);
    const auto rule    = [](const HandlerIdentity& handler) { return quoted(handler.rule); };
    const auto name    = [](const std::string& text) { return quoted(text); };
    return "{\"members\":" + json_list(fold.members, rule) + ",\"order\":" + json_list(order, rule) +
           ",\"apart\":" + json_list(disjoint, std::identity{}) + ",\"follows\":" + json_list(follows, name) + "}";
}

// What a handler may change besides the fields that its contract lists.
std::set<std::string> hidden_parts(const HandlerContract& contract) {
    std::set<std::string> parts;
    if (!contract.projects.empty()) {
        parts.insert("projections");
    }
    if (!contract.native_spawns.empty()) {
        parts.insert("native spawns");
    }
    if (contract.effect_acts.contains("external")) {
        parts.insert("external effects");
    }
    return parts;
}

// What a handler that runs by changes follows, by name, and the selection its rule declares.
std::string unit_of(const DecoratedProgram& program,
                    const KeepSlotPlan& plan,
                    const RuleNode& rule,
                    const HandlerIdentity& identity) {
    const auto* unit = plan.handler(identity);
    if (unit == nullptr) {
        return "null";
    }
    const auto followed = [&](std::uint32_t slot) { return std::ranges::contains(unit->slots, slot); };
    auto follows        = fields_in(program, plan, unit->slots);
    std::set<std::string> lets;
    for (const auto& [_, trait] : program.traits) {
        if (!trait.symbol_id.has_value()) {
            continue;
        }
        const auto name = make_canonical_id(*trait.symbol_id);
        if (const auto slot = plan.trait_slot(*trait.symbol_id); slot.has_value() && followed(*slot)) {
            follows.insert(name);
        }
        for (const auto& field : trait.fields) {
            if (field.is_let) {
                lets.insert(name + "." + field.name);
            }
        }
    }
    // The plan names no relation slots, so read them from what the program attaches.
    const auto setup = plan.emit_setup(program);
    for (const auto& [_, relation] : program.relations) {
        const auto& symbol  = relation.symbol_id.value();
        const auto attached = [&](const KeepSlotPlan::RelationInput& input) {
            return setup.contains("uncompacted_relation_store<" + EnttCodegenUtils::relation_cpp_name(symbol) +
                                  ">(registry).attach(feeds, " + std::to_string(input.slot) + ");");
        };
        if (std::ranges::any_of(unit->relations, attached)) {
            follows.insert(make_canonical_id(symbol));
        }
    }
    // A derived relation is not stored. It changes only with the relation at the start of its derivation.
    for (const auto& [_, relation] : program.relations) {
        const auto* stored = &relation;
        while (stored != nullptr && stored->derivation.has_value()) {
            stored = EnttCodegenUtils::find_relation(program, stored->derivation->source);
        }
        if (stored != nullptr && follows.contains(make_canonical_id(stored->symbol_id.value()))) {
            follows.insert(make_canonical_id(relation.symbol_id.value()));
        }
    }
    std::set<std::string> required;
    std::set<std::string> excluded;
    const auto select = [](const std::vector<FilterEntry>& entries, std::set<std::string>& traits) {
        for (const auto& entry : entries) {
            traits.insert(entry.resolved_trait_id.has_value() ? make_canonical_id(*entry.resolved_trait_id)
                                                              : entry.qualified_name);
        }
    };
    select(rule.filter.entries, required);
    select(rule.exclude.entries, excluded);
    if (rule.pairs.has_value()) {
        for (const auto& binding : rule.pairs->bindings) {
            select(binding.traits, required);
            select(binding.exclude.entries, excluded);
        }
    }
    const auto name = [](const std::string& text) { return quoted(text); };
    return std::string("{\"level\":") + (unit->evaluation.level == HandlerLevel::Delta ? "\"delta\"" : "\"full\"") +
           ",\"requires\":" + json_list(required, name) + ",\"excludes\":" + json_list(excluded, name) +
           ",\"follows\":" + json_list(follows, name) + ",\"lets\":" + json_list(lets, name) +
           ",\"fold\":" + fold_of(program, plan, *unit) +
           ",\"fused\":" + std::to_string(fused_reads_of(program, identity).size()) + "}";
}

template <typename Rule>
void print_handlers(const interp::ProgramIndex& index,
                    const Functions& functions,
                    const KeepSlotPlan& plan,
                    const std::set<std::string>& visible,
                    const Rule& rule,
                    bool& first) {
    const auto& program = index.program();
    for (const auto& handler : rule.handlers) {
        const auto& trigger  = handler.resolved_trigger.value();
        const auto& id       = rule.resolved_rule_id.value();
        const auto* contract = contract_of(program, id, trigger);
        std::set<std::string> reasons;
        std::set<std::string> hidden;
        std::string unit = "null";
        std::vector<std::string> carries;
        bool over_pairs = false;
        Exported exported;
        if constexpr (std::is_same_v<Rule, RuleNode>) {
            rule_reasons(rule, reasons);
            over_pairs = rule.pairs.has_value();
            carries    = carried(rule);
            if (handler.has_lifecycle_trigger()) {
                reasons.insert("a lifecycle trigger");
            }
            if (reasons.empty()) {
                exported = handler_body(index, functions, rule, handler, contract, reasons);
            }
            unit = unit_of(program, plan, rule, {.rule = id, .trigger = trigger});
        } else {
            reasons.insert("an external handler");
            hidden.insert("an external body");
        }
        if (contract == nullptr) {
            reasons.insert("a handler without a contract");
        }
        const auto facts   = contract == nullptr ? Facts{} : facts_of(program, *contract, reasons);
        const auto entries = contract == nullptr ? std::vector<std::string>{} : entries_of(program, *contract);
        if (contract != nullptr) {
            hidden.merge(hidden_parts(*contract));
        }
        const auto name   = [](const std::string& text) { return quoted(text); };
        const auto entry  = [](const auto& item) { return "[" + quoted(item.first) + "," + quoted(item.second) + "]"; };
        const auto handle = [](const auto& item) { return "[" + quoted(item.first) + "," + item.second + "]"; };
        std::cout << (first ? "\n" : ",\n") << "{\"handler\":" << quoted(id)
                  << ",\"trigger\":" << quoted(trigger.debug_string()) << ",\"order\":" << quoted(row_order(contract))
                  << ",\"pairs\":" << (over_pairs ? "true" : "false")
                  << ",\n \"unsupported\":" << json_list(reasons, name) << ",\n \"hidden\":" << json_list(hidden, name)
                  << ",\n \"body\":" << (reasons.empty() ? exported.body : "[]")
                  << ",\n \"where\":" << (reasons.empty() ? exported.where : "[]")
                  << ",\n \"clauses\":" << (reasons.empty() ? exported.clauses : "[]")
                  << ",\n \"keys\":" << (reasons.empty() ? exported.keys : "[]") << ",\n \"picks\":" << exported.picks
                  << ",\n \"bindings\":" << json_list(exported.bindings, name)
                  << ",\n \"gate\":" << (reasons.empty() ? exported.gate : "[]")
                  << ",\n \"reads\":" << json_list(facts.reads, name)
                  << ",\n \"writes\":" << json_list(facts.writes, entry)
                  << ",\n \"namedReads\":" << json_list(facts.named_reads, entry)
                  << ",\n \"namedWrites\":" << json_list(facts.named_writes, entry)
                  << ",\n \"entries\":" << json_list(entries, std::identity{})
                  << ",\n \"handles\":" << json_list(exported.handles, handle)
                  << ",\n \"carries\":" << json_list(carries, std::identity{})
                  << ",\n \"visible\":" << json_list(visible, name)
                  << ",\n \"constants\":" << json_list(exported.constants, name) << ",\n \"unit\":" << unit << "}";
        first = false;
    }
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << "Pass a build directory, a program and its module directories\n";
        return 1;
    }
    cactus_test::ProgramPipeline pipeline(argv[1]);
    const auto linked = pipeline.link(argv[2], std::vector<std::filesystem::path>(argv + 3, argv + argc));
    if (linked.has_errors() || !linked.program.has_value()) {
        std::cerr << linked.describe();
        return 1;
    }
    Functions functions;
    for (const auto& declaration : linked.ast->declarations) {
        if (const auto* function = std::get_if<FuncNode>(&declaration);
            function != nullptr && function->resolved_func_id.has_value()) {
            functions.emplace(make_canonical_id(*function->resolved_func_id), function);
        }
    }
    const KeepSlotPlan plan(*linked.program);
    const interp::ProgramIndex index(*linked.program);
    const auto visible = ordered_changes(*linked.program, *linked.ast);
    bool first         = true;
    std::cout << "[";
    each_rule(*linked.ast, [&](const auto& rule) { print_handlers(index, functions, plan, visible, rule, first); });
    std::cout << "]\n";
}
