#include "backends/interp/fragment_check.hpp"

#include "backends/interp/natives.hpp"
#include "common/ast_expressions.hpp"

#include <set>
#include <string_view>

namespace cactus::interp {

namespace {

constexpr std::array kBuiltinCalls{std::string_view{"vec2"},
                                   std::string_view{"vec3"},
                                   std::string_view{"quat"},
                                   std::string_view{"color"},
                                   std::string_view{"exists"},
                                   std::string_view{"range"}};

class FragmentCheck {
public:
    FragmentCheck(const ProgramIndex& index, ErrorReporter& errors)
        : index_(&index)
        , errors_(&errors) {}

    void run() {
        if (!index_->find_named(SymbolKind::Event, "std.core.load").has_value()) {
            reject(module_location(), "a program without the std.core phases");
        }
        std::set<const RuleNode*> rules;
        for (const auto& handler : index_->handlers()) {
            if (rules.insert(handler.rule).second) {
                rule(*handler.rule);
            }
            this->handler(handler);
        }
        for (const auto* handler : index_->reachable_graph_handlers()) {
            if (handler->implementation == HandlerImplementationKind::External) {
                reject(handler->location, "an `extern rule`");
            }
        }
        for (const auto& entity : index_->entities()) {
            this->entity(*entity.node);
        }
    }

    // The native host answers these with file operations the interpreter does not model.
    [[nodiscard]] static bool served_by_host(const SymbolId& event) {
        return event.module.name == "std.persistence";
    }

    [[nodiscard]] SourceLocation module_location() const {
        const auto* ast = index_->program().ast;
        if (ast == nullptr) {
            return {};
        }
        for (const auto& declaration : ast->declarations) {
            if (const auto* module = std::get_if<ModuleNode>(&declaration)) {
                return module->location;
            }
        }
        return {};
    }

    [[nodiscard]] bool rejected() const {
        return rejected_;
    }

private:
    void reject(const SourceLocation& location, const std::string& construct) {
        errors_->error(location, construct + " is not supported by the reference interpreter");
        rejected_ = true;
    }

    template <typename Clause>
    void reject_clause(const std::optional<Clause>& clause, const std::string& construct) {
        if (clause.has_value()) {
            reject(clause->location, construct);
        }
    }

    void rule(const RuleNode& rule) {
        reject_clause(rule.rows, "a rule over relation rows");
        reject_clause(rule.cells, "a rule over trait cells");
        reject_clause(rule.keep, "`keep`");
        for (const auto* clause : {&rule.filter, &rule.exclude}) {
            filter_traits(*clause);
        }
        if (rule.pairs.has_value()) {
            pair_bindings(*rule.pairs);
        }
        const auto predicates = [this](const auto& clause) {
            if (clause.has_value()) {
                std::ranges::for_each(clause->predicates, [this](const auto& predicate) { expression(*predicate); });
            }
        };
        predicates(rule.where_clause);
        predicates(rule.when_clause);
        for (const auto& key : rule.order_by) {
            expression(*key.expression);
        }
        if (rule.limit.has_value()) {
            limit(*rule.limit);
        }
        if (rule.reduce.has_value()) {
            reduce(*rule.reduce);
        }
    }

    void filter_traits(const FilterClause& clause) {
        for (const auto& entry : clause.entries) {
            trait_use(entry.resolved_trait_id, entry.location);
        }
    }

    void pair_bindings(const PairClause& pairs) {
        for (const auto& binding : pairs.bindings) {
            if (binding.is_row()) {
                reject(binding.location, "a rule over relation rows");
            } else if (binding.cell) {
                reject(binding.location, "a rule over trait cells");
            }
            for (const auto& entry : binding.traits) {
                trait_use(entry.resolved_trait_id, entry.location);
            }
            filter_traits(binding.exclude);
        }
    }

    void limit(const LimitClause& limit) {
        if (limit.count != nullptr) {
            expression(*limit.count);
        }
        for (const auto& part : limit.parts) {
            if (part.from_endpoint.has_value()) {
                reject(part.location, "a relation endpoint limit");
            }
            if (part.count != nullptr) {
                expression(*part.count);
            }
        }
    }

    void reduce(const ReduceClause& reduce) {
        for (const auto& reducer : reduce.reducers) {
            if (reducer.kind == ReducerKind::FirstHit) {
                reject(reducer.location, "`first_hit`");
            }
            for (const auto* part : {reducer.input.get(), reducer.default_value.get(), reducer.key.get()}) {
                if (part != nullptr) {
                    expression(*part);
                }
            }
        }
    }

