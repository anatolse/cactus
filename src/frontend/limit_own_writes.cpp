#include "common/ast_expressions.hpp"
#include "frontend/semantic_analyzer.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace cactus {

namespace {

// The entity a field access goes through: the row's own entity, one pair binding, or any other.
struct RowPath {
    enum class Kind : std::uint8_t { Own, Binding, Other };
    Kind kind         = Kind::Other;
    std::size_t index = 0;

    friend bool operator==(const RowPath&, const RowPath&) = default;
};

struct FieldUse {
    SymbolId trait;
    std::string field;  // empty: the whole trait
    RowPath path;
    SourceLocation location;
};

using RowTraits = std::vector<std::pair<SymbolId, const ResolvedTrait*>>;

class RowAccesses {
public:
    RowAccesses(const RuleNode& rule, const PairScope& pair_scope, RowTraits row_traits)
        : pair_scope_(&pair_scope)
        , row_traits_(std::move(row_traits)) {
        for (const auto& entry : rule.filter.entries) {
            if (entry.alias.has_value() && entry.resolved_trait_id.has_value()) {
                unary_aliases_.emplace(*entry.alias, *entry.resolved_trait_id);
            }
        }
    }

    // The trait and path of the object a field is read or written through.
    [[nodiscard]] std::optional<std::pair<SymbolId, RowPath>> classify(const ExprNode& object) const {
        if (const auto* ident = std::get_if<IdentExpr>(&object.expr)) {
            return classify_alias(*ident);
        }
        const auto* access = std::get_if<TraitAccessExpr>(&object.expr);
        return access == nullptr ? std::nullopt : classify_access(*access);
    }

    [[nodiscard]] std::optional<std::pair<SymbolId, RowPath>> classify_access(const TraitAccessExpr& access) const {
        const auto trait = access.resolved_trait_id.has_value() ? access.resolved_trait_id : access.link_target;
        if (!trait.has_value()) {
            return std::nullopt;
        }
        return std::pair{*trait, access_path(access)};
    }

    // The row trait a bare field name belongs to, unless a local or an alias shadows it.
    [[nodiscard]] std::optional<SymbolId> bare_field_trait(const std::string& name,
                                                           const std::unordered_set<std::string>& locals) const {
        if (locals.contains(name) || unary_aliases_.contains(name)) {
            return std::nullopt;
        }
        for (const auto& [id, trait] : row_traits_) {
            if (std::ranges::contains(trait->fields, name, &ResolvedField::name)) {
                return id;
            }
        }
        return std::nullopt;
    }

    [[nodiscard]] std::optional<std::pair<SymbolId, RowPath>> classify_alias(const IdentExpr& ident) const {
        if (ident.resolved_entity_id.has_value()) {
            return std::nullopt;
        }
        if (const auto found = unary_aliases_.find(ident.name); found != unary_aliases_.end()) {
            return std::pair{found->second, RowPath{.kind = RowPath::Kind::Own}};
        }
        const auto alias = find_pair_alias(*pair_scope_, ident.name);
        if (!alias.has_value()) {
            return std::nullopt;
        }
        const auto& binding = pair_scope_->at(alias->first);
        const auto trait    = binding.trait_by_access_key.find(alias->second);
        if (trait == binding.trait_by_access_key.end()) {
            return std::nullopt;
        }
        return std::pair{trait->second, RowPath{.kind = RowPath::Kind::Binding, .index = binding.index}};
    }

private:
    [[nodiscard]] RowPath access_path(const TraitAccessExpr& access) const {
        if (access.resolved_entity_id.has_value() || !access.link_field.empty()) {
            return {};
        }
        if (access.carrier_self || access.short_form || std::holds_alternative<SelfExpr>(access.object->expr)) {
            return {.kind = RowPath::Kind::Own};
        }
        if (access.pair_binding_index.has_value()) {
            return {.kind = RowPath::Kind::Binding, .index = *access.pair_binding_index};
        }
        const auto* ident = std::get_if<IdentExpr>(&access.object->expr);
        const auto binding = ident == nullptr ? pair_scope_->end() : pair_scope_->find(ident->name);
        return binding == pair_scope_->end() ? RowPath{}
                                             : RowPath{.kind = RowPath::Kind::Binding, .index = binding->second.index};
    }

