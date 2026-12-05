#pragma once

#include "common/error_reporter.hpp"
#include "frontend/ast.hpp"
#include "frontend/token.hpp"

#include <cstdint>
#include <functional>
#include <vector>

namespace cactus {

class Parser {
public:
    Parser(std::vector<Token> tokens, ErrorReporter& errors);

    ProgramNode parse_program();

private:
    // Token navigation
    [[nodiscard]] const Token& peek() const;
    [[nodiscard]] const Token& peek_next() const;
    Token advance();
    Token consume(TokenType type, const std::string& msg);
    [[nodiscard]] bool check(TokenType type) const;
    bool match(TokenType type);

    // Panic-mode error recovery.
    // When a parse step reports an error, synchronization skips forward until a
    // safe recovery boundary is reached so outer loops can continue making
    // progress instead of repeatedly re-reading the same unexpected token.
    void skip_newlines();
    void expect_newline();
    void expect_indent();
    void expect_dedent();
    void synchronize();
    [[nodiscard]] bool is_synchronization_point() const;

    // Helpers
    [[nodiscard]] std::string parse_field_name_or_keyword_error(const char* error_msg);

    // Top-level declarations
    Declaration parse_declaration();
    ModuleNode parse_module();
    UseNode parse_use();
    ConstBlockNode parse_const_block();
    StructNode parse_struct();
    EnumNode parse_enum();
    TraitNode parse_trait();
    [[nodiscard]] bool at_single_modifier() const;
    Declaration parse_single_trait(bool is_pub);
    RelationNode parse_relation(bool is_pub);
    void parse_relation_end(RelationNode& node, RelationEndNode& end, const char* label, bool& seen);
    RelationDerivationNode parse_relation_derivation(const std::string& relation);
    void parse_derived_form(const std::string& relation, RelationDerivationNode& derivation);
    EntityNode parse_entity(bool is_pub);
    TemplateNode parse_template(bool is_pub);
    RuleNode parse_rule();
    ExternRuleNode parse_extern_rule();

    struct CommonRuleClauses {
        FilterClause filter;
        FilterClause exclude;
        std::vector<SortKey> order_by;
        std::optional<std::string> group_ref;
        std::vector<std::string> after_rules;
        std::vector<std::string> before_rules;
    };
    // Parses the each:/without:/order by:/group:/after:/before: clauses shared by
    // `rule` and `extern rule` declarations, in that order. on_clause_parsed,
    // when set, is invoked with each of each:/without:/order by:'s start
    // location and name right after that clause is parsed (before its own
    // synchronize check) — never for the ordering clauses, which are compatible
    // with `pairs:`. parse_rule uses this to reject a clause combined with
    // `pairs:` at the
    // same point in the sequence the un-extracted code did, rather than
    // batching all such diagnostics after every clause has been parsed.
    CommonRuleClauses parse_common_rule_clauses(
        const std::function<void(const SourceLocation&, const char*)>& on_clause_parsed = nullptr);
    std::vector<std::string> parse_rule_order_block(const char* empty_block_message);
    [[nodiscard]] bool at_contextual_clause(const char* clause_name) const;
    [[nodiscard]] bool at_group_declaration() const;
    GroupNode parse_group(bool is_pub);
    [[nodiscard]] bool at_state_declaration() const;
    StateNode parse_state(bool is_pub);
    StateVariantNode parse_state_variant();
    ViewNode parse_view();
    EventNode parse_event(bool is_pub = false, bool is_external = false);
    PhaseNode parse_phase(bool is_pub = false);
    void parse_phase_expression_clause(std::optional<std::unique_ptr<ExprNode>>& clause, const std::string& name);
    FuncNode parse_func(bool is_pub);
    FuncNode parse_extern_func(bool is_pub);
    AssetDeclNode parse_asset_decl(bool is_pub);
    InputDeclNode parse_input_decl(bool is_pub);

    // Helpers
    std::string parse_dotted_name();
    LocatedName parse_located_name();