    void handler(const HandlerEntry& handler) {
        if (handler.body == nullptr) {
            reject(handler.graph->location, "a handler without a body");
            return;
        }
        if (handler.body->trigger_form == HandlerTriggerForm::Lost) {
            reject(handler.body->trigger_location, "`on lost`");
        }
        if (handler.trigger().is_lifecycle() && handler.body->alias.has_value()) {
            reject(handler.body->trigger_location, "a lifecycle trigger binding (`as`)");
        }
        if (handler.trigger().kind == HandlerTriggerKind::Event && served_by_host(handler.trigger().symbol)) {
            reject(handler.body->trigger_location, "a std.persistence event");
        }
        if (handler.trigger().kind == HandlerTriggerKind::RenderStage) {
            reject(handler.body->trigger_location, "a drawing rule");
        }
        statements(handler.body->body);
    }

    void trait_use(const std::optional<SymbolId>& symbol, const SourceLocation& location) {
        if (!symbol.has_value()) {
            return;
        }
        const auto* trait = index_->trait(*symbol);
        if (trait == nullptr) {
            return;
        }
        if (trait->resolved->state.has_value()) {
            reject(location, "a state");
        } else if (trait->resolved->is_dimensioned()) {
            reject(location, "a dimensioned trait");
        } else if (trait->resolved->lost_link.has_value()) {
            reject(location, "a required link");
        } else if (trait->resolved->kept_by.has_value()) {
            reject(location, "a kept trait");
        } else if (std::ranges::any_of(trait->resolved->fields, [](const ResolvedField& field) {
                       return field.range.has_value();
                   })) {
            reject(location, "a ranged field");
        } else if (std::ranges::any_of(trait->resolved->fields, [](const ResolvedField& field) {
                       return field.type.is_asset_handle() ||
                              (field.type.element != nullptr && field.type.element->is_asset_handle());
                   })) {
            reject(location, "an asset handle");
        }
    }

    void entity(const EntityNode& entity) {
        archetype_traits(entity.traits);
        children(entity.children);
        initializers(entity.initializers);
    }

    void children(const std::vector<ChildArchetypeNode>& nodes) {
        for (const auto& node : nodes) {
            archetype_traits(node.traits);
            children(node.children);
        }
    }

    void child_overrides(const std::vector<ChildOverrideNode>& nodes) {
        for (const auto& node : nodes) {
            archetype_traits(node.traits);
            child_overrides(node.children);
        }
    }

    void initializers(const std::vector<InitializerSlot>& slots) {
        for (const auto& slot : slots) {
            if (slot.value != nullptr) {
                expression(*slot.value);
            }
        }
    }

    void archetype_traits(const std::vector<ArchetypeTraitEntry>& traits) {
        for (const auto& trait : traits) {
            trait_use(trait.resolved_trait_id, trait.location);
            for (const auto& assignment : trait.assignments) {
                expression(*assignment.value);
            }
        }
    }

    void single_carrier(const std::optional<SymbolId>& symbol, const SourceLocation& location) {
        const auto* trait = symbol.has_value() ? index_->trait(*symbol) : nullptr;
        if (trait != nullptr && trait->resolved->is_single) {
            reject(location, "a spawn or `add` of a single trait");
        }
    }

    void single_carriers(const std::vector<ArchetypeTraitEntry>& traits, const std::vector<ChildArchetypeNode>& nodes) {
        for (const auto& trait : traits) {
            single_carrier(trait.resolved_trait_id, trait.location);
        }
        for (const auto& node : nodes) {
            single_carriers(node.traits, node.children);
        }
    }

    template <typename Spawn>
    void spawn(const Spawn& spawn) {
        initializers(spawn.arguments.bindings);
        archetype_traits(spawn.overrides);
        child_overrides(spawn.child_overrides);
        single_carriers(spawn.overrides, {});
        const auto* node =
            spawn.resolved_template_id.has_value() ? index_->template_node(*spawn.resolved_template_id) : nullptr;
        if (node == nullptr) {
            reject(spawn.location, "a spawn of an unresolved template");
            return;
        }
        if (!checked_templates_.insert(node).second) {
            return;
        }
        archetype_traits(node->traits);
        children(node->children);
        single_carriers(node->traits, node->children);
    }

    void statements(const std::vector<std::unique_ptr<StmtNode>>& body) {
        for_each_nested_statement(body, [this](const StmtNode& statement) { this->statement(statement); });
        for_each_statement_expression(body, [this](const ExprNode& expr) { expression(expr); });
    }

    void statement(const StmtNode& statement) {
        std::visit(
            [&]<typename Node>(const Node& node) {
                if constexpr (std::is_same_v<Node, MatchStmt>) {
                    reject(node.location, "a `match` statement");
                } else if constexpr (std::is_same_v<Node, EmitStmt>) {
                    if (node.resolved_event_id.has_value() && served_by_host(*node.resolved_event_id)) {
                        reject(node.location, "a std.persistence event");
                    }
                } else if constexpr (std::is_same_v<Node, LoadStmt>) {
                    reject(node.location, "a scene `load`");
                } else if constexpr (std::is_same_v<Node, ProjectTraitStmt>) {
                    reject(node.location, "a projected trait (`project`)");
                } else if constexpr (std::is_same_v<Node, AddRelationStmt> || std::is_same_v<Node, RemoveRelationStmt>) {
                    reject(node.location, "a relation");
                } else if constexpr (std::is_same_v<Node, VarAssign>) {
                    accumulation(node);
                } else if constexpr (std::is_same_v<Node, SpawnStmt>) {
                    spawn(node);
                } else if constexpr (std::is_same_v<Node, AddTraitStmt>) {
                    trait_use(node.resolved_trait_id, node.location);
                    single_carrier(node.resolved_trait_id, node.location);
                } else if constexpr (std::is_same_v<Node, RemoveTraitStmt> || std::is_same_v<Node, SetTraitStmt>) {
                    trait_use(node.resolved_trait_id, node.location);
                }
            },
            statement.stmt);
    }

