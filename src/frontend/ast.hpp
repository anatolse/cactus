#pragma once

#include "common/source_location.hpp"
#include "common/types.hpp"

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace cactus {

// Forward declarations
struct ExprNode;
struct StmtNode;
struct ArchetypeTraitEntry;

using ExprPath = std::vector<std::uint8_t>;
[[nodiscard]] const ExprNode* resolve_expr_path(const ExprNode& root, const ExprPath& path);


// ── Type Reference (unresolved, from parser) ────────────────────────────────

struct TypeRef {
    std::string name;                               // e.g. "int", "vec3", "list", "Item"
    std::optional<std::unique_ptr<TypeRef>> param;  // for list[T]
    SourceLocation location;
};

// ── Field Modifiers ─────────────────────────────────────────────────────────

struct FieldModifiers {
    bool is_let     = false;
    bool is_var     = false;
    bool is_persist = false;
    bool is_pub     = false;
};

// ── Field Declaration ───────────────────────────────────────────────────────

// `in range(lo, hi)` after a field type: the half-open interval a `let int` value lies in.
struct FieldRange {
    std::unique_ptr<ExprNode> lo;
    std::unique_ptr<ExprNode> hi;
    SourceLocation location;
};

// `clamped(min = a, max = b)` after a `var` field type; a missing side is null.
struct FieldClamp {
    std::unique_ptr<ExprNode> min;
    std::unique_ptr<ExprNode> max;
    SourceLocation location;
};

struct FieldNode {
    FieldModifiers modifiers;
    std::string name;
    TypeRef type;
    std::optional<std::unique_ptr<ExprNode>> default_value;
    SourceLocation location;
    std::optional<FieldRange> range;
    std::optional<FieldClamp> clamp;
};

// ── Function Parameter ──────────────────────────────────────────────────────

struct FuncParam {
    std::string name;
    TypeRef type;
    SourceLocation location;
};

struct FieldAssignment {
    std::string name;
    std::unique_ptr<ExprNode> value;
    SourceLocation location;
};

struct ArchetypeTraitEntry {
    std::string trait_name;
    std::optional<SymbolId> resolved_trait_id;  // set by semantic analysis; source spelling is preserved
    std::vector<FieldAssignment> assignments;
    SourceLocation location;
};

struct InitializerSlot {
    std::size_t index = 0;
    TypeInfo type;
    std::shared_ptr<ExprNode> value;
    bool is_default = false;
};

struct TemplateArguments {
    bool has_parentheses = false;
    std::vector<FieldAssignment> values;
    // Set by semantic analysis. Mutable because argument types are only known
    // during expression inference, which walks the tree by const reference and
    // is the only pass that reaches spawn applications nested inside larger
    // expressions. Several passes infer the same expression, so `bound` keeps
    // binding — and its diagnostics — to the first one.
    mutable std::vector<InitializerSlot> bindings;
    mutable bool bound = false;
};

struct ArchetypeTemplateUseEntry {
    std::string template_name;
    std::optional<SymbolId> resolved_template_id;  // set by semantic analysis; source spelling is preserved
    SourceLocation location;
    TemplateArguments arguments;
};

struct ArchetypeBodyEntry {
    enum class Kind { Trait, TemplateUse };

    Kind kind         = Kind::Trait;
    std::size_t index = 0;  // Index into EntityNode/TemplateNode traits or template_uses.
    SourceLocation location;
};

// ── Hierarchical child archetypes (dsl-hierarchical-entity-templates) ───────

// Override entry inside a `children:` block of a template-backed entity, a
// spawn site, or a `from`-template child. Role names address existing child
// roles of the referenced template; overrides merge field-by-field.
struct ChildOverrideNode {
    std::string role;
    std::vector<ArchetypeTraitEntry> traits;  // trait field overrides for this child
    std::vector<ChildOverrideNode> children;  // nested overrides for this child's children
    SourceLocation location;
};

// Child declaration inside a `children:` block of an entity/template archetype
// body. Role names are sibling-scoped; they do not introduce global entity
// declarations or author-visible entity_id constants.
struct ChildArchetypeNode {
    std::string role;
    std::optional<std::string> template_ref;           // set when "entity Role from TemplateName:"
    std::optional<SymbolId> resolved_template_ref_id;  // set by semantic analysis; source spelling is preserved
    std::vector<ArchetypeBodyEntry> body_entries;
    std::vector<ArchetypeTemplateUseEntry> template_uses;
    std::vector<ArchetypeTraitEntry> traits;
    std::vector<ChildArchetypeNode> children;        // declared children (no template_ref)
    std::vector<ChildOverrideNode> child_overrides;  // overrides (template_ref set)
    SourceLocation location;
    TemplateArguments arguments;
};

struct SpawnExpr {
    std::string template_name;
    std::optional<SymbolId> resolved_template_id;  // set by semantic analysis; source spelling is preserved
    std::vector<ArchetypeTraitEntry> overrides;
    std::vector<ChildOverrideNode> child_overrides;
    SourceLocation location;
    TemplateArguments arguments;
};

struct QueryFilterPredicate {
    std::string trait_name;
    std::optional<SymbolId> resolved_trait_id;  // set by semantic analysis; source spelling is preserved
    bool negated = false;
    SourceLocation location;
};

struct QueryCallExpr {
    std::unique_ptr<ExprNode> callee;
    std::optional<SymbolId> resolved_callee_id;  // set by semantic analysis for module-scope query calls
    std::vector<QueryFilterPredicate> filters;
    std::vector<FieldAssignment> named_args;
    SourceLocation location;
};

// ── Expression Nodes ────────────────────────────────────────────────────────

struct LiteralExpr {
    enum class Kind { Int, Float, String, HexColor, Bool, Duration };
    Kind kind;
    std::string value;
    SourceLocation location;
};

// A named entity's trait reached by name (`Game[Match]`, `hud.Hud[ui.Label]`).
struct NamedTraitRef {
    SymbolId entity;
    SymbolId trait;

    friend bool operator==(const NamedTraitRef&, const NamedTraitRef&) = default;
};

struct IdentExpr {
    std::string name;
    SourceLocation location;
    std::optional<std::size_t> template_slot;
    TypeInfo template_type;
    std::optional<SymbolId> resolved_entity_id;  // set by semantic analysis when the name is a declared entity
    std::optional<SymbolId> resolved_const_id;   // set by semantic analysis when the name is a module constant
    std::optional<SymbolId> resolved_input_id;   // set by semantic analysis when the name is an input action
};

struct SelfExpr {
    SourceLocation location;
};

// What semantic analysis proved about an arithmetic operator's operands. Backends lower
// `Unchecked` like `Int` but must let the target language pick the operation by type.
// IntFloat: an int left operand with a non-int right one; FloatInt: the reverse.
enum class ArithmeticOperands : std::uint8_t { Unchecked, Int, Other, IntFloat, FloatInt };

struct BinaryExpr {
    std::string op;  // "+", "-", "*", "/", "%", "==", "!=", "<", ">", "<=", ">=", "and", "or"
    std::unique_ptr<ExprNode> left;
    std::unique_ptr<ExprNode> right;
    SourceLocation location;
    mutable ArithmeticOperands operands = ArithmeticOperands::Unchecked;  // set by semantic analysis
};

struct UnaryExpr {
    std::string op;  // "not", "-"
    std::unique_ptr<ExprNode> operand;
    SourceLocation location;
    mutable ArithmeticOperands operands = ArithmeticOperands::Unchecked;  // set by semantic analysis
};

struct CallExpr {
    std::unique_ptr<ExprNode> callee;
    std::optional<SymbolId> resolved_callee_id;  // set by semantic analysis for module-scope func calls
    std::optional<SymbolId> resolved_struct_id;  // set by semantic analysis when the call constructs a struct
    std::vector<std::unique_ptr<ExprNode>> args;
    // Parallel to `args` when any argument is named (`name = expr`); empty entries are positional.
    std::vector<std::string> arg_names;
    SourceLocation location;

    [[nodiscard]] bool has_named_args() const {
        return std::ranges::any_of(arg_names, [](const std::string& name) { return !name.empty(); });
    }
};

// Resolved enum-member identity for member chains like `inp.Key.A` whose head
// names an enum type. Set by semantic analysis; source spelling is preserved.
struct ResolvedEnumMember {
    SymbolId enum_id;         // e.g. Enum std.input / "Key"
    std::string member;       // "A" — validated against the enum's declared members
    std::int32_t index = -1;  // member ordinal within the enum declaration
};

struct MemberExpr {
    std::unique_ptr<ExprNode> object;
    std::string member;
    std::optional<ResolvedEnumMember> resolved_enum_member;  // set by semantic analysis
    SourceLocation location;
    // Set by semantic analysis: this chain is a module-qualified entity name
    // (`hud.Crosshair`) used as a value.
    std::optional<SymbolId> resolved_entity_id;
    // Set by semantic analysis on a module-qualified constant (`math.PI`).
    std::optional<SymbolId> resolved_const_id;
    // Set by semantic analysis on `<phase>.dt` read outside that phase's handlers.
    std::optional<SymbolId> resolved_phase_dt;
    // Set by semantic analysis on a module-qualified asset (`world.Stone`) and its handle type.
    std::optional<SymbolId> resolved_asset_id;
    std::optional<TypeKind> resolved_asset_type;
    // Set by semantic analysis on a module-qualified input action (`controls.Jump`) and its type.
    std::optional<SymbolId> resolved_input_id;
    std::optional<TypeKind> resolved_input_type;
};

// `object[Trait]`: a trait reached through a named entity or a pair binding.
struct TraitAccessExpr {
    std::unique_ptr<ExprNode> object;
    std::string trait_name;  // source spelling, e.g. "tv.WorldTransform"
    SourceLocation location;
    // Set by semantic analysis; at most one of the two base kinds is set.
    std::optional<SymbolId> resolved_trait_id;
    std::optional<SymbolId> resolved_entity_id;
    std::optional<std::size_t> pair_binding_index;
    // Set by semantic analysis on a read through a required link (`order.target[Unit]`):
    // the target trait, and the link's holder trait and field. A read through a relation
    // end (`r.from[Tile]`) sets the end's trait and its spelling, with no holder.
    mutable std::optional<SymbolId> link_target;
    mutable std::optional<SymbolId> link_holder;
    mutable std::string link_field;
    // `e[T][k...]`, or the short form `T[k...]` of a single trait: one cell of a dimensioned trait.
    bool cell = false;
    std::vector<std::unique_ptr<ExprNode>> cell_keys;
    // Set by semantic analysis on the short form, whose object names the trait.
    bool short_form = false;
    // Set by semantic analysis on `self[T]` in a unary rule whose `each:` requires the dimensioned trait T.
    bool carrier_self = false;

    [[nodiscard]] std::optional<NamedTraitRef> named_ref() const {
        if (!resolved_entity_id.has_value() || !resolved_trait_id.has_value()) {
            return std::nullopt;
        }
        return NamedTraitRef{.entity = *resolved_entity_id, .trait = *resolved_trait_id};
    }
};

struct MatchArm {
    std::unique_ptr<ExprNode> pattern;
    std::unique_ptr<ExprNode> body;
    SourceLocation location;
    // Set by semantic analysis on a state match arm: the variant's declaration index.
    mutable std::optional<std::size_t> state_variant;
};

struct MatchExpr {
    std::unique_ptr<ExprNode> subject;
    std::vector<MatchArm> arms;
    SourceLocation location;
    mutable bool on_state_slot = false;  // set by semantic analysis
};

struct IfExpr {
    std::unique_ptr<ExprNode> condition;
    std::unique_ptr<ExprNode> then_expr;
    std::unique_ptr<ExprNode> else_expr;
    SourceLocation location;
};

struct ListExpr {
    std::vector<std::unique_ptr<ExprNode>> elements;
    SourceLocation location;
};

// `R(x, y)` in `where:` or `when:`, resolved by semantic analysis from a call
// whose callee names a relation. A null argument is the `_` wildcard.
struct RelationTestExpr {
    std::string relation_name;
    SymbolId relation;
    std::unique_ptr<ExprNode> from;
    std::unique_ptr<ExprNode> to;
    SourceLocation location;
};

// A trait field an expression or statement accesses; no field means the whole trait.
struct TraitFieldRef {
    SymbolId trait;
    std::optional<std::string> field;

    friend bool operator==(const TraitFieldRef&, const TraitFieldRef&) = default;
};

struct ExprNode {
    using Variant = std::variant<LiteralExpr,
                                 IdentExpr,
                                 SelfExpr,
                                 BinaryExpr,
                                 UnaryExpr,
                                 CallExpr,
                                 MemberExpr,
                                 MatchExpr,
                                 IfExpr,
                                 ListExpr,
                                 SpawnExpr,
                                 QueryCallExpr,
                                 TraitAccessExpr,
                                 RelationTestExpr>;
    Variant expr;
    SourceLocation location;
    mutable std::optional<TraitFieldRef> field_read;  // set by semantic analysis: this node reads one trait field

    ExprNode() = default;
    explicit ExprNode(Variant v, SourceLocation loc)
        : expr(std::move(v))
        , location(std::move(loc)) {}
};

[[nodiscard]] inline bool is_wildcard_pattern(const ExprNode& pattern) {
    const auto* ident = std::get_if<IdentExpr>(&pattern.expr);
    return ident != nullptr && ident->name == "_";
}

// `a.b.C` for an identifier or member chain; empty for anything else.
[[nodiscard]] inline std::string dotted_name_of(const ExprNode& expr) {
    std::vector<const std::string*> members;
    const ExprNode* cursor = &expr;
    while (const auto* member = std::get_if<MemberExpr>(&cursor->expr)) {
        members.push_back(&member->member);
        cursor = member->object.get();
    }
    const auto* ident = std::get_if<IdentExpr>(&cursor->expr);
    if (ident == nullptr) {
        return {};
    }
    std::string name = ident->name;
    for (auto it = members.rbegin(); it != members.rend(); ++it) {
        name += '.';
        name += **it;
    }
    return name;
}

// ── Statement Nodes ─────────────────────────────────────────────────────────

// A `+=`/`-=` whose handler accumulates into one trait field.
struct AccumulationTarget {
    SymbolId trait;
    std::string field;
    bool own_row  = false;  // targets the row being handled once: its own entity or a writable pair binding
    bool buffered = false;  // set by the backend when the deltas of several writes can meet
};

struct VarAssign {
    std::string name;
    std::string op;  // "=", "+=", "-=", "*=", "/="
    // Extra dotted segments after `name` (e.g. ["x"] for `pose.x = ...`).
    // Empty for bare-identifier assignment. For a bracketed target these are
    // the fields after the bracket.
    std::vector<std::string> path;
    std::unique_ptr<ExprNode> value;
    SourceLocation location;
    // Set for a bracketed target (`Game[Match].score`, `body[Collider].mask`):
    // the whole target as a member chain over a TraitAccessExpr. `name` is its
    // root identifier.
    std::unique_ptr<ExprNode> target;
    mutable ArithmeticOperands operands = ArithmeticOperands::Unchecked;  // set by semantic analysis
    // Set by semantic analysis when the handler's write kind for the target stays Accum.
    mutable std::optional<AccumulationTarget> accumulation;
    mutable std::optional<TraitFieldRef> field_write;  // set by semantic analysis: a write of one field, not Accum
};

// `vec2(...)`, `vec3(...)`, `color(...)`, or `quat(...)`.
[[nodiscard]] inline bool is_builtin_value_constructor(const CallExpr& call) {
    const auto* ident = std::get_if<IdentExpr>(&call.callee->expr);
    return ident != nullptr &&
           (ident->name == "vec2" || ident->name == "vec3" || ident->name == "color" || ident->name == "quat");
}

// For a trait field path such as `Game[Match].pos.x`: the trait access and
// the field path after it (["pos", "x"]). Pass a MemberExpr to start below an
// outer member already taken as the first field.
template <typename Node>
    requires std::same_as<std::remove_const_t<Node>, ExprNode>
auto trait_field_path(Node& expr, std::vector<std::string> fields = {}) {
    using Access = std::conditional_t<std::is_const_v<Node>, const TraitAccessExpr, TraitAccessExpr>;
    std::optional<std::pair<Access*, std::vector<std::string>>> result;
    Node* cursor = &expr;
    std::vector<std::string> inner;
    while (auto* member = std::get_if<MemberExpr>(&cursor->expr)) {
        inner.push_back(member->member);
        cursor = member->object.get();
    }
    if (auto* access = std::get_if<TraitAccessExpr>(&cursor->expr)) {
        fields.insert(fields.begin(), inner.rbegin(), inner.rend());
        result.emplace(access, std::move(fields));
    }
    return result;
}

inline auto trait_field_path(const MemberExpr& member) {
    return trait_field_path(std::as_const(*member.object), {member.member});
}

// A copy of a trait argument: a name, a dotted name, or a trait access over one; null otherwise.
inline std::unique_ptr<ExprNode> clone_reference_argument(const ExprNode& arg) {
    if (const auto* ident = std::get_if<IdentExpr>(&arg.expr)) {
        return std::make_unique<ExprNode>(ExprNode::Variant{*ident}, arg.location);
    }
    if (const auto* member = std::get_if<MemberExpr>(&arg.expr)) {
        auto object = clone_reference_argument(*member->object);
        return object == nullptr ? nullptr
                                 : std::make_unique<ExprNode>(ExprNode::Variant{MemberExpr{
                                                                  .object               = std::move(object),
                                                                  .member               = member->member,
                                                                  .resolved_enum_member = std::nullopt,
                                                                  .location             = member->location,
                                                                  .resolved_entity_id   = member->resolved_entity_id,
                                                              }},
                                                              arg.location);
    }
    const auto* access = std::get_if<TraitAccessExpr>(&arg.expr);
    auto object        = access == nullptr ? nullptr : clone_reference_argument(*access->object);
    if (object == nullptr) {
        return nullptr;
    }
    return std::make_unique<ExprNode>(ExprNode::Variant{TraitAccessExpr{.object             = std::move(object),
                                                                        .trait_name         = access->trait_name,
                                                                        .location           = access->location,
                                                                        .resolved_trait_id  = access->resolved_trait_id,
                                                                        .resolved_entity_id = access->resolved_entity_id,
                                                                        .pair_binding_index = access->pair_binding_index,
                                                                        .link_target        = access->link_target,
                                                                        .link_holder        = access->link_holder,
                                                                        .link_field         = access->link_field}},
                                      arg.location);
}

// `arg.field` over a copy of a trait argument; null when the argument has another form.
inline std::unique_ptr<ExprNode> reference_field_read(const ExprNode& arg, const std::string& field) {
    auto object = clone_reference_argument(arg);
    if (object == nullptr) {
        return nullptr;
    }
    return std::make_unique<ExprNode>(ExprNode::Variant{MemberExpr{.object               = std::move(object),
                                                                   .member               = field,
                                                                   .resolved_enum_member = std::nullopt,
                                                                   .location             = arg.location}},
                                      arg.location);
}

// The trait access a bracketed assignment targets, with its field path.
inline std::optional<std::pair<const TraitAccessExpr*, std::vector<std::string>>> assign_trait_target(
    const VarAssign& assign) {
    if (assign.target == nullptr) {
        return std::nullopt;
    }
    return trait_field_path(std::as_const(*assign.target));
}

struct LetStmt {
    std::string name;
    bool is_mutable = false;  // `var` declaration; `let` is immutable
    std::optional<TypeRef> type;
    std::unique_ptr<ExprNode> value;
    SourceLocation location;
};

struct EmitStmt {
    std::string event_name;
    std::optional<SymbolId> resolved_event_id;  // set by semantic analysis; source spelling is preserved
    std::optional<std::unique_ptr<ExprNode>> target;
    std::vector<FieldAssignment> payload;
    SourceLocation location;
};

struct ReturnStmt {
    std::optional<std::unique_ptr<ExprNode>> value;
    SourceLocation location;
};

struct ExprStmt {
    std::unique_ptr<ExprNode> expr;
    SourceLocation location;
};

struct ElseIfBranch {
    std::unique_ptr<ExprNode> condition;
    std::vector<std::unique_ptr<StmtNode>> body;
    SourceLocation location;
};

struct IfStmt {
    std::unique_ptr<ExprNode> condition;
    std::vector<std::unique_ptr<StmtNode>> then_body;
    std::vector<ElseIfBranch> else_if_branches;
    std::vector<std::unique_ptr<StmtNode>> else_body;  // terminal `else`'s body only, if present
    SourceLocation location;
};

struct ForeachStmt {
    std::string var_name;
    std::unique_ptr<ExprNode> iterable;
    std::vector<std::unique_ptr<StmtNode>> body;
    SourceLocation location;
};

// The subject's type decides the kind: `entity_id` tests trait presence; an enum, `int` or `bool` compares
// values; a state slot selects the entity's current variant.
enum class MatchKind : std::uint8_t { Trait, Value, State };

struct MatchStmtArm {
    std::unique_ptr<ExprNode> pattern;  // dotted name, `int`/`bool` literal, or `_`
    std::optional<SymbolId> resolved_trait_id;  // set by semantic analysis for a trait or state arm
    mutable std::optional<std::size_t> state_variant;  // set by semantic analysis for a state arm
    std::optional<std::string> alias;
    std::vector<std::unique_ptr<StmtNode>> body;
    SourceLocation location;

    [[nodiscard]] bool is_wildcard() const {
        return is_wildcard_pattern(*pattern);
    }

    // The pattern's dotted spelling (`ui.Text`); empty for a literal.
    [[nodiscard]] std::string trait_name() const {
        return dotted_name_of(*pattern);
    }
};

struct MatchStmt {
    std::unique_ptr<ExprNode> subject;
    std::vector<MatchStmtArm> arms;
    // Set by semantic analysis, which only sees the tree by const reference.
    mutable MatchKind kind = MatchKind::Trait;
    SourceLocation location;

    // A trait match can miss an entity that carries none of its arms' traits.
    [[nodiscard]] bool covers_every_case() const {
        return !arms.empty() &&
               (kind != MatchKind::Trait || std::ranges::any_of(arms, &MatchStmtArm::is_wildcard));
    }
};

// spawn TemplateName: Trait: field = expr
struct SpawnStmt {
    std::string template_name;
    std::optional<SymbolId> resolved_template_id;  // set by semantic analysis; source spelling is preserved
    std::vector<ArchetypeTraitEntry> overrides;
    std::vector<ChildOverrideNode> child_overrides;
    SourceLocation location;
    TemplateArguments arguments;
};

// destroy — removes current entity
struct DestroyStmt {
    std::optional<std::unique_ptr<ExprNode>> target_expr;
    SourceLocation location;
};

// load module.name — deferred scene transition
struct LoadStmt {
    std::string module_name;
    SourceLocation location;
};

// add TraitName[: ...] [to expr] — attach or patch trait on entity
struct AddTraitStmt {
    std::string trait_name;
    std::optional<SymbolId> resolved_trait_id;  // set by semantic analysis; source spelling is preserved
    std::vector<FieldAssignment> args;
    std::optional<std::unique_ptr<ExprNode>> target_expr;
    SourceLocation location;
};

// remove TraitName [from expr] — detach trait from entity
struct RemoveTraitStmt {
    std::string trait_name;
    std::optional<SymbolId> resolved_trait_id;  // set by semantic analysis; source spelling is preserved
    std::optional<std::unique_ptr<ExprNode>> target_expr;
    SourceLocation location;
};

// project TraitName[: ...] [to expr] — frame-local projected trait overlay
struct ProjectTraitStmt {
    std::string trait_name;
    std::optional<SymbolId> resolved_trait_id;  // set by semantic analysis; source spelling is preserved
    std::vector<FieldAssignment> args;
    std::optional<std::unique_ptr<ExprNode>> target_expr;
    SourceLocation location;
};

// set TraitName on expr: ... — queue a field patch applied at the activation commit
struct SetTraitStmt {
    std::string trait_name;
    std::optional<SymbolId> resolved_trait_id;  // set by semantic analysis; source spelling is preserved
    std::vector<FieldAssignment> args;
    std::unique_ptr<ExprNode> target_expr;  // null only after a parse error
    SourceLocation location;
};

// add R(x, y)[: ...] — create or replace a stored relation row at the activation commit
struct AddRelationStmt {
    std::string relation_name;
    std::optional<SymbolId> resolved_relation_id;  // set by semantic analysis; source spelling is preserved
    std::unique_ptr<ExprNode> from;
    std::unique_ptr<ExprNode> to;
    std::vector<FieldAssignment> args;
    SourceLocation location;
};

// remove R(x, y) — delete matching stored relation rows; either argument may be `_`
struct RemoveRelationStmt {
    std::string relation_name;
    std::optional<SymbolId> resolved_relation_id;  // set by semantic analysis; source spelling is preserved
    std::unique_ptr<ExprNode> from;
    std::unique_ptr<ExprNode> to;
    SourceLocation location;
};

struct StmtNode {
    using Variant = std::variant<LetStmt,
                                 VarAssign,
                                 EmitStmt,
                                 SpawnStmt,
                                 DestroyStmt,
                                 LoadStmt,
                                 AddTraitStmt,
                                 RemoveTraitStmt,
                                 ProjectTraitStmt,
                                 SetTraitStmt,
                                 ReturnStmt,
                                 ExprStmt,
                                 IfStmt,
                                 ForeachStmt,
                                 MatchStmt,
                                 AddRelationStmt,
                                 RemoveRelationStmt>;
    Variant stmt;
    SourceLocation location;

    StmtNode() = default;
    explicit StmtNode(Variant v, SourceLocation loc)
        : stmt(std::move(v))
        , location(std::move(loc)) {}
};

template <typename Fn>
void for_each_nested_statement(const std::vector<std::unique_ptr<StmtNode>>& stmts, const Fn& fn);

// Calls `fn` on `stmt` and on every statement nested in it: conditionals, bounded loops and match arms.
template <typename Fn>
void for_each_nested_statement(const StmtNode& stmt, const Fn& fn) {
    fn(stmt);
    if (const auto* branch = std::get_if<IfStmt>(&stmt.stmt)) {
        for_each_nested_statement(branch->then_body, fn);
        for (const auto& else_if : branch->else_if_branches) {
            for_each_nested_statement(else_if.body, fn);
        }
        for_each_nested_statement(branch->else_body, fn);
    } else if (const auto* loop = std::get_if<ForeachStmt>(&stmt.stmt)) {
        for_each_nested_statement(loop->body, fn);
    } else if (const auto* match = std::get_if<MatchStmt>(&stmt.stmt)) {
        for (const auto& arm : match->arms) {
            for_each_nested_statement(arm.body, fn);
        }
    }
}

// Calls `fn` on every statement in `stmts`, including ones nested in conditionals, bounded loops and match arms.
template <typename Fn>
void for_each_nested_statement(const std::vector<std::unique_ptr<StmtNode>>& stmts, const Fn& fn) {
    for (const auto& stmt : stmts) {
        if (stmt != nullptr) {
            for_each_nested_statement(*stmt, fn);
        }
    }
}

// Appends every `Stmt` in `stmts`, including ones nested in conditionals, bounded loops and match arms.
template <typename Stmt>
void collect_statements(const std::vector<std::unique_ptr<StmtNode>>& stmts, std::vector<const Stmt*>& out) {
    for_each_nested_statement(stmts, [&out](const StmtNode& stmt) {
        if (const auto* found = std::get_if<Stmt>(&stmt.stmt)) {
            out.push_back(found);
        }
    });
}

// ── Event Handler ───────────────────────────────────────────────────────────

struct LocatedName {
    std::string spelling;
    SourceLocation location;

    [[nodiscard]] std::string debug_string() const {
        return spelling + "@" + location.filename + ":" + std::to_string(location.line) + ":" +
               std::to_string(location.column);
    }

    friend bool operator==(const LocatedName&, const LocatedName&) = default;

    friend std::ostream& operator<<(std::ostream& out, const LocatedName& name) {
        return out << name.debug_string();
    }
};

struct HandlerReferenceNode {
    LocatedName rule;
    LocatedName trigger;
    SourceLocation location;

    [[nodiscard]] std::string spelling() const {
        return rule.spelling + "/on " + trigger.spelling;
    }

    [[nodiscard]] std::string debug_string() const {
        return spelling() + "@" + location.filename + ":" + std::to_string(location.line) + ":" +
               std::to_string(location.column);
    }

    friend bool operator==(const HandlerReferenceNode&, const HandlerReferenceNode&) = default;

    friend std::ostream& operator<<(std::ostream& out, const HandlerReferenceNode& reference) {
        return out << reference.debug_string();
    }
};

// RenderStage is a drawing rule's `render.vertex` / `render.fragment`: its body
// becomes GLSL, so per-phase dispatch never runs it. TraitAdded/TraitRemoved
// are `on added T` / `on removed T`, whose symbol is the trait's.
enum class HandlerTriggerKind : std::uint8_t { Event, Phase, RenderStage, TraitAdded, TraitRemoved };

[[nodiscard]] inline const char* handler_trigger_kind_name(HandlerTriggerKind kind) {
    switch (kind) {
        case HandlerTriggerKind::Event:
            return "event";
        case HandlerTriggerKind::Phase:
            return "phase";
        case HandlerTriggerKind::RenderStage:
            return "render stage";
        case HandlerTriggerKind::TraitAdded:
            return "added";
        case HandlerTriggerKind::TraitRemoved:
            return "removed";
    }
    return "unknown";
}

inline std::ostream& operator<<(std::ostream& out, HandlerTriggerKind kind) {
    return out << handler_trigger_kind_name(kind);
}

struct ResolvedHandlerTrigger {
    HandlerTriggerKind kind = HandlerTriggerKind::Event;
    SymbolId symbol;

    [[nodiscard]] std::string debug_string() const {
        return std::string(handler_trigger_kind_name(kind)) + " " + make_canonical_id(symbol);
    }

    [[nodiscard]] bool is_lifecycle() const {
        return kind == HandlerTriggerKind::TraitAdded || kind == HandlerTriggerKind::TraitRemoved;
    }

    [[nodiscard]] bool is_phase_or_render_stage() const {
        return kind == HandlerTriggerKind::Phase || kind == HandlerTriggerKind::RenderStage;
    }

    // As a handler's source spells it: `added game.Dying` for a lifecycle trigger, else the symbol.
    [[nodiscard]] std::string source_spelling() const {
        return is_lifecycle() ? debug_string() : make_canonical_id(symbol);
    }

    friend bool operator==(const ResolvedHandlerTrigger&, const ResolvedHandlerTrigger&) = default;

    friend std::ostream& operator<<(std::ostream& out, const ResolvedHandlerTrigger& trigger) {
        return out << trigger.debug_string();
    }
};

// Lost: `on lost H.f`, delivered as `on added` of the link's lost marker trait.
enum class HandlerTriggerForm : std::uint8_t { Event, Added, Removed, Lost };

struct EventHandlerNode {
    HandlerTriggerForm trigger_form = HandlerTriggerForm::Event;
    std::string event_name;  // the trait spelling for Added/Removed; `H.f` for Lost
    SourceLocation trigger_location;
    std::optional<ResolvedHandlerTrigger> resolved_trigger;
    std::optional<std::string> alias;                  // optional 'as alias' clause
    std::vector<HandlerReferenceNode> after_handlers;  // exact handler references from a leading after: block
    std::vector<std::unique_ptr<StmtNode>> body;
    SourceLocation location;
    // Set by semantic analysis: field accesses with no field_read or field_write site in the AST.
    mutable std::vector<TraitFieldRef> untracked_accesses;

    [[nodiscard]] bool has_lifecycle_trigger() const {
        return resolved_trigger.has_value() && resolved_trigger->is_lifecycle();
    }
};

enum class HandlerCommandKind : std::uint8_t { Spawn, Destroy, Add, Remove, Set };

[[nodiscard]] inline const char* handler_command_kind_name(HandlerCommandKind kind) {
    switch (kind) {
        case HandlerCommandKind::Spawn:
            return "spawn";
        case HandlerCommandKind::Destroy:
            return "destroy";
        case HandlerCommandKind::Add:
            return "add";
        case HandlerCommandKind::Remove:
            return "remove";
        case HandlerCommandKind::Set:
            return "set";
    }
    return "unknown";
}

inline std::ostream& operator<<(std::ostream& out, HandlerCommandKind kind) {
    return out << handler_command_kind_name(kind);
}

struct HandlerCommandNode {
    HandlerCommandKind kind = HandlerCommandKind::Destroy;
    std::optional<LocatedName> target;
    std::optional<SymbolId> resolved_target_id;
    SourceLocation location;

    [[nodiscard]] std::string debug_string() const {
        std::string result = handler_command_kind_name(kind);
        if (target.has_value()) {
            result += " " + target->spelling;
        }
        return result + "@" + location.filename + ":" + std::to_string(location.line) + ":" +
               std::to_string(location.column);
    }

    friend bool operator==(const HandlerCommandNode&, const HandlerCommandNode&) = default;

    friend std::ostream& operator<<(std::ostream& out, const HandlerCommandNode& command) {
        return out << command.debug_string();
    }
};

struct ExternHandlerNode {
    std::string trigger_name;
    SourceLocation trigger_location;
    std::optional<ResolvedHandlerTrigger> resolved_trigger;
    std::optional<std::string> alias;
    std::vector<HandlerReferenceNode> after_handlers;
    std::vector<LocatedName> reads;
    std::vector<LocatedName> writes;
    std::vector<LocatedName> projects;
    std::vector<LocatedName> emits;
    std::vector<HandlerCommandNode> commands;
    std::vector<LocatedName> effects;
    std::vector<SymbolId> resolved_reads;
    std::vector<SymbolId> resolved_writes;
    std::vector<SymbolId> resolved_projects;
    std::vector<SymbolId> resolved_emits;
    std::vector<std::string> resolved_effects;
    SourceLocation location;
};

// ── Top-Level Declaration Nodes ─────────────────────────────────────────────

struct ModuleNode {
    std::string name;
    SourceLocation location;
};

struct UseNode {
    std::string module_name;
    std::optional<std::string> alias;
    SourceLocation location;
};

struct ConstAssignment {
    std::string name;
    std::optional<SymbolId> resolved_const_id;  // set by semantic analysis; source spelling is preserved
    std::optional<TypeRef> type;
    std::unique_ptr<ExprNode> value;
    SourceLocation location;
};

struct ConstBlockNode {
    std::vector<ConstAssignment> assignments;
    SourceLocation location;
};

struct StructNode {
    std::string name;
    std::vector<FieldNode> fields;
    SourceLocation location;
};

struct EnumVariant {
    std::string name;
    std::optional<int> value;
    SourceLocation location;
};

struct EnumNode {
    std::string name;
    std::vector<EnumVariant> variants;
    SourceLocation location;
};

// `dim name: Enum` or `dim name: int in range(a, b)` in a trait body.
struct DimensionNode {
    std::string name;
    TypeRef type;
    std::optional<FieldRange> range;
    SourceLocation location;
};

struct TraitNode {
    std::string name;
    bool is_pub    = false;
    bool is_stdlib = false;
    bool is_single = false;  // `single trait`: at most one live entity carries it
    std::vector<DimensionNode> dimensions;
    std::vector<FieldNode> fields;
    SourceLocation location;
    // Set on the traits semantic analysis synthesizes for a state: its variants (`S.V`) and its slot (`S`).
    std::optional<std::string> state;
};

// One end of a relation: exactly one trait, optionally limited to one row per entity.
struct RelationEndNode {
    std::string trait_name;
    std::optional<SymbolId> resolved_trait_id;  // set by semantic analysis; source spelling is preserved
    bool one = false;
    SourceLocation location;
};

enum class DerivationKind : std::uint8_t { Closure, Shortest, Components };

// The keyword that spells a derivation in `relation R = <form>(...)`.
[[nodiscard]] constexpr std::string_view derivation_form(DerivationKind kind) {
    switch (kind) {
        case DerivationKind::Closure:
            return "closure";
        case DerivationKind::Shortest:
            return "shortest";
        case DerivationKind::Components:
            return "components";
    }
    std::unreachable();
}

// `closure(R)`, `shortest(R, by = f)` or `components(R)`.
struct RelationDerivationNode {
    DerivationKind kind = DerivationKind::Closure;
    std::string source_name;
    std::optional<SymbolId> resolved_source;  // set by semantic analysis; source spelling is preserved
    std::optional<std::string> cost_field;
    SourceLocation location;
};

// `[pub] relation R:` — rows keyed by an ordered pair of entities; `relation R = ...` derives them.
struct RelationNode {
    std::string name;
    bool is_pub = false;
    RelationEndNode from;
    RelationEndNode to;
    std::vector<FieldNode> fields;
    std::optional<RelationDerivationNode> derivation;
    SourceLocation location;
};

// One `-> V` arrow of a state variant: a variant it may move to.
struct StateExit {
    std::string variant;
    SourceLocation location;

    friend bool operator==(const StateExit&, const StateExit&) = default;
};

struct StateVariantNode {
    std::string name;
    bool is_final = false;
    std::vector<StateExit> exits;
    std::vector<FieldNode> fields;
    SourceLocation location;
};

// `[pub] state S:` — an entity carrying S is in exactly one of its variants.
struct StateNode {
    std::string name;
    bool is_pub = false;
    std::vector<StateVariantNode> variants;
    SourceLocation location;
};

struct EntityNode {
    std::string name;
    bool is_pub = false;
    std::optional<std::string> template_ref;           // set when "entity Name from TemplateName:"
    std::optional<SymbolId> resolved_entity_id;        // set by semantic analysis; source spelling is preserved
    std::optional<SymbolId> resolved_template_ref_id;  // set by semantic analysis; source spelling is preserved
    std::vector<ArchetypeBodyEntry> body_entries;
    std::vector<ArchetypeTemplateUseEntry> template_uses;
    std::vector<ArchetypeTraitEntry> traits;
    std::vector<ChildArchetypeNode> children;        // declared children (no template_ref)
    std::vector<ChildOverrideNode> child_overrides;  // child overrides (template_ref set)
    SourceLocation location;
    TemplateArguments arguments;
    std::vector<InitializerSlot> initializers;
};

// Template declaration — multi-instance blueprint, not auto-instantiated.
// Similar to EntityNode; instantiated at runtime via `spawn`.
struct TemplateNode {
    std::string name;
    bool is_pub = false;
    std::optional<SymbolId> resolved_template_id;  // set by semantic analysis; source spelling is preserved
    std::vector<ArchetypeBodyEntry> body_entries;
    std::vector<ArchetypeTemplateUseEntry> template_uses;
    std::vector<ArchetypeTraitEntry> traits;
    std::vector<ChildArchetypeNode> children;
    SourceLocation location;
    std::vector<FieldNode> parameters;
    std::vector<InitializerSlot> initializers;
};

struct FilterEntry {
    // Source spelling as authored: "Body" or "phys.Body" (alias-qualified).
    // Semantic analysis preserves this spelling while storing the resolved trait
    // identity for later phases.
    std::string qualified_name;
    std::optional<SymbolId> resolved_trait_id;
    std::optional<std::string> alias;  // "b" from "as b", or "c" from "c in T"
    SourceLocation location;
    bool cell = false;  // `c in T`: the entry visits the cells of T, named by `alias`
};

struct FilterClause {
    std::vector<FilterEntry> entries;          // full parsed info (qualified names + aliases)
    std::vector<std::string> trait_names;      // simple trait names (last component) — backward compat
    std::vector<SymbolId> resolved_trait_ids;  // resolved entries or legacy trait_names, in source order
    SourceLocation location;
};

// A sort key's expression is a pure expression of the same class as a
// where: predicate (dsl-where-clause) — a bare `alias.field` path is just its
// trivial case, not the general grammar.
struct SortKey {
    std::unique_ptr<ExprNode> expression;
    bool descending = false;
    SourceLocation location;
};

// ── Pair Relation (dsl-pair-relations) ──────────────────────────────────────

// One binding within a `pairs:` block: a binding identifier together with the
// trait requirements selected under that binding's namespace. Trait entries
// reuse FilterEntry's dotted-name/alias form since pair traits are declared
// the same way as unary filter traits.
struct PairBindingNode {
    std::string name;
    std::vector<FilterEntry> traits;  // at least one entry; validated by the parser
    FilterClause exclude;             // the block form's `without:` line; empty entries = none
    SourceLocation location;
    bool cell = false;  // `name in T`: the binding ranges over the cells of its one trait
    // Set by semantic analysis on a row binding (`r: R`), whose one entry moves out of `traits`.
    std::string relation_name;
    std::optional<SymbolId> resolved_relation_id;

    [[nodiscard]] bool is_row() const {
        return !relation_name.empty();
    }
};

// `each: R as r`: a unary domain over relation rows. Set by semantic analysis,
// which moves the relation entry out of the rule's filter.
struct RowDomainNode {
    std::string relation_name;
    std::string alias;
    SymbolId relation;
    SourceLocation location;
};

// `pairs:` block on a regular rule — exactly two bindings, in source order.
// Mutually exclusive with filter/exclude/order_by on the same rule.
struct PairClause {
    std::vector<PairBindingNode> bindings;  // exactly two; validated by the parser
    SourceLocation location;
};

// ── Where Clause (dsl-where-clause) ─────────────────────────────────────────

// `where:` block on a regular rule — one or more pure boolean predicate
// expressions, in source order, forming an unordered logical conjunction.
// Requires an existing `filter:` or `pairs:` domain; validated by semantic
// analysis, not the parser.
struct WhereClause {
    std::vector<std::unique_ptr<ExprNode>> predicates;  // at least one; validated by the parser
    SourceLocation location;
};

// `when:` block on a regular rule — one or more pure boolean predicates over
// game-wide values, forming a conjunction evaluated once per handler pass.
struct WhenClause {
    std::vector<std::unique_ptr<ExprNode>> predicates;  // at least one; validated by the parser
    SourceLocation location;
};

// ── Limit Clause (dsl-rule-limit) ───────────────────────────────────────────

// `<count> per <binding>`: at most `count` tuples per value of one pair binding.
enum class RelationEndpoint : std::uint8_t { From, To };

struct LimitKey {
    std::size_t binding_index = 0;
    std::optional<RelationEndpoint> endpoint;
    bool operator==(const LimitKey&) const = default;
};

struct LimitPart {
    std::unique_ptr<ExprNode> count;
    std::string binding;
    std::optional<bool> from_endpoint;
    std::optional<LimitKey> resolved_key;
    std::optional<int> constant_count;
    SourceLocation location;  // of `per`
    // Endpoint uniqueness does not confer trait access.
    bool provably_one = false;
};

// `limit:` on a regular rule: a global pure `int` count, or one or two `per`
// parts on different pair bindings. Requires an `each:` or `pairs:` domain;
// validated by semantic analysis, not the parser.
struct LimitClause {
    std::unique_ptr<ExprNode> count;  // global limit; null when `parts` is set
    std::vector<LimitPart> parts;
    SourceLocation location;

    [[nodiscard]] const LimitPart* part_for(const std::string& binding,
                                            std::optional<bool> endpoint = std::nullopt) const {
        const auto found = std::ranges::find_if(
            parts, [&](const LimitPart& part) { return part.binding == binding && part.from_endpoint == endpoint; });
        return found == parts.end() ? nullptr : &*found;
    }

    [[nodiscard]] const LimitPart* part_for(const LimitKey& key) const {
        const auto found = std::ranges::find_if(parts, [&](const LimitPart& part) { return part.resolved_key == key; });
        return found == parts.end() ? nullptr : &*found;
    }
};

// `repeat: N`: the rule's phase pass runs N times in one activation.
struct RepeatClause {
    std::unique_ptr<ExprNode> count;
    int passes = 0;  // the folded count, set by semantic analysis
    SourceLocation location;
};

// ── Reduce Clause ───────────────────────────────────────────────────────────

enum class ReducerKind : std::uint8_t { Count, Sum, Min, Max, Any, FirstHit, Best, Product };

[[nodiscard]] constexpr const char* reducer_kind_name(ReducerKind kind) {
    switch (kind) {
        case ReducerKind::Count:
            return "count";
        case ReducerKind::Sum:
            return "sum";
        case ReducerKind::Product:
            return "product";
        case ReducerKind::Min:
            return "min";
        case ReducerKind::Max:
            return "max";
        case ReducerKind::Any:
            return "any";
        case ReducerKind::FirstHit:
            return "first_hit";
        case ReducerKind::Best:
            return "best";
    }
    return "";
}

// `min`/`max` have no neutral value, so an empty group needs a default.
[[nodiscard]] constexpr bool reducer_needs_default(ReducerKind kind) {
    return kind == ReducerKind::Min || kind == ReducerKind::Max;
}

[[nodiscard]] constexpr bool reducer_accepts_default(ReducerKind kind) {
    return reducer_needs_default(kind) || kind == ReducerKind::Product;
}

// `name = count()`, `count(binding)`, `sum(e)`, `product(e, default = v)`, `min(e, default = v)`,
// `max(e, default = v)`, `any(e)`, `first_hit(e)` or `best(binding, by = key)`.
struct ReducerDecl {
    std::string name;
    ReducerKind kind = ReducerKind::Count;
    std::unique_ptr<ExprNode> input;          // null for `count()`
    std::unique_ptr<ExprNode> default_value;  // `min`/`max`/`product` only
    std::unique_ptr<ExprNode> key;            // `best` only
    TypeInfo result_type;  // set by semantic analysis
    TypeInfo key_type;     // `best` only; set by semantic analysis
    SourceLocation location;
};

// `reduce:` block on a regular rule: an optional `per: <binding>` line, then
// one or more reducer declarations.
struct ReduceClause {
    std::optional<std::string> per_binding;
    SourceLocation per_location;
    std::vector<ReducerDecl> reducers;
    // Set by semantic analysis: `where:` predicate indices that read only the
    // `per` binding and so filter groups instead of rows.
    std::vector<std::size_t> group_predicates;
    SourceLocation location;
};

// Calls `fn` on each dimension value of a cell access; any other node has none.
template <typename Node, typename Fn>
void for_each_cell_key(Node& node, const Fn& fn) {
    if constexpr (requires { node.cell_keys; }) {
        for (auto& key : node.cell_keys) {
            fn(*key);
        }
    }
}

// The non-wildcard ends of a relation test or row command.
template <typename Row, typename Fn>
void for_each_relation_end(Row& row, const Fn& fn) {
    for (auto* end : {row.from.get(), row.to.get()}) {
        if (end != nullptr) {
            fn(*end);
        }
    }
}

template <typename Clause, typename Fn>
void for_each_reducer_expr(Clause& reduce, const Fn& fn) {
    for (auto& reducer : reduce.reducers) {
        for (auto* expr : {reducer.input.get(), reducer.default_value.get(), reducer.key.get()}) {
            if (expr != nullptr) {
                fn(*expr);
            }
        }
    }
}

// The global count, or each `per` part's count.
template <typename Limit, typename Fn>
void for_each_limit_count(Limit& limit, const Fn& fn) {
    if (limit.count != nullptr) {
        fn(*limit.count);
    }
    for (auto& part : limit.parts) {
        fn(*part.count);
    }
}

// `keep T` on a unary rule, `keep T on b` on a pair rule, and
// `keep T on b if c` on a pair rule reduced `per b`: `T` is present on each
// recipient exactly while it passes `where:`, has rows, or meets `c`.
// `keep R(a, b)` on a pair rule: `R` holds a row per tuple passing `where:`.
struct KeepArgument {
    std::string spelling;
    SourceLocation location;
    std::optional<bool> from_endpoint;
};

struct KeepClause {
    std::string target_name;
    std::optional<TableRef> resolved_target;
    std::vector<KeepArgument> arguments;
    std::optional<std::string> binding;
    SourceLocation binding_location;
    std::unique_ptr<ExprNode> condition;
    std::vector<FieldAssignment> fields;
    SourceLocation location;
};

// Set by semantic analysis from a rule's group:/after:/before: clauses.
struct ResolvedRuleOrdering {
    std::optional<SymbolId> group;
    std::vector<SymbolId> after_groups;
    std::vector<SymbolId> before_rules;
    std::vector<SymbolId> before_groups;
};

struct RowEndKey {
    std::size_t predicate = 0;
    ExprPath expression;
    bool from_end             = true;
    std::uint8_t dependencies = 0;
};

struct RowJoinPlan {
    std::array<std::vector<RowEndKey>, 2> keys;
    std::array<bool, 2> keyed{};
    std::size_t driver = 0;
    bool linked        = false;
};

// One value of a looked-up cell: the expression a `where:` equality gives one dimension of the second binding.
struct CellKeyPath {
    std::size_t predicate = 0;
    ExprPath path;
};

// Set by semantic analysis on a rule over the cells of one dimensioned trait: `each: c in T`, or a `pairs:`
// rule whose two bindings are cell bindings of T. Both run once per carrier, which the rule's `each:` selects.
struct CellDomainNode {
    SymbolId trait;
    std::string trait_name;
    std::vector<std::string> aliases;  // the `each:` alias, or the two cell bindings in order
    SourceLocation location;
    // A cell pair rule's bound: `adjacent(a, b)` at this `where:` index, or one key per dimension of the
    // second binding in each `or` branch of the equality form.
    std::optional<std::size_t> adjacent;
    std::vector<std::vector<CellKeyPath>> key_branches;
    // The rest law: rows whose named cell fields hold their defaults change nothing.
    bool keeps_rest = false;
    std::vector<std::string> rest_fields;  // the cell fields the rule reads or writes, in declaration order

    [[nodiscard]] bool names(const std::string& alias) const {
        return std::ranges::contains(aliases, alias);
    }
    [[nodiscard]] bool pairs() const {
        return aliases.size() == 2;
    }
};

struct RuleNode {
    std::string name;
    bool is_stdlib = false;
    std::optional<SymbolId> resolved_rule_id;       // set by semantic analysis; source spelling is preserved
    std::vector<SymbolId> resolved_after_rule_ids;  // set by semantic analysis; parallel to after_rules
    FilterClause filter;                            // empty entries = no filter (match all)
    FilterClause exclude;                           // empty entries = no exclude
    std::optional<PairClause> pairs;                // set when this rule uses a binary pair domain
    std::optional<RowDomainNode> rows;              // set when this rule runs over relation rows
    std::optional<RowJoinPlan> row_join;
    std::optional<CellDomainNode> cells;  // set by semantic analysis on a rule over cells
    std::optional<WhereClause> where_clause;         // set when this rule declares a where: clause
    std::optional<LimitClause> limit;                // set when this rule declares a limit: clause
    std::optional<ReduceClause> reduce;              // set when this rule declares a reduce: clause
    std::optional<KeepClause> keep;                  // set when this rule declares a keep clause
    std::optional<WhenClause> when_clause;           // set when this rule declares a when: clause
    std::optional<RepeatClause> repeat;              // set when this rule declares a repeat: clause
    std::vector<SortKey> order_by;
    std::optional<std::string> group_ref;   // group this rule joins
    std::vector<std::string> after_rules;   // explicit ordering: this rule runs after these rules or groups
    std::vector<std::string> before_rules;  // explicit ordering: this rule runs before these rules or groups
    ResolvedRuleOrdering resolved_ordering;
    std::vector<EventHandlerNode> handlers;
    SourceLocation location;
};

struct ExternRuleNode {
    std::string name;
    bool is_stdlib = false;
    std::optional<SymbolId> resolved_rule_id;       // set by semantic analysis; source spelling is preserved
    std::vector<SymbolId> resolved_after_rule_ids;  // set by semantic analysis; parallel to after_rules
    FilterClause filter;
    FilterClause exclude;
    std::vector<SortKey> order_by;
    std::optional<std::string> group_ref;
    std::vector<std::string> after_rules;
    std::vector<std::string> before_rules;
    ResolvedRuleOrdering resolved_ordering;
    std::vector<ExternHandlerNode> handlers;
    SourceLocation location;
};

struct ViewElement {
    std::string tag_name;
    std::vector<FieldAssignment> props;
    std::vector<ViewElement> children;
    SourceLocation location;
};

struct ViewNode {
    std::string name;
    std::vector<FuncParam> params;
    std::vector<ViewElement> elements;
    SourceLocation location;
};

struct EventNode {
    std::string name;
    bool is_pub      = false;
    bool is_external = false;
    std::optional<SymbolId> resolved_event_id;
    std::string module_name;  // set by codegen merge to track source module
    std::vector<FieldNode> fields;
    SourceLocation location;
};

struct PhaseFieldNode {
    std::string name;
    TypeRef type;
    std::unique_ptr<ExprNode> initializer;
    SourceLocation location;
};

struct PhaseNode {
    std::string name;
    bool is_pub = false;
    std::optional<SymbolId> resolved_phase_id;
    std::vector<LocatedName> from_sources;
    std::vector<LocatedName> after_phases;
    std::vector<ResolvedHandlerTrigger> resolved_from;
    std::vector<ResolvedHandlerTrigger> resolved_after;
    std::optional<std::unique_ptr<ExprNode>> every;
    std::optional<std::unique_ptr<ExprNode>> max;
    std::optional<std::unique_ptr<ExprNode>> rate;
    std::vector<PhaseFieldNode> fields;
    SourceLocation location;
};

// `[pub] group Name:` — a named ordering anchor inside one phase; no runtime behavior.
struct GroupNode {
    std::string name;
    bool is_pub = false;
    std::optional<LocatedName> phase;  // empty only after a reported parse error
    std::vector<std::string> after_groups;
    std::optional<SymbolId> resolved_group_id;
    SourceLocation location;
};

struct FuncNode {
    std::string name;
    bool is_pub    = false;
    bool is_extern = false;
    bool is_stdlib = false;
    std::optional<SymbolId> resolved_func_id;  // set by semantic analysis; source spelling is preserved
    std::vector<FuncParam> params;
    std::optional<TypeRef> return_type;
    std::vector<std::unique_ptr<StmtNode>> body;
    SourceLocation location;
};

struct FuncSignature {
    std::string name;
    std::vector<FuncParam> params;
    std::optional<TypeRef> return_type;
    SourceLocation location;
};

// ── Asset Declaration ────────────────────────────────────────────────────────

/// Asset type kinds for asset_decl
enum class AssetKind { Mesh, Model, Texture, Sound, Music, Font, Material };

/// asset [pub] Name: asset_type = "path"
struct AssetDeclNode {
    std::string name;
    bool is_pub          = false;
    AssetKind asset_kind = AssetKind::Mesh;
    std::string path;                           // resource path string literal
    std::optional<SymbolId> resolved_asset_id;  // set by semantic analysis; source spelling is preserved
    SourceLocation location;
};

// ── Input Declaration ────────────────────────────────────────────────────────

/// Input action kind for input_decl
enum class InputKind { Button, Axis };

/// A single property in an input declaration: key = expression
struct InputPropNode {
    std::string key;
    std::unique_ptr<ExprNode> value;
    SourceLocation location;
};

/// input [pub] Name: button|axis  INDENT { key = expr } DEDENT
struct InputDeclNode {
    std::string name;
    bool is_pub          = false;
    InputKind input_kind = InputKind::Button;
    std::vector<InputPropNode> props;
    std::optional<SymbolId> resolved_input_id;  // set by semantic analysis; source spelling is preserved
    SourceLocation location;
};

// ── Program (AST Root) ─────────────────────────────────────────────────────

using Declaration = std::variant<ModuleNode,
                                 UseNode,
                                 ConstBlockNode,
                                 StructNode,
                                 EnumNode,
                                 TraitNode,
                                 StateNode,
                                 EntityNode,
                                 TemplateNode,
                                 RuleNode,
                                 ExternRuleNode,
                                 ViewNode,
                                 EventNode,
                                 PhaseNode,
                                 GroupNode,
                                 FuncNode,
                                 AssetDeclNode,
                                 InputDeclNode,
                                 RelationNode>;

struct ProgramNode {
    std::vector<Declaration> declarations;
    SourceLocation location;
};

}  // namespace cactus