    // How a contextual `children:` block inside an archetype body is read:
    // declarations for templates/inline entities, overrides for template-backed
    // entities and spawn sites.
    enum class ChildBlockMode : std::uint8_t { Declarations, Overrides };

    struct ParsedArchetypeBody {
        std::vector<ArchetypeBodyEntry> entries;
        std::vector<ArchetypeTemplateUseEntry> template_uses;
        std::vector<ArchetypeTraitEntry> traits;
        std::vector<ChildArchetypeNode> children;
        std::vector<ChildOverrideNode> child_overrides;
    };

    struct ParsedOverrideBody {
        std::vector<ArchetypeTraitEntry> traits;
        std::vector<ChildOverrideNode> child_overrides;
    };

    // Sub-parsers
    FieldNode parse_field();
    std::optional<FieldRange> parse_field_range();
    std::optional<FieldClamp> parse_field_clamp();
    [[nodiscard]] bool at_dimension() const;
    DimensionNode parse_dimension();
    bool reject_dimension();
    FieldModifiers parse_field_modifiers();
    EventHandlerNode parse_event_handler();
    ExternHandlerNode parse_extern_handler();
    TypeRef parse_type_ref();
    FuncParam parse_param();
    std::vector<FuncParam> parse_param_list();
    std::vector<FieldNode> parse_template_parameters();
    TemplateArguments parse_template_arguments();
    [[nodiscard]] bool opens_override_block() const;
    void skip_template_list_spacing();
    [[nodiscard]] bool at_named_argument(std::size_t index) const;
    void parse_call_arguments(CallExpr& call);
    FieldAssignment parse_field_assignment();
    std::vector<FieldAssignment> parse_field_assignment_block();
    ArchetypeTemplateUseEntry parse_archetype_template_use_entry();
    ArchetypeTraitEntry parse_archetype_trait_entry();
    ParsedArchetypeBody parse_archetype_body_entries(ChildBlockMode child_mode);
    ParsedOverrideBody parse_archetype_override_block();
    [[nodiscard]] bool at_children_block() const;
    std::vector<ChildArchetypeNode> parse_children_declaration_block();
    ChildArchetypeNode parse_child_declaration();
    std::vector<ChildOverrideNode> parse_children_override_block();
    ChildOverrideNode parse_child_override();
    void parse_clause_list(const SourceLocation& location,
                           const std::string& empty_message,
                           const std::function<void()>& parse_entry,
                           bool allow_inline = true);
    bool parse_clause_list_entry(const std::function<void()>& parse_entry, bool block);
    void skip_list_line();
    void skip_invalid_list_continuation();
    FilterEntry parse_filter_entry(bool allow_alias);
    std::string parse_cell_source(const std::string& binding);
    FilterClause parse_selection_clause(bool allow_alias);
    std::vector<SortKey> parse_order_by_clause();
    PairClause parse_pairs_clause();
    PairBindingNode parse_pair_binding();
    void parse_cell_pair_binding(PairBindingNode& binding);
    void parse_block_without(PairBindingNode& binding, bool& saw_without);
    FilterClause parse_binding_exclusion();
    [[nodiscard]] bool at_pairs_clause() const;
    WhereClause parse_where_clause();
    [[nodiscard]] bool at_where_clause() const;
    WhenClause parse_when_clause();
    [[nodiscard]] bool at_when_clause() const;
    std::vector<std::unique_ptr<ExprNode>> parse_predicate_block(const SourceLocation& loc, const char* clause_name);
    LimitClause parse_limit_clause();
    [[nodiscard]] bool at_limit_clause() const;
    RepeatClause parse_repeat_clause();
    ReduceClause parse_reduce_clause();
    void parse_reduce_and_order_by(RuleNode& node);
    void parse_rule_late_clauses(RuleNode& node);
    std::optional<ReducerDecl> parse_reducer_decl();
    [[nodiscard]] bool at_keep_clause() const;
    KeepClause parse_keep_clause();
    KeepArgument parse_binding_key(const std::string& context);
    [[nodiscard]] bool at_order_by_clause() const;
    std::vector<LocatedName> parse_name_block(TokenType keyword, const char* clause_name);
    std::vector<HandlerReferenceNode> parse_handler_order_block();
    std::vector<HandlerCommandNode> parse_command_block();
    std::string parse_lifecycle_event_name();  // handles spawn/destroy/load/unload as names
    ViewElement parse_view_element();