    const PairScope* pair_scope_;
    RowTraits row_traits_;
    std::unordered_map<std::string, SymbolId> unary_aliases_;
};

std::vector<FieldUse> clause_reads(const ExprNode& clause, const RowAccesses& accesses) {
    std::vector<FieldUse> reads;
    std::unordered_set<const ExprNode*> consumed;
    const std::unordered_set<std::string> no_locals;
    visit_expression(clause, [&](const ExprNode& node) {
        if (consumed.contains(&node)) {
            return;
        }
        if (const auto* member = std::get_if<MemberExpr>(&node.expr)) {
            if (const auto target = accesses.classify(*member->object); target.has_value()) {
                consumed.insert(member->object.get());
                reads.push_back(FieldUse{
                    .trait = target->first, .field = member->member, .path = target->second, .location = node.location});
            }
            return;
        }
        if (const auto* access = std::get_if<TraitAccessExpr>(&node.expr)) {
            if (const auto target = accesses.classify_access(*access); target.has_value()) {
                reads.push_back(
                    FieldUse{.trait = target->first, .field = "", .path = target->second, .location = node.location});
            }
            return;
        }
        const auto* ident = std::get_if<IdentExpr>(&node.expr);
        if (ident == nullptr || ident->resolved_const_id.has_value()) {
            return;
        }
        if (const auto trait = accesses.bare_field_trait(ident->name, no_locals); trait.has_value()) {
            reads.push_back(FieldUse{
                .trait = *trait, .field = ident->name, .path = {.kind = RowPath::Kind::Own}, .location = node.location});
        }
    });
    return reads;
}

std::unordered_set<std::string> handler_locals(const EventHandlerNode& handler) {
    std::unordered_set<std::string> locals;
    for_each_statement(handler.body, [&](const StmtNode& stmt) {
        if (const auto* let = std::get_if<LetStmt>(&stmt.stmt)) {
            locals.insert(let->name);
        } else if (const auto* loop = std::get_if<ForeachStmt>(&stmt.stmt)) {
            locals.insert(loop->var_name);
        }
    });
    return locals;
}

std::optional<FieldUse> field_write(const VarAssign& assign,
                                    const RowAccesses& accesses,
                                    const std::unordered_set<std::string>& locals) {
    if (const auto target = assign_trait_target(assign); target.has_value()) {
        const auto written = accesses.classify_access(*target->first);
        if (!written.has_value()) {
            return std::nullopt;
        }
        const auto field = target->second.empty() ? std::string{} : target->second.front();
        return FieldUse{.trait = written->first, .field = field, .path = written->second, .location = assign.location};
    }
    if (!assign.path.empty()) {
        if (locals.contains(assign.name)) {
            return std::nullopt;
        }
        const auto written = accesses.classify_alias(IdentExpr{.name = assign.name});
        if (!written.has_value()) {
            return std::nullopt;
        }
        return FieldUse{
            .trait = written->first, .field = assign.path.front(), .path = written->second, .location = assign.location};
    }
    const auto trait = accesses.bare_field_trait(assign.name, locals);
    if (!trait.has_value()) {
        return std::nullopt;
    }
    return FieldUse{
        .trait = *trait, .field = assign.name, .path = {.kind = RowPath::Kind::Own}, .location = assign.location};
}

std::vector<FieldUse> handler_writes(const RuleNode& rule, const RowAccesses& accesses) {
    std::vector<FieldUse> writes;
    for (const auto& handler : rule.handlers) {
        const auto locals = handler_locals(handler);
        for_each_statement(handler.body, [&](const StmtNode& stmt) {
            const auto* assign = std::get_if<VarAssign>(&stmt.stmt);
            if (assign == nullptr) {
                return;
            }
            if (auto write = field_write(*assign, accesses, locals); write.has_value()) {
                writes.push_back(std::move(*write));
            }
        });
    }
    return writes;
}

bool same_field(const FieldUse& read, const FieldUse& write) {
    return read.trait == write.trait && (read.field.empty() || write.field.empty() || read.field == write.field);
}

// A handler write that makes `read` see the pass's own writes, if there is one.
const FieldUse* visible_write(const FieldUse& read, const std::vector<FieldUse>& writes) {
    const bool anywhere = read.path.kind == RowPath::Kind::Other;
    const auto found    = std::ranges::find_if(writes, [&](const FieldUse& write) {
        return same_field(read, write) && (anywhere || write.path != read.path);
    });
    return found == writes.end() ? nullptr : &*found;
}

}  // namespace

void SemanticAnalyzer::reject_limited_filter_own_writes(const RuleNode& rule, const PairScope& pair_scope) {
    if (!rule.limit.has_value()) {
        return;
    }
    RowTraits row_traits;
    for (const auto& id : rule.filter.resolved_trait_ids) {
        if (const auto* trait = find_resolved_trait(id); trait != nullptr) {
            row_traits.emplace_back(id, trait);
        }
    }
    const RowAccesses accesses(rule, pair_scope, std::move(row_traits));
    const auto writes = handler_writes(rule, accesses);
    if (writes.empty()) {
        return;
    }
    const auto check = [&](const ExprNode& clause, const std::string& kind) {
        for (const auto& read : clause_reads(clause, accesses)) {
            const auto* write = visible_write(read, writes);
            if (write == nullptr) {
                continue;
            }
            auto message = kind;
            message += " in a rule with `limit:` reads '" + read.trait.local_name;
            message += read.field.empty() ? "" : "." + read.field;
            message += "', which its handler writes at line " + std::to_string(write->location.line);
            message += "; a limited pass may read a field it writes only through the row's own entity";
            errors_.error(read.location, message);
        }
    };
    if (rule.where_clause.has_value()) {
        for (const auto& predicate : rule.where_clause->predicates) {
            check(*predicate, "a `where:` predicate");
        }
    }
    if (rule.limit->count != nullptr) {
        check(*rule.limit->count, "the `limit:` count");
    }
    for (const auto& part : rule.limit->parts) {
        if (part.count != nullptr) {
            check(*part.count, "a `limit:` count");
        }
    }
}

}  // namespace cactus