    void accumulation(const VarAssign& assign) {
        if (!assign.accumulation.has_value()) {
            return;
        }
        const auto* trait = index_->trait(assign.accumulation->trait);
        const auto* field = trait == nullptr ? nullptr : find_field(trait->resolved->fields, assign.accumulation->field);
        if (field != nullptr && field->clamp.has_value()) {
            reject(assign.location, "an accumulation into a clamped field");
        }
    }

    void expression(const ExprNode& root) {
        visit_expression(root, [this](const ExprNode& expr) { node(expr); });
    }

    void node(const ExprNode& expr) {
        std::visit(
            [&]<typename Node>(const Node& node) {
                if constexpr (std::is_same_v<Node, QueryCallExpr>) {
                    reject(node.location, "a world query");
                } else if constexpr (std::is_same_v<Node, MatchExpr>) {
                    reject(node.location, "a `match` expression");
                } else if constexpr (std::is_same_v<Node, RelationTestExpr>) {
                    reject(node.location, "a relation");
                } else if constexpr (std::is_same_v<Node, SpawnExpr>) {
                    spawn(node);
                } else if constexpr (std::is_same_v<Node, TraitAccessExpr>) {
                    trait_access(node);
                } else if constexpr (std::is_same_v<Node, CallExpr>) {
                    call(node);
                }
            },
            expr.expr);
    }

    void trait_access(const TraitAccessExpr& access) {
        const bool named_or_binding = access.resolved_entity_id.has_value() || access.pair_binding_index.has_value();
        if (access.cell || !named_or_binding || access.link_target.has_value()) {
            reject(access.location, "a trait access through a link, an entity_id or a cell");
        }
        trait_use(access.resolved_trait_id, access.location);
    }

    void call(const CallExpr& call) {
        if (index_->is_text_format(call)) {
            const auto handle = std::ranges::find_if(call.args, [this](const auto& arg) { return handle_valued(*arg); });
            if (handle != call.args.end()) {
                reject((*handle)->location, "`text.format` of an entity handle");
            }
            return;
        }
        if (call.resolved_struct_id.has_value()) {
            return;
        }
        if (call.resolved_callee_id.has_value()) {
            function(*call.resolved_callee_id, call.location);
            return;
        }
        if (find_built_in_input(call) != nullptr) {
            return;
        }
        const auto* name = std::get_if<IdentExpr>(&call.callee->expr);
        if (name == nullptr || !std::ranges::contains(kBuiltinCalls, std::string_view{name->name})) {
            reject(call.location, "a call of `" + expression_spelling(*call.callee, "?") + "`");
        }
    }

    [[nodiscard]] bool handle_valued(const ExprNode& arg) const {
        const auto* ident = std::get_if<IdentExpr>(&arg.expr);
        if (std::holds_alternative<SelfExpr>(arg.expr) || (ident != nullptr && ident->resolved_entity_id.has_value())) {
            return true;
        }
        if (!arg.field_read.has_value() || !arg.field_read->field.has_value()) {
            return false;
        }
        const auto* trait = index_->trait(arg.field_read->trait);
        const auto* field = trait == nullptr ? nullptr : find_field(trait->resolved->fields, *arg.field_read->field);
        return field != nullptr && (field->type.kind == TypeKind::EntityId || field->type.is_asset_handle());
    }

    void function(const SymbolId& symbol, const SourceLocation& location) {
        const auto* func = index_->func(symbol);
        if (func != nullptr && func->is_extern) {
            if (find_native(symbol) == nullptr) {
                reject(location, "`extern func " + make_canonical_id(symbol) + "`");
            }
            return;
        }
        const auto* node = index_->func_node(symbol);
        if (node == nullptr) {
            reject(location, "a call of an unresolved function");
            return;
        }
        if (checked_funcs_.insert(node).second) {
            statements(node->body);
        }
    }

    const ProgramIndex* index_;
    ErrorReporter* errors_;
    bool rejected_ = false;
    std::set<const FuncNode*> checked_funcs_;
    std::set<const TemplateNode*> checked_templates_;
};

}  // namespace

bool check_fragment(const ProgramIndex& index, ErrorReporter& errors) {
    FragmentCheck check(index, errors);
    check.run();
    return !check.rejected();
}

}  // namespace cactus::interp