    // Statements
    AddTraitStmt parse_add_trait_stmt();
    RemoveTraitStmt parse_remove_trait_stmt();
    [[nodiscard]] bool at_relation_row_command() const;
    AddRelationStmt parse_add_relation_stmt();
    RemoveRelationStmt parse_remove_relation_stmt();
    void parse_relation_row(const std::string& relation,
                            std::unique_ptr<ExprNode>& from,
                            std::unique_ptr<ExprNode>& to);
    ProjectTraitStmt parse_project_trait_stmt();
    SetTraitStmt parse_set_trait_stmt();
    [[nodiscard]] bool at_indented_block() const;
    ForeachStmt parse_foreach_stmt();
    MatchStmt parse_match_stmt();
    std::unique_ptr<ExprNode> parse_match_pattern();
    // A `match` expression ends with its arm block, which already consumed the line break.
    void expect_statement_end(const ExprNode& last_expr);
    LetStmt parse_let_stmt();
    EmitStmt parse_emit_stmt();
    ReturnStmt parse_return_stmt();
    IfStmt parse_if_stmt();
    SpawnStmt parse_spawn_stmt();
    DestroyStmt parse_destroy_stmt();
    LoadStmt parse_load_stmt();
    // Assignment target: IDENTIFIER (DOT IDENTIFIER)* (= | += | -=) expression,
    // backtracking to expression-statement parsing when the identifier (with
    // or without a dotted chain) isn't followed by an assignment operator.
    std::unique_ptr<StmtNode> parse_assign_or_expr_stmt();
    std::unique_ptr<StmtNode> parse_statement();
    std::vector<std::unique_ptr<StmtNode>> parse_block();

    // Expressions (precedence climbing)
    std::unique_ptr<ExprNode> parse_expression();
    std::unique_ptr<ExprNode> parse_or_expr();
    std::unique_ptr<ExprNode> parse_and_expr();
    std::unique_ptr<ExprNode> parse_equality_expr();
    std::unique_ptr<ExprNode> parse_comparison_expr();
    std::unique_ptr<ExprNode> parse_additive_expr();
    std::unique_ptr<ExprNode> parse_multiplicative_expr();
    std::unique_ptr<ExprNode> parse_unary_expr();
    std::string parse_named_arg_name();
    std::string parse_member_name();
    std::vector<QueryFilterPredicate> parse_query_filters();
    std::unique_ptr<ExprNode> parse_query_call(std::unique_ptr<ExprNode> callee, const SourceLocation& location);
    std::unique_ptr<ExprNode> parse_postfix_expr();
    [[nodiscard]] std::size_t matching_bracket_end(std::size_t index) const;
    [[nodiscard]] bool at_query_filter_call() const;
    std::unique_ptr<ExprNode> parse_trait_access(std::unique_ptr<ExprNode> object);
    [[nodiscard]] bool at_bracketed_name() const;
    std::string parse_assignment_root();
    void parse_cell_keys(TraitAccessExpr& access);
    [[nodiscard]] bool at_assignment_operator() const;
    std::unique_ptr<StmtNode> parse_assignment(VarAssign assign);
    std::unique_ptr<ExprNode> parse_primary_expr();
    std::unique_ptr<ExprNode> parse_spawn_expr();
    MatchExpr parse_match_expr();
    IfExpr parse_if_expr();

    std::vector<Token> tokens_;
    size_t current_ = 0;
    ErrorReporter& errors_;
};

}  // namespace cactus
