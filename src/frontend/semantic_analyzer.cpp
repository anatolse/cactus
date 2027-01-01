#include "frontend/semantic_analyzer.hpp"

#include "common/ast_expressions.hpp"
#include "common/duration.hpp"
#include "common/numeric.hpp"
#include "common/drawing_rule_builtin_fields.hpp"
#include "common/drawing_rule_intrinsics.hpp"
#include "common/strong_components.hpp"
#include "common/vector_binary_ops.hpp"
#include "frontend/archetype_reachability.hpp"
#include "frontend/delivery_cycles.hpp"
#include "frontend/execution_graph_scheduler.hpp"
#include "frontend/hierarchy_forest.hpp"
#include "frontend/native_field_reads.hpp"
#include "frontend/native_result_ordering.hpp"
#include "frontend/pair_plans.hpp"
#include "frontend/tree_walks.hpp"
#include "frontend/required_links.hpp"
#include "frontend/single_traits.hpp"
#include "frontend/stage_translation.hpp"
#include "frontend/symbol_identity.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <format>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <ranges>
#include <span>
#include <sstream>
#include <string_view>
#include <utility>

namespace cactus {

bool module_name_is_stdlib(const std::string& module_name) {
    return module_name == "std" || module_name.starts_with("std.");
}

namespace {

constexpr const char* kStateSlotUseMessage = "a state slot can only be a `match` subject";

// `self` or a plain name: the program text pins the entity it denotes at the command.
std::optional<std::string> pinned_entity(const ExprNode& expr) {
    if (std::holds_alternative<SelfExpr>(expr.expr)) {
        return "self";
    }
    if (const auto* ident = std::get_if<IdentExpr>(&expr.expr)) {
        return ident->name;
    }
    return std::nullopt;
}

bool adds_own_parent(const AddTraitStmt& add) {
    const auto target =
        add.target_expr.has_value() ? pinned_entity(**add.target_expr) : std::optional<std::string>{"self"};
    const auto parent = std::ranges::find(add.args, "parent", &FieldAssignment::name);
    return target.has_value() && parent != add.args.end() && parent->value != nullptr &&
           pinned_entity(*parent->value) == target;
}

EntityTarget pair_binding_target(const HandlerContract& contract, const std::string& name) {
    const auto& bindings = contract.pair_bindings;
    const auto binding   = std::ranges::find(bindings, name, &RelationBinding::name);
    return binding == bindings.end()
               ? EntityTarget{.kind = EntityTargetKind::Unknown}
               : EntityTarget{.kind          = EntityTargetKind::PairBinding,
                              .binding_index = static_cast<std::size_t>(binding - bindings.begin())};
}

template <typename ResolvedDecl>
void assign_canonical_identity(ResolvedDecl& decl, const SymbolId& symbol) {
    decl.module_name  = symbol.module.name;
    decl.canonical_id = make_canonical_id(symbol);
    decl.symbol_id    = symbol;
}

template <typename Decl>
void ensure_symbol_identity(Decl& decl,
                            SymbolKind kind,
                            const std::string& fallback_module,
                            const std::string& fallback_name) {
    const std::string module_name = decl.module_name.empty() ? fallback_module : decl.module_name;
    const std::string local_name  = decl.name.empty() ? fallback_name : decl.name;
    if (module_name.empty() || local_name.empty()) {
        return;
    }

    const SymbolId symbol = decl.symbol_id.value_or(make_symbol_id(kind, module_name, local_name));
    decl.name             = symbol.local_name;
    assign_canonical_identity(decl, symbol);
}

bool provider_is_std_core(const ModuleImports& imports, const std::string& qualifier) {
    const auto module_it = imports.modules.find(qualifier);
    return module_it != imports.modules.end() && module_it->second.module_name == "std.core";
}

std::optional<std::string> find_std_core_provider(const ModuleImports& imports,
                                                  const std::vector<std::string>& qualifiers) {
    for (const auto& qualifier : qualifiers) {
        if (provider_is_std_core(imports, qualifier)) {
            return qualifier;
        }
    }
    return std::nullopt;
}

std::string provider_module_name(const ModuleImports& imports, const std::string& qualifier) {
    const auto module_it = imports.modules.find(qualifier);
    return module_it != imports.modules.end() ? module_it->second.module_name : qualifier;
}

std::vector<std::string> unique_provider_modules(const ModuleImports& imports,
                                                 const std::vector<std::string>& qualifiers) {
    std::vector<std::string> modules;
    for (const auto& qualifier : qualifiers) {
        const auto module_name = provider_module_name(imports, qualifier);
        if (std::ranges::find(modules, module_name) == modules.end()) {
            modules.push_back(module_name);
        }
    }
    return modules;
}

std::string imported_reference_diagnostic(const ModuleImports& imports,
                                          const char* kind,
                                          const std::string& name,
                                          const std::vector<std::string>& qualifiers) {
    if (qualifiers.empty()) {
        return std::string("unknown ") + kind + " '" + name + "'";
    }

    const auto modules = unique_provider_modules(imports, qualifiers);
    if (modules.size() == 1 && qualifiers.size() == 1) {
        const auto& qualifier  = qualifiers.front();
        const auto module_name = provider_module_name(imports, qualifier);
        std::ostringstream msg;
        msg << kind << " '" << name << "' is imported from module '" << module_name << "' as canonical symbol '"
            << make_canonical_id(module_name, name) << "' and must be referenced as '" << qualifier << "." << name
            << "'";
        return msg.str();
    }

    std::ostringstream msg;
    msg << "ambiguous reference '" << name << "': defined as";
    for (std::size_t i = 0; i < modules.size(); ++i) {
        const auto* const separator = i + 1 == modules.size() ? " and '" : ", '";
        msg << (i == 0 ? " '" : separator) << make_canonical_id(modules[i], name) << "'";
    }
    msg << "; use qualified access to disambiguate";
    return msg.str();
}

std::vector<std::string> type_provider_qualifiers(const ModuleImports& imports, const std::string& name) {
    std::vector<std::string> qualifiers;
    if (const auto it = imports.struct_providers.find(name); it != imports.struct_providers.end()) {
        qualifiers.insert(qualifiers.end(), it->second.begin(), it->second.end());
    }
    if (const auto it = imports.enum_providers.find(name); it != imports.enum_providers.end()) {
        qualifiers.insert(qualifiers.end(), it->second.begin(), it->second.end());
    }
    return qualifiers;
}

std::optional<std::string> explicit_module_name(const ProgramNode& program, ErrorReporter& errors) {
    const ModuleNode* found = nullptr;
    for (const auto& decl : program.declarations) {
        if (const auto* module = std::get_if<ModuleNode>(&decl)) {
            if (found != nullptr) {
                errors.error(module->location, "semantic analysis requires exactly one explicit module declaration");
                continue;
            }
            found = module;
        }
    }

    if (found == nullptr) {
        errors.error(program.location, "semantic analysis requires an explicit module declaration");
        return std::nullopt;
    }
    if (found->name.empty() || found->name == "<error>") {
        errors.error(found->location, "semantic analysis requires a non-empty explicit module declaration");
        return std::nullopt;
    }
    return found->name;
}

const std::unordered_set<std::string>& builtin_types() {
    static const std::unordered_set<std::string> TYPES = {"int",
                                                          "float",
                                                          "duration",
                                                          "bool",
                                                          "string",
                                                          "vec2",
                                                          "vec3",
                                                          "quat",
                                                          "color",
                                                          "entity_id",
                                                          "void",
                                                          "list",
                                                          // Asset opaque ID types (spec 5.1 - dsl-spec-new-features)
                                                          "mesh_id",
                                                          "model_id",
                                                          "texture_id",
                                                          "sound_id",
                                                          "music_id",
                                                          "font_id",
                                                          "material_id",
                                                          // Input handle types (spec 5.1 - dsl-spec-new-features)
                                                          "InputButton",
                                                          "InputAxis"};
    return TYPES;
}

TypeKind type_kind_from_name(const std::string& name) {
    if (name == "int") {
        return TypeKind::Int;
    }
    if (name == "float") {
        return TypeKind::Float;
    }
    if (name == "duration") {
        return TypeKind::Duration;
    }
    if (name == "bool") {
        return TypeKind::Bool;
    }
    if (name == "string") {
        return TypeKind::String;
    }
    if (name == "vec2") {
        return TypeKind::Vec2;
    }
    if (name == "vec3") {
        return TypeKind::Vec3;
    }
    if (name == "quat") {
        return TypeKind::Quat;
    }
    if (name == "color") {
        return TypeKind::Color;
    }
    if (name == "entity_id") {
        return TypeKind::EntityId;
    }
    if (name == "void") {
        return TypeKind::Void;
    }
    // Asset opaque ID types
    if (name == "mesh_id") {
        return TypeKind::MeshId;
    }
    if (name == "model_id") {
        return TypeKind::ModelId;
    }
    if (name == "texture_id") {
        return TypeKind::TextureId;
    }
    if (name == "sound_id") {
        return TypeKind::SoundId;
    }
    if (name == "music_id") {
        return TypeKind::MusicId;
    }
    if (name == "font_id") {
        return TypeKind::FontId;
    }
    if (name == "material_id") {
        return TypeKind::MaterialId;
    }
    // Input handle types
    if (name == "InputButton") {
        return TypeKind::InputButton;
    }
    if (name == "InputAxis") {
        return TypeKind::InputAxis;
    }
    return TypeKind::Unknown;
}

// Every row in lookup_vector_binary_op_result's table results in Vec2, Vec3, or Color.
TypeInfo vector_result_type_info(TypeKind kind) {
    if (kind == TypeKind::Vec2) {
        return make_vec2_type();
    }
    if (kind == TypeKind::Vec3) {
        return make_vec3_type();
    }
    return make_color_type();
}

/// Map AssetKind → TypeKind for the resulting opaque ID
TypeKind asset_kind_to_type_kind(AssetKind ak) {
    switch (ak) {
        case AssetKind::Mesh:
            return TypeKind::MeshId;
        case AssetKind::Model:
            return TypeKind::ModelId;
        case AssetKind::Texture:
            return TypeKind::TextureId;
        case AssetKind::Sound:
            return TypeKind::SoundId;
        case AssetKind::Music:
            return TypeKind::MusicId;
        case AssetKind::Font:
            return TypeKind::FontId;
        case AssetKind::Material:
            return TypeKind::MaterialId;
    }
    return TypeKind::Unknown;
}

template <typename FieldContainer>
TypeInfo find_field_type_in(const FieldContainer& fields, const std::string& member) {
    for (const auto& field : fields) {
        if (field.name == member) {
            return field.type;
        }
    }
    return make_unknown_type();
}

template <typename FieldContainer>
const ResolvedField* find_field_in(const FieldContainer& fields, const std::string& member) {
    const auto found = std::ranges::find_if(fields, [&member](const auto& field) { return field.name == member; });
    return found == fields.end() ? nullptr : &*found;
}

bool same_type(const TypeInfo& lhs, const TypeInfo& rhs) {
    if (lhs.kind != rhs.kind) {
        return false;
    }
    if ((lhs.kind == TypeKind::Struct || lhs.kind == TypeKind::Enum || lhs.kind == TypeKind::StateSlot) &&
        lhs.symbol_id.has_value() && rhs.symbol_id.has_value()) {
        return *lhs.symbol_id == *rhs.symbol_id;
    }
    if (lhs.kind == TypeKind::List && lhs.element != nullptr && rhs.element != nullptr) {
        return same_type(*lhs.element, *rhs.element);
    }
    return true;
}

struct NumericConstant {
    TypeKind kind = TypeKind::Unknown;
    long double value{};
    Duration duration{};  // exact value when `kind` is Duration
};

std::optional<NumericConstant> numeric_literal(const LiteralExpr& literal, bool total_int) {
    try {
        if (literal.kind == LiteralExpr::Kind::Int) {
            const auto value =
                total_int
                    ? static_cast<long double>(static_cast<int>(static_cast<std::uint32_t>(std::stoull(literal.value))))
                    : std::stold(literal.value);
            return NumericConstant{.kind = TypeKind::Int, .value = value};
        }
        if (literal.kind == LiteralExpr::Kind::Float) {
            return NumericConstant{.kind = TypeKind::Float, .value = std::stold(literal.value)};
        }
        if (literal.kind == LiteralExpr::Kind::Duration) {
            const auto units = duration_literal_units(literal.value);
            return units.has_value() ? std::optional{NumericConstant{.kind     = TypeKind::Duration,
                                                                     .value    = static_cast<long double>(*units),
                                                                     .duration = Duration{*units}}}
                                     : std::nullopt;
        }
    } catch (...) {
        return std::nullopt;
    }
    return std::nullopt;
}

std::optional<int> evaluate_integer_binary(std::string_view op, int left, int right) {
    if (op == "+") {
        return num::add(left, right);
    }
    if (op == "-") {
        return num::sub(left, right);
    }
    if (op == "*") {
        return num::mul(left, right);
    }
    if (op == "/") {
        return num::div(left, right);
    }
    if (op == "%") {
        return num::mod(left, right);
    }
    return std::nullopt;
}
NumericConstant duration_constant(Duration value) {
    return NumericConstant{.kind = TypeKind::Duration, .value = static_cast<long double>(value.units), .duration = value};
}

std::optional<DurationOperand> duration_operand(const NumericConstant& constant) {
    if (constant.kind == TypeKind::Duration) {
        return constant.duration;
    }
    if (constant.kind == TypeKind::Int) {
        return static_cast<std::int64_t>(constant.value);
    }
    return std::nullopt;
}

// Folds a binary operator with a duration operand exactly; nullopt for an operator durations don't have.
std::optional<NumericConstant> evaluate_duration_binary(std::string_view op, NumericConstant left, NumericConstant right) {
    const auto a      = duration_operand(left);
    const auto b      = duration_operand(right);
    const auto result = a.has_value() && b.has_value() ? apply_duration_operator(op, *a, *b) : std::nullopt;
    if (!result.has_value()) {
        return std::nullopt;
    }
    if (const auto* duration = std::get_if<Duration>(&*result)) {
        return duration_constant(*duration);
    }
    return NumericConstant{.kind = TypeKind::Float, .value = std::get<float>(*result)};
}

std::optional<NumericConstant> evaluate_numeric_binary(const BinaryExpr& binary,
                                                       NumericConstant left,
                                                       NumericConstant right,
                                                       bool total_int) {
    if (left.kind == TypeKind::Duration || right.kind == TypeKind::Duration) {
        return evaluate_duration_binary(binary.op, left, right);
    }
    const auto result_kind =
        left.kind == TypeKind::Float || right.kind == TypeKind::Float ? TypeKind::Float : TypeKind::Int;
    if (total_int && result_kind == TypeKind::Int) {
        const auto value =
            evaluate_integer_binary(binary.op, static_cast<int>(left.value), static_cast<int>(right.value));
        return value.has_value()
                   ? std::optional{NumericConstant{.kind = TypeKind::Int, .value = static_cast<long double>(*value)}}
                   : std::nullopt;
    }
    if (binary.op == "+") {
        return NumericConstant{.kind = result_kind, .value = left.value + right.value};
    }
    if (binary.op == "-") {
        return NumericConstant{.kind = result_kind, .value = left.value - right.value};
    }
    if (binary.op == "*") {
        return NumericConstant{.kind = result_kind, .value = left.value * right.value};
    }
    if (binary.op == "/" && right.value != 0.0L) {
        const auto quotient = left.value / right.value;
        return NumericConstant{.kind  = result_kind,
                               .value = result_kind == TypeKind::Int ? std::trunc(quotient) : quotient};
    }
    if (binary.op == "%" && result_kind == TypeKind::Int && right.value != 0.0L) {
        return NumericConstant{.kind = TypeKind::Int, .value = std::fmod(left.value, right.value)};
    }
    return std::nullopt;
}

std::optional<NumericConstant> evaluate_numeric_constant(
    const ExprNode& expr,
    const std::unordered_map<std::string, const ExprNode*>& constants,
    std::unordered_set<std::string>& evaluating,
    bool total_int = false) {
    if (const auto* literal = std::get_if<LiteralExpr>(&expr.expr)) {
        return numeric_literal(*literal, total_int);
    }
    if (const auto* ident = std::get_if<IdentExpr>(&expr.expr)) {
        const auto found = constants.find(ident->name);
        if (found == constants.end() || !evaluating.insert(ident->name).second) {
            return std::nullopt;
        }
        auto value = evaluate_numeric_constant(*found->second, constants, evaluating, total_int);
        evaluating.erase(ident->name);
        return value;
    }
    if (const auto* unary = std::get_if<UnaryExpr>(&expr.expr)) {
        auto operand = evaluate_numeric_constant(*unary->operand, constants, evaluating, total_int);
        if (!operand.has_value() || unary->op != "-") {
            return std::nullopt;
        }
        if (operand->kind == TypeKind::Duration) {
            return duration_constant(-operand->duration);
        }
        operand->value = total_int && operand->kind == TypeKind::Int
                             ? static_cast<long double>(num::neg(static_cast<int>(operand->value)))
                             : -operand->value;
        return operand;
    }
    const auto* binary = std::get_if<BinaryExpr>(&expr.expr);
    if (binary == nullptr) {
        return std::nullopt;
    }
    auto left  = evaluate_numeric_constant(*binary->left, constants, evaluating, total_int);
    auto right = evaluate_numeric_constant(*binary->right, constants, evaluating, total_int);
    if (!left.has_value() || !right.has_value()) {
        return std::nullopt;
    }
    return evaluate_numeric_binary(*binary, *left, *right, total_int);
}

TypeInfo make_resolved_user_type(TypeKind kind, const SymbolId& symbol, std::string display_name = {}) {
    TypeInfo ti;
    ti.kind      = kind;
    ti.name      = display_name.empty() ? make_canonical_id(symbol) : std::move(display_name);
    ti.symbol_id = symbol;
    return ti;
}

std::string type_display_name(const TypeInfo& type) {
    if (type.kind == TypeKind::List && type.element != nullptr) {
        return "list[" + type_display_name(*type.element) + "]";
    }
    if (type.symbol_id.has_value()) {
        return type.symbol_id->local_name;
    }
    return type.name;
}

// A struct value fits only a place of the same struct; unknown types are not judged.
bool struct_types_mismatch(const TypeInfo& place, const TypeInfo& value) {
    if (place.kind == TypeKind::Unknown || value.kind == TypeKind::Unknown) {
        return false;
    }
    if (place.kind != TypeKind::Struct && value.kind != TypeKind::Struct) {
        return false;
    }
    if (place.kind != value.kind) {
        return true;
    }
    return place.symbol_id.has_value() && value.symbol_id.has_value() && *place.symbol_id != *value.symbol_id;
}

template <typename ResolvedDecl>
SymbolId resolved_decl_symbol(const ResolvedDecl& decl,
                              SymbolKind kind,
                              const std::string& fallback_module,
                              const std::string& fallback_name) {
    if (decl.symbol_id.has_value()) {
        return *decl.symbol_id;
    }
    const std::string module_name = decl.module_name.empty() ? fallback_module : decl.module_name;
    const std::string local_name  = decl.name.empty() ? fallback_name : decl.name;
    return make_symbol_id(kind, module_name, local_name);
}

/// Collect the dotted identifier chain of a member expression, outermost
/// member last (e.g. `inp.Key.A` → ["inp", "Key", "A"]). Returns nullopt when
/// the chain head is not a plain identifier (runtime member access).
std::optional<std::vector<std::string>> member_chain_segments(const MemberExpr& member) {
    std::vector<std::string> segments;
    segments.push_back(member.member);
    const ExprNode* cursor = member.object.get();
    while (cursor != nullptr) {
        if (const auto* inner = std::get_if<MemberExpr>(&cursor->expr)) {
            segments.push_back(inner->member);
            cursor = inner->object.get();
            continue;
        }
        if (const auto* ident = std::get_if<IdentExpr>(&cursor->expr)) {
            segments.push_back(ident->name);
            std::ranges::reverse(segments);
            return segments;
        }
        return std::nullopt;
    }
    return std::nullopt;
}

// `segments[begin..end)` joined with dots.
std::string join_segments(const std::vector<std::string>& segments, std::size_t begin, std::size_t end) {
    std::string joined;
    for (auto index = begin; index < end; ++index) {
        if (!joined.empty()) {
            joined += '.';
        }
        joined += segments[index];
    }
    return joined;
}

/// Split a dotted source reference ("phys.Body") into resolver segments.
std::vector<std::string> dotted_segments(const std::string& ref) {
    std::vector<std::string> segments;
    std::size_t start = 0;
    for (auto dot = ref.find('.'); dot != std::string::npos; dot = ref.find('.', start)) {
        segments.push_back(ref.substr(start, dot - start));
        start = dot + 1;
    }
    segments.push_back(ref.substr(start));
    return segments;
}

/// Dotted identifier chain of a callee expression: a bare identifier or a
/// member chain with an identifier head. Nullopt for computed callees.
std::optional<std::vector<std::string>> callee_chain_segments(const ExprNode& callee) {
    if (const auto* ident = std::get_if<IdentExpr>(&callee.expr)) {
        return std::vector<std::string>{ident->name};
    }
    if (const auto* member = std::get_if<MemberExpr>(&callee.expr)) {
        return member_chain_segments(*member);
    }
    return std::nullopt;
}

bool expr_contains_self(const ExprNode& expr);
std::unique_ptr<ExprNode> clone_expr(const ExprNode& expr);
FieldAssignment clone_field_assignment(const FieldAssignment& assignment);
TemplateArguments clone_template_arguments(const TemplateArguments& arguments);
ArchetypeTraitEntry clone_archetype_trait_entry(const ArchetypeTraitEntry& entry);
std::vector<ArchetypeTraitEntry> clone_archetype_trait_entries(const std::vector<ArchetypeTraitEntry>& entries);
ChildOverrideNode clone_child_override_node(const ChildOverrideNode& node);
std::vector<ChildOverrideNode> clone_child_override_nodes(const std::vector<ChildOverrideNode>& nodes);
ChildArchetypeNode clone_child_archetype_node(const ChildArchetypeNode& node);
std::vector<ChildArchetypeNode> clone_child_archetype_nodes(const std::vector<ChildArchetypeNode>& nodes);

bool expr_contains_self(const ExprNode& expr) {
    bool found = false;
    visit_expression(expr, [&found](const ExprNode& node) { found |= std::holds_alternative<SelfExpr>(node.expr); });
    return found;
}

// Records what an arithmetic operator's operand types prove. Some passes type an expression without
// its full scope; their Unknown operands never undo what another pass proved.
void mark_operands(ArithmeticOperands& operands, const TypeInfo& left, const TypeInfo& right) {
    if (left.kind == TypeKind::Unknown || right.kind == TypeKind::Unknown) {
        return;
    }
    const bool duration  = left.kind == TypeKind::Duration || right.kind == TypeKind::Duration;
    const bool left_int  = !duration && left.kind == TypeKind::Int;
    const bool right_int = !duration && right.kind == TypeKind::Int;
    if (left_int && right_int) {
        operands = ArithmeticOperands::Int;
    } else if (left_int) {
        operands = ArithmeticOperands::IntFloat;
    } else if (right_int) {
        operands = ArithmeticOperands::FloatInt;
    } else {
        operands = ArithmeticOperands::Other;
    }
}

// `<phase>.delta` is the step as a duration, `<phase>.dt` the same step in float seconds.
TypeInfo phase_step_type(std::string_view member) {
    return member == "delta" ? make_duration_type() : make_float_type();
}

bool is_duration_conversion(std::string_view name) {
    return name == "duration" || name == "seconds";
}

// The source spelling of a simple operand, for a diagnostic's suggested rewrite; empty otherwise.
std::string operand_spelling(const ExprNode& expr) {
    if (const auto* literal = std::get_if<LiteralExpr>(&expr.expr)) {
        return literal->value;
    }
    if (const auto* unary = std::get_if<UnaryExpr>(&expr.expr); unary != nullptr && unary->op == "-") {
        const auto operand = operand_spelling(*unary->operand);
        return operand.empty() ? std::string{} : "-" + operand;
    }
    return dotted_name_of(expr);
}

std::string spelled_or(const ExprNode& expr, std::string_view placeholder) {
    auto spelling = operand_spelling(expr);
    return spelling.empty() ? std::string(placeholder) : spelling;
}

// How to write a non-duration `value` where a duration is expected.
std::string duration_hint(const ExprNode& value) {
    const auto* negated = std::get_if<UnaryExpr>(&value.expr);
    const auto& inner   = negated != nullptr && negated->op == "-" ? *negated->operand : value;
    if (const auto* literal = std::get_if<LiteralExpr>(&inner.expr);
        literal != nullptr && (literal->kind == LiteralExpr::Kind::Int || literal->kind == LiteralExpr::Kind::Float)) {
        return "write `" + operand_spelling(value) + "s`";
    }
    if (const auto* member = std::get_if<MemberExpr>(&value.expr); member != nullptr && member->member == "dt") {
        const auto object = operand_spelling(*member->object);
        if (!object.empty()) {
            return "write `" + object + ".delta`";
        }
    }
    return "write a duration literal such as `1s`, or convert seconds with `duration(" + spelled_or(value, "x") +
           ")`";
}

RelationTestExpr clone_relation_test(const RelationTestExpr& test) {
    const auto end = [](const std::unique_ptr<ExprNode>& node) { return node != nullptr ? clone_expr(*node) : nullptr; };
    return RelationTestExpr{.relation_name = test.relation_name,
                            .relation      = test.relation,
                            .from          = end(test.from),
                            .to            = end(test.to),
                            .location      = test.location};
}

// Exhaustive per-ExprNode-kind dispatch; one branch per alternative.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
std::unique_ptr<ExprNode> clone_expr(const ExprNode& expr) {
    return std::visit(
        [&expr](const auto& e) -> std::unique_ptr<ExprNode> {
            using E = std::decay_t<decltype(e)>;
            if constexpr (std::is_same_v<E, LiteralExpr> || std::is_same_v<E, IdentExpr> ||
                          std::is_same_v<E, SelfExpr>) {
                return std::make_unique<ExprNode>(ExprNode::Variant{e}, expr.location);
            } else if constexpr (std::is_same_v<E, UnaryExpr>) {
                UnaryExpr copy{.op             = e.op,
                               .operand        = clone_expr(*e.operand),
                               .location       = e.location,
                               .operands       = e.operands};
                return std::make_unique<ExprNode>(ExprNode::Variant{std::move(copy)}, expr.location);
            } else if constexpr (std::is_same_v<E, BinaryExpr>) {
                BinaryExpr copy{.op             = e.op,
                                .left           = clone_expr(*e.left),
                                .right          = clone_expr(*e.right),
                                .location       = e.location,
                                .operands       = e.operands};
                return std::make_unique<ExprNode>(ExprNode::Variant{std::move(copy)}, expr.location);
            } else if constexpr (std::is_same_v<E, CallExpr>) {
                CallExpr copy;
                copy.callee             = clone_expr(*e.callee);
                copy.resolved_callee_id = e.resolved_callee_id;
                copy.resolved_struct_id = e.resolved_struct_id;
                copy.arg_names          = e.arg_names;
                copy.location           = e.location;
                copy.args.reserve(e.args.size());
                for (const auto& arg : e.args) {
                    copy.args.push_back(clone_expr(*arg));
                }
                return std::make_unique<ExprNode>(ExprNode::Variant{std::move(copy)}, expr.location);
            } else if constexpr (std::is_same_v<E, MemberExpr>) {
                MemberExpr copy{.object               = clone_expr(*e.object),
                                .member               = e.member,
                                .resolved_enum_member = e.resolved_enum_member,
                                .location             = e.location,
                                .resolved_entity_id   = e.resolved_entity_id,
                                .resolved_const_id    = e.resolved_const_id,
                                .resolved_phase_dt    = e.resolved_phase_dt,
                                .resolved_asset_id    = e.resolved_asset_id,
                                .resolved_asset_type  = e.resolved_asset_type,
                                .resolved_input_id    = e.resolved_input_id,
                                .resolved_input_type  = e.resolved_input_type};
                return std::make_unique<ExprNode>(ExprNode::Variant{std::move(copy)}, expr.location);
            } else if constexpr (std::is_same_v<E, TraitAccessExpr>) {
                TraitAccessExpr copy{.object             = clone_expr(*e.object),
                                     .trait_name         = e.trait_name,
                                     .location           = e.location,
                                     .resolved_trait_id  = e.resolved_trait_id,
                                     .resolved_entity_id = e.resolved_entity_id,
                                     .pair_binding_index = e.pair_binding_index,
                                     .link_target        = e.link_target,
                                     .link_holder        = e.link_holder,
                                     .link_field         = e.link_field,
                                     .cell               = e.cell,
                                     .cell_keys          = {},
                                     .short_form         = e.short_form,
                                     .carrier_self       = e.carrier_self};
                for (const auto& key : e.cell_keys) {
                    copy.cell_keys.push_back(clone_expr(*key));
                }
                return std::make_unique<ExprNode>(ExprNode::Variant{std::move(copy)}, expr.location);
            } else if constexpr (std::is_same_v<E, MatchExpr>) {
                MatchExpr copy;
                copy.subject  = clone_expr(*e.subject);
                copy.location = e.location;
                copy.arms.reserve(e.arms.size());
                for (const auto& arm : e.arms) {
                    copy.arms.push_back(MatchArm{
                        .pattern = clone_expr(*arm.pattern), .body = clone_expr(*arm.body), .location = arm.location});
                }
                return std::make_unique<ExprNode>(ExprNode::Variant{std::move(copy)}, expr.location);
            } else if constexpr (std::is_same_v<E, IfExpr>) {
                IfExpr copy{.condition = clone_expr(*e.condition),
                            .then_expr = clone_expr(*e.then_expr),
                            .else_expr = clone_expr(*e.else_expr),
                            .location  = e.location};
                return std::make_unique<ExprNode>(ExprNode::Variant{std::move(copy)}, expr.location);
            } else if constexpr (std::is_same_v<E, ListExpr>) {
                ListExpr copy;
                copy.location = e.location;
                copy.elements.reserve(e.elements.size());
                for (const auto& element : e.elements) {
                    copy.elements.push_back(clone_expr(*element));
                }
                return std::make_unique<ExprNode>(ExprNode::Variant{std::move(copy)}, expr.location);
            } else if constexpr (std::is_same_v<E, SpawnExpr>) {
                SpawnExpr copy{.template_name   = e.template_name,
                               .overrides       = clone_archetype_trait_entries(e.overrides),
                               .child_overrides = clone_child_override_nodes(e.child_overrides),
                               .location        = e.location};
                copy.arguments = clone_template_arguments(e.arguments);
                return std::make_unique<ExprNode>(ExprNode::Variant{std::move(copy)}, expr.location);
            } else if constexpr (std::is_same_v<E, QueryCallExpr>) {
                QueryCallExpr copy;
                copy.callee   = clone_expr(*e.callee);
                copy.filters  = e.filters;
                copy.location = e.location;
                copy.named_args.reserve(e.named_args.size());
                for (const auto& arg : e.named_args) {
                    copy.named_args.push_back(clone_field_assignment(arg));
                }
                return std::make_unique<ExprNode>(ExprNode::Variant{std::move(copy)}, expr.location);
            } else if constexpr (std::is_same_v<E, RelationTestExpr>) {
                return std::make_unique<ExprNode>(ExprNode::Variant{clone_relation_test(e)}, expr.location);
            }
        },
        expr.expr);
}

FieldAssignment clone_field_assignment(const FieldAssignment& assignment) {
    return FieldAssignment{
        .name = assignment.name, .value = clone_expr(*assignment.value), .location = assignment.location};
}

TemplateArguments clone_template_arguments(const TemplateArguments& arguments) {
    TemplateArguments copy;
    copy.has_parentheses = arguments.has_parentheses;
    copy.bindings        = arguments.bindings;
    copy.bound           = arguments.bound;
    for (const auto& argument : arguments.values) {
        copy.values.push_back(clone_field_assignment(argument));
    }
    return copy;
}

ArchetypeTraitEntry clone_archetype_trait_entry(const ArchetypeTraitEntry& entry) {
    ArchetypeTraitEntry copy;
    copy.trait_name        = entry.trait_name;
    copy.resolved_trait_id = entry.resolved_trait_id;
    copy.location          = entry.location;
    copy.assignments.reserve(entry.assignments.size());
    for (const auto& assignment : entry.assignments) {
        copy.assignments.push_back(clone_field_assignment(assignment));
    }
    return copy;
}

std::vector<ArchetypeTraitEntry> clone_archetype_trait_entries(const std::vector<ArchetypeTraitEntry>& entries) {
    std::vector<ArchetypeTraitEntry> copy;
    copy.reserve(entries.size());
    for (const auto& entry : entries) {
        copy.push_back(clone_archetype_trait_entry(entry));
    }
    return copy;
}

ChildOverrideNode clone_child_override_node(const ChildOverrideNode& node) {
    ChildOverrideNode copy;
    copy.role     = node.role;
    copy.location = node.location;
    copy.traits   = clone_archetype_trait_entries(node.traits);
    copy.children = clone_child_override_nodes(node.children);
    return copy;
}

std::vector<ChildOverrideNode> clone_child_override_nodes(const std::vector<ChildOverrideNode>& nodes) {
    std::vector<ChildOverrideNode> copy;
    copy.reserve(nodes.size());
    for (const auto& node : nodes) {
        copy.push_back(clone_child_override_node(node));
    }
    return copy;
}

ChildArchetypeNode clone_child_archetype_node(const ChildArchetypeNode& node) {
    ChildArchetypeNode copy;
    copy.role            = node.role;
    copy.template_ref    = node.template_ref;
    copy.location        = node.location;
    copy.body_entries    = node.body_entries;
    for (const auto& use : node.template_uses) {
        copy.template_uses.push_back({.template_name = use.template_name,
                                      .resolved_template_id = use.resolved_template_id,
                                      .location = use.location,
                                      .arguments = clone_template_arguments(use.arguments)});
    }
    copy.arguments = clone_template_arguments(node.arguments);
    copy.traits          = clone_archetype_trait_entries(node.traits);
    copy.children        = clone_child_archetype_nodes(node.children);
    copy.child_overrides = clone_child_override_nodes(node.child_overrides);
    return copy;
}

std::vector<ChildArchetypeNode> clone_child_archetype_nodes(const std::vector<ChildArchetypeNode>& nodes) {
    std::vector<ChildArchetypeNode> copy;
    copy.reserve(nodes.size());
    for (const auto& node : nodes) {
        copy.push_back(clone_child_archetype_node(node));
    }
    return copy;
}

// ── Hierarchical merge helpers (dsl-hierarchical-entity-templates) ──────────

// Merge one trait entry into a flattened trait list: new traits append, existing
// traits merge field-by-field with later assignments overriding earlier ones.
bool same_trait_entry_identity(const ArchetypeTraitEntry& lhs, const ArchetypeTraitEntry& rhs) {
    if (lhs.resolved_trait_id.has_value() && rhs.resolved_trait_id.has_value()) {
        return *lhs.resolved_trait_id == *rhs.resolved_trait_id;
    }
    return lhs.trait_name == rhs.trait_name;
}

std::optional<SymbolId> state_of_entry(const ArchetypeTraitEntry& entry) {
    return entry.resolved_trait_id.and_then(state_of_variant_trait);
}

void merge_trait_entry_into(std::vector<ArchetypeTraitEntry>& merged, const ArchetypeTraitEntry& entry) {
    const auto state = state_of_entry(entry);
    auto existing    = std::ranges::find_if(merged, [&](const auto& candidate) {
        return same_trait_entry_identity(candidate, entry) || (state.has_value() && state == state_of_entry(candidate));
    });
    if (existing == merged.end()) {
        merged.push_back(clone_archetype_trait_entry(entry));
        return;
    }
    if (!same_trait_entry_identity(*existing, entry)) {
        *existing = clone_archetype_trait_entry(entry);
        return;
    }

    for (const auto& assignment : entry.assignments) {
        auto field = std::ranges::find_if(
            existing->assignments, [&assignment](const auto& candidate) { return candidate.name == assignment.name; });
        if (field == existing->assignments.end()) {
            existing->assignments.push_back(clone_field_assignment(assignment));
        } else {
            *field = clone_field_assignment(assignment);
        }
    }
}

// Flattened archetypes carry both merged traits and recursively flattened
// child trees (dsl-hierarchical-entity-templates D2).
struct FlattenedArchetype {
    std::vector<ArchetypeTraitEntry> traits;
    std::vector<ChildArchetypeNode> children;
    std::vector<InitializerSlot> initializers;
};

FlattenedArchetype clone_flattened(const FlattenedArchetype& flattened) {
    return FlattenedArchetype{.traits       = clone_archetype_trait_entries(flattened.traits),
                              .children     = clone_child_archetype_nodes(flattened.children),
                              .initializers = flattened.initializers};
}

// Splice one template application's slots onto the applying scope's slot list.
// The applied archetype numbers its slots from zero, so everything it carries
// shifts up by however many slots the applying scope already owns; explicit
// arguments are written in the applying scope and keep their numbering.
void bind_application(FlattenedArchetype& used,
                      const TemplateArguments& arguments,
                      std::vector<InitializerSlot>& slots) {
    const auto offset  = slots.size();
    auto offset_traits = [offset](auto& traits) {
        for (auto& trait : traits) {
            for (auto& assignment : trait.assignments) {
                offset_initializer_slots(*assignment.value, offset);
            }
        }
    };
    auto offset_children = [&offset_traits](this auto&& self, auto& children) -> void {
        for (auto& child : children) {
            offset_traits(child.traits);
            self(child.children);
        }
    };
    offset_traits(used.traits);
    offset_children(used.children);
    for (const auto& binding : arguments.bindings) {
        auto value = clone_expr(*binding.value);
        if (binding.is_default) {
            offset_initializer_slots(*value, offset);
        }
        slots.push_back({.index = binding.index + offset, .type = binding.type, .value = std::move(value)});
    }
    for (const auto& slot : used.initializers) {
        if (slot.value == nullptr) {
            continue;
        }
        auto value = clone_expr(*slot.value);
        offset_initializer_slots(*value, offset);
        slots.push_back({.index = slot.index + offset, .type = slot.type, .value = std::move(value)});
    }
}

// Merge one flattened child node into a flattened child list, keyed by role.
// Same-role children merge traits field-by-field and children recursively.
void merge_child_archetype_into(std::vector<ChildArchetypeNode>& merged, const ChildArchetypeNode& child) {
    auto existing =
        std::ranges::find_if(merged, [&child](const auto& candidate) { return candidate.role == child.role; });
    if (existing == merged.end()) {
        merged.push_back(clone_child_archetype_node(child));
        return;
    }

    for (const auto& trait : child.traits) {
        merge_trait_entry_into(existing->traits, trait);
    }
    for (const auto& grandchild : child.children) {
        merge_child_archetype_into(existing->children, grandchild);
    }
}

// Apply a child override tree onto flattened children. Unknown roles are
// skipped here; validation reports them separately.
void apply_child_overrides_onto(std::vector<ChildArchetypeNode>& children,
                                const std::vector<ChildOverrideNode>& overrides) {
    for (const auto& override_node : overrides) {
        auto target = std::ranges::find_if(
            children, [&override_node](const auto& candidate) { return candidate.role == override_node.role; });
        if (target == children.end()) {
            continue;
        }
        for (const auto& trait : override_node.traits) {
            merge_trait_entry_into(target->traits, trait);
        }
        apply_child_overrides_onto(target->children, override_node.children);
    }
}

// ── std.text.format helpers ────────────────────────────────────────────────────

struct FormatStringAnalysis {
    int automatic_count  = 0;
    int manual_max_index = -1;
    bool has_automatic   = false;
    bool has_manual      = false;
};

bool analyze_format_field(const std::string& content, FormatStringAnalysis& result, std::string& error_msg) {
    if (content.empty() || content[0] == ':') {
        result.has_automatic = true;
        result.automatic_count++;
    } else if (std::isdigit(static_cast<unsigned char>(content[0])) != 0) {
        result.has_manual         = true;
        const size_t colon_pos    = content.find(':');
        const std::string idx_str = content.substr(0, colon_pos == std::string::npos ? content.size() : colon_pos);
        try {
            const int idx = std::stoi(idx_str);
            if (idx < 0) {
                error_msg = "malformed format string: negative placeholder index";
                return false;
            }
            result.manual_max_index = std::max(result.manual_max_index, idx);
        } catch (...) {
            error_msg = "malformed format string: invalid placeholder index";
            return false;
        }
    } else {
        error_msg = "malformed format string: invalid replacement field content";
        return false;
    }
    if (result.has_automatic && result.has_manual) {
        error_msg = "format string mixes automatic and manual positional placeholders";
        return false;
    }
    return true;
}

bool analyze_format_string(const std::string& fmt, FormatStringAnalysis& result, std::string& error_msg) {
    size_t i = 0;
    while (i < fmt.size()) {
        const char c = fmt[i];
        if (c == '{') {
            if (i + 1 < fmt.size() && fmt[i + 1] == '{') {
                i += 2;
                continue;
            }
            size_t j = i + 1;
            while (j < fmt.size() && fmt[j] != '}') {
                j++;
            }
            if (j >= fmt.size()) {
                error_msg = "malformed format string: unclosed '{'";
                return false;
            }
            const std::string content = fmt.substr(i + 1, j - i - 1);
            if (!analyze_format_field(content, result, error_msg)) {
                return false;
            }
            i = j + 1;
        } else if (c == '}') {
            if (i + 1 < fmt.size() && fmt[i + 1] == '}') {
                i += 2;
                continue;
            }
            error_msg = "malformed format string: unmatched '}'";
            return false;
        } else {
            i++;
        }
    }
    return true;
}

bool is_format_supported_type(TypeKind kind) {
    switch (kind) {
        case TypeKind::Int:
        case TypeKind::Float:
        case TypeKind::Bool:
        case TypeKind::String:
        case TypeKind::EntityId:
        case TypeKind::MeshId:
        case TypeKind::ModelId:
        case TypeKind::TextureId:
        case TypeKind::SoundId:
        case TypeKind::MusicId:
        case TypeKind::FontId:
        case TypeKind::MaterialId:
        case TypeKind::InputButton:
        case TypeKind::InputAxis:
            return true;
        default:
            return false;
    }
}

const std::vector<ChildOverrideNode> kNoChildOverrides;

// The default font loads with the window, after every constant has its value.
bool measures_text(const SymbolId& symbol) {
    return symbol.kind == SymbolKind::Func && symbol.module.name == "std.ui" && symbol.local_name == "text_size";
}

// Nothing acts on `window` or `assets`: the host resizes the window between activations, and an
// asset never changes, but its first read fills a cache that only the main thread may touch.
std::optional<std::unordered_set<std::string>> ui_effect_summary(const SymbolId& symbol) {
    if (measures_text(symbol)) {
        return std::unordered_set<std::string>{};
    }
    if (symbol.local_name == "window_size") {
        return std::unordered_set<std::string>{"window"};
    }
    if (symbol.local_name == "texture_size") {
        return std::unordered_set<std::string>{"assets"};
    }
    return std::nullopt;
}

std::optional<std::unordered_set<std::string>> known_stdlib_effect_summary(const SymbolId& symbol) {
    if (symbol.kind != SymbolKind::Func) {
        return std::nullopt;
    }

    const auto& module = symbol.module.name;
    // A texture read sees only an asset, which never changes.
    if (module == "std.math" || module.starts_with("std.math.") || module == "std.random" ||
        module == kTexturesModule) {
        return std::unordered_set<std::string>{};
    }
    if (module == "std.input") {
        return std::unordered_set<std::string>{"input"};
    }
    if (module.starts_with("std.camera.") || module == "std.render" || module.starts_with("std.render.")) {
        return std::unordered_set<std::string>{"graphics"};
    }
    if (module == "std.editor") {
        return std::unordered_set<std::string>{"editor"};
    }
    if (module == "std.app") {
        return std::unordered_set<std::string>{"app"};
    }
    if (module == "std.ui") {
        return ui_effect_summary(symbol);
    }
    // The order of two live entities never changes.
    if (module == "std.core" && symbol.local_name == "older") {
        return std::unordered_set<std::string>{};
    }
    // Collider queries read only their bindings, which the contract records.
    if (module == kPhysicsVolumeModule &&
        (symbol.local_name == "sweep" || symbol.local_name == "touching" || symbol.local_name == "push_out")) {
        return std::unordered_set<std::string>{};
    }
    if (module == "std.physics" || module.starts_with("std.physics.")) {
        return std::unordered_set<std::string>{"physics"};
    }
    if (stdlib_module_observes_world(module)) {
        return std::unordered_set<std::string>{"world"};
    }
    return std::nullopt;
}

}  // namespace

const std::unordered_set<std::string>& acting_stdlib_functions() {
    static const std::unordered_set<std::string> acting{
        "std.input.consume",
        "std.input.set_cursor_captured",
        "std.app.request_quit",
        "std.editor.spawn_template",
    };
    return acting;
}

bool stdlib_function_acts(const SymbolId& function) {
    return function.kind == SymbolKind::Func && acting_stdlib_functions().contains(make_canonical_id(function));
}

CallEffects extern_call_effects(const SymbolId& callee, const ResolvedFunc& function) {
    if (!function.effect_summary.has_value()) {
        return {.observes = {"external"}, .acts = {"external"}};
    }
    const auto& domains = *function.effect_summary;
    return {.observes = domains, .acts = stdlib_function_acts(callee) ? domains : std::unordered_set<std::string>{}};
}

// ── ModuleImports::add ──────────────────────────────────────────────────────

static void prepare_import_identities(ImportedSymbols& pub_syms) {
    for (auto& [name, trait] : pub_syms.traits) {
        ensure_symbol_identity(trait, SymbolKind::Trait, pub_syms.module_name, name);
    }
    for (auto& [name, strct] : pub_syms.structs) {
        ensure_symbol_identity(strct, SymbolKind::Struct, pub_syms.module_name, name);
    }
    for (auto& [name, enm] : pub_syms.enums) {
        ensure_symbol_identity(enm, SymbolKind::Enum, pub_syms.module_name, name);
    }
    for (auto& [name, func] : pub_syms.funcs) {
        ensure_symbol_identity(func, SymbolKind::Func, pub_syms.module_name, name);
        if (func.is_extern && !func.effect_summary.has_value()) {
            func.effect_summary = known_stdlib_effect_summary(*func.symbol_id);
        }
    }
    for (auto& [name, tmpl] : pub_syms.templates) {
        const auto symbol = tmpl.symbol_id.value_or(make_symbol_id(SymbolKind::Template, pub_syms.module_name, name));
        tmpl.name         = symbol.local_name;
        tmpl.module_name  = symbol.module.name;
        tmpl.canonical_id = make_canonical_id(symbol);
        tmpl.symbol_id    = symbol;
    }
    for (const auto& name : pub_syms.events) {
        if (!pub_syms.event_symbols.contains(name)) {
            const auto symbol            = make_symbol_id(SymbolKind::Event, pub_syms.module_name, name);
            pub_syms.event_symbols[name] = ImportedEvent{.name         = symbol.local_name,
                                                         .module_name  = symbol.module.name,
                                                         .canonical_id = make_canonical_id(symbol),
                                                         .symbol_id    = symbol};
        }
    }
    for (auto& [name, event] : pub_syms.event_symbols) {
        const auto symbol  = event.symbol_id.value_or(make_symbol_id(SymbolKind::Event, pub_syms.module_name, name));
        event.name         = symbol.local_name;
        event.module_name  = symbol.module.name;
        event.canonical_id = make_canonical_id(symbol);
        event.symbol_id    = symbol;
        pub_syms.events.insert(symbol.local_name);
    }
    for (auto& [name, phase] : pub_syms.phase_symbols) {
        const auto symbol  = phase.symbol_id.value_or(make_symbol_id(SymbolKind::Phase, pub_syms.module_name, name));
        phase.name         = symbol.local_name;
        phase.module_name  = symbol.module.name;
        phase.canonical_id = make_canonical_id(symbol);
        phase.symbol_id    = symbol;
    }
    for (auto& [name, rule] : pub_syms.rules) {
        const auto symbol = rule.symbol_id.value_or(make_symbol_id(SymbolKind::Rule, pub_syms.module_name, name));
        rule.name         = symbol.local_name;
        rule.module_name  = symbol.module.name;
        rule.canonical_id = make_canonical_id(symbol);
        rule.symbol_id    = symbol;
    }
}

void ModuleImports::add(const std::string& qualifier,
                        ImportedSymbols pub_syms,
                        std::unordered_set<std::string> non_pub,
                        std::unordered_set<std::string> non_pub_templates) {
    prepare_import_identities(pub_syms);

    const auto existing = modules.find(qualifier);
    if (existing != modules.end() && existing->second.module_name == pub_syms.module_name) {
        // Idempotent import of the same module source under the same qualifier.
        // This happens for std.core because lifecycle/core symbols are preloaded
        // while authors may still write `use std.core` explicitly.
        modules[qualifier] = std::move(pub_syms);
        if (!non_pub.empty()) {
            non_pub_trait_names[qualifier] = std::move(non_pub);
        }
        if (!non_pub_templates.empty()) {
            non_pub_template_names[qualifier] = std::move(non_pub_templates);
        }
        return;
    }

    // Build global uniqueness providers index
    for (auto& [name, _] : pub_syms.traits) {
        trait_providers[name].push_back(qualifier);
    }
    for (auto& [name, _] : pub_syms.structs) {
        struct_providers[name].push_back(qualifier);
    }
    for (auto& [name, _] : pub_syms.enums) {
        enum_providers[name].push_back(qualifier);
    }
    // Task 4.8: Index func providers for qualified func resolution
    for (auto& [name, _] : pub_syms.funcs) {
        func_providers[name].push_back(qualifier);
    }
    for (const auto& [name, _] : pub_syms.templates) {
        template_providers[name].push_back(qualifier);
    }
    // Index imported event names
    for (const auto& [ev_name, _] : pub_syms.event_symbols) {
        event_providers[ev_name].push_back(qualifier);
    }
    for (const auto& [phase_name, _] : pub_syms.phase_symbols) {
        phase_providers[phase_name].push_back(qualifier);
    }
    // Index imported extern rule names (for after: resolution)
    for (const auto& [rule_name, _] : pub_syms.rules) {
        rule_providers[rule_name].push_back(qualifier);
    }
    // Store non-pub trait names for error diagnostics
    if (!non_pub.empty()) {
        non_pub_trait_names[qualifier] = std::move(non_pub);
    }
    if (!non_pub_templates.empty()) {
        non_pub_template_names[qualifier] = std::move(non_pub_templates);
    }
    // Store the module
    modules[qualifier] = std::move(pub_syms);
}

// ── SemanticAnalyzer ────────────────────────────────────────────────────────

SemanticAnalyzer::SemanticAnalyzer(ErrorReporter& errors)
    : errors_(errors) {}

void SemanticAnalyzer::record_module_imports() {
    auto& recorded = result_.execution_graph.module_imports;
    for (const auto& [qualifier, symbols] : imports_.modules) {
        ModuleImport entry{.module = current_module_id_.name, .imported = symbols.module_name};
        if (entry.imported != entry.module && !std::ranges::contains(recorded, entry)) {
            recorded.push_back(std::move(entry));
        }
    }
    std::ranges::sort(recorded, {}, &ModuleImport::imported);
}

DecoratedProgram SemanticAnalyzer::analyze(ProgramNode& program, const ModuleImports& imports) {
    imports_ = imports;

    result_     = DecoratedProgram{};
    result_.ast = &program;

    current_module_is_stdlib_ = false;
    current_module_name_.clear();
    current_module_id_ = ModuleId{};
    struct_names_.clear();
    enum_names_.clear();
    trait_names_.clear();
    event_names_.clear();
    phase_names_.clear();
    func_names_.clear();
    rule_names_.clear();
    const_initializers_.clear();
    module_scope_symbols_.clear();
    asset_decl_types_.clear();
    call_graph_.clear();
    template_names_.clear();
    entity_names_.clear();
    func_nodes_.clear();
    named_entities_.clear();
    use_names_.clear();
    archetype_traits_.clear();
    archetype_children_.clear();
    template_required_fields_.clear();
    event_structs_.clear();

    auto module_name = explicit_module_name(program, errors_);
    if (!module_name.has_value()) {
        return std::move(result_);
    }

    current_module_id_        = ModuleId{.name = *module_name};
    current_module_name_      = current_module_id_.name;
    current_module_is_stdlib_ = module_name_is_stdlib(current_module_id_.name);
    result_.module_name       = current_module_id_.name;
    result_.source_modules.push_back(ResolvedSourceModule{.module_name = current_module_id_.name, .ast = &program});
    record_module_imports();

    // Phase 1: Collect all type declarations
    synthesize_state_traits(program);
    collect_types(program);

    // Phase 2: Resolve types in fields
    resolve_all_types(program);
    synthesize_lost_markers();
    resolve_trait_references(program);
    resolve_relation_declarations(program);
    extract_cell_domains(program);
    resolve_declaration_const_refs(program);
    order_and_type_constants(program);
    collect_template_parameters(program);

    // Phase 3: Semantic checks
    check_const_strings(program);
    check_func_purity(program);
    check_no_recursion(program);
    check_persist(program);
    // Flattened before rule validation so named field access sees each
    // entity's composed trait set.
    resolve_archetype_entity_values(program);
    validate_template_unit_declarations(program);
    validate_template_applications(program);
    validate_template_use_cycles(program);
    validate_state_archetypes(program);
    flatten_template_compositions(program);
    validate_collider_shapes(program);
    collect_named_entities(program);
    validate_archetype_links(program);
    resolve_named_entity_access(program);
    // After named access: a constant read in a func body resolves only then.
    refine_glsl_portability(program);
    validate_rule_filters(program);
    validate_cell_rules(program);
    validate_where_clauses(program);
    validate_when_clauses(program);
    validate_collider_queries(program);
    validate_phase_declarations(program);
    validate_group_declarations(program);
    synthesize_keep_handlers(program);
    validate_drawing_rules(program);
    validate_external_handler_contracts(program);
    validate_event_usage(program);
    // Its local types are approximate, so argument checks there would misreport.
    reference_arguments_checked_ = false;
    validate_text_format_calls(program);
    reference_arguments_checked_ = true;

    // Phase 3: Dynamic ECS checks (dynamic-ecs-language change)
    validate_template_backed_entity_overrides(program);
    validate_hierarchical_entities(program);
    validate_declared_entity_parents(program);
    validate_spawn_sites(program);
    validate_stmt_contexts(program);
    validate_trait_default_values(program);
    validate_bounded_fields(program);
    validate_trait_dimensions(program);
    validate_trait_modifier_rules(program);

    exclude_lost_link_holders(program);

    // Scheduling reads template trait sets for lifecycle deliveries.
    build_persistence_metadata(program);

    // Phase 4: Build dependency graph
    derive_parameter_reads(program);
    build_dependency_graph(program);
    validate_relation_ends(program);
    validate_relation_test_contexts(program);
    validate_one_ends(program);
    validate_kept_traits(program);

    // Phase 5: Validate after: clauses and cycle detection
    validate_after_clauses(program);

    report_unsupported_persistence_fields(result_, errors_);

    return std::move(result_);
}

// ── Phase 1: Collect Types ──────────────────────────────────────────────────

bool SemanticAnalyzer::declare_module_scope_symbol(SymbolKind kind,
                                                   const std::string& name,
                                                   const SourceLocation& loc) {
    const auto symbol         = make_symbol_id(kind, current_module_id_, name);
    auto [existing, inserted] = module_scope_symbols_.emplace(name, symbol);
    if (inserted) {
        return true;
    }

    errors_.error(loc,
                  "duplicate module-scope declaration '" + name + "' in module '" + current_module_name_ +
                      "': " + symbol_kind_name(kind) + " conflicts with existing " +
                      symbol_kind_name(existing->second.kind) + " declaration");
    return false;
}

void SemanticAnalyzer::validate_state_arrows(const StateNode& state) {
    const bool has_arrows =
        std::ranges::any_of(state.variants, [](const StateVariantNode& variant) { return !variant.exits.empty(); });
    if (!has_arrows) {
        return;
    }
    const auto of_state = "' of state '" + state.name + "'";
    for (const auto& variant : state.variants) {
        if (variant.is_final && !variant.exits.empty()) {
            errors_.error(variant.location, "final variant '" + variant.name + of_state + " can't declare an arrow");
        }
        if (!variant.is_final && variant.exits.empty()) {
            errors_.error(variant.location,
                          "variant '" + variant.name + of_state +
                              " has no arrow; declare its exits with `->` or mark it `final`");
        }
        std::unordered_set<std::string> seen;
        for (const auto& exit : variant.exits) {
            if (exit.variant == variant.name) {
                errors_.error(variant.location, "variant '" + variant.name + of_state + " can't declare an arrow to itself");
            } else if (!std::ranges::contains(state.variants, exit.variant, &StateVariantNode::name)) {
                errors_.error(exit.location, "arrow to unknown variant '" + exit.variant + of_state);
            } else if (!seen.insert(exit.variant).second) {
                errors_.error(exit.location,
                              "duplicate arrow to '" + exit.variant + "' from variant '" + variant.name + of_state);
            }
        }
    }
}

void SemanticAnalyzer::synthesize_state_traits(ProgramNode& program) {
    const auto already_synthesized = std::ranges::any_of(program.declarations, [](const Declaration& decl) {
        const auto* trait = std::get_if<TraitNode>(&decl);
        return trait != nullptr && trait->state.has_value();
    });
    if (already_synthesized) {
        return;
    }
    std::vector<Declaration> declarations;
    declarations.reserve(program.declarations.size());
    for (auto& decl : program.declarations) {
        auto* state = std::get_if<StateNode>(&decl);
        if (state == nullptr) {
            declarations.push_back(std::move(decl));
            continue;
        }
        if (state->variants.empty()) {
            errors_.error(state->location, "state '" + state->name + "' has no variants");
        }
        std::vector<TraitNode> traits;
        TraitNode slot{.name = state->name, .is_pub = state->is_pub, .location = state->location, .state = state->name};
        slot.fields.push_back(FieldNode{.modifiers = {.is_var = true},
                                        .name      = "index",
                                        .type      = TypeRef{.name = "int", .location = state->location},
                                        .location  = state->location});
        traits.push_back(std::move(slot));
        std::unordered_set<std::string> seen;
        std::vector<StateVariantNode> variants;
        for (auto& variant : state->variants) {
            if (!seen.insert(variant.name).second) {
                errors_.error(variant.location,
                              "duplicate variant '" + variant.name + "' in state '" + state->name + "'");
                continue;
            }
            const auto spelling = state->name + "." + variant.name;
            for (const auto& field : variant.fields) {
                if (field.modifiers.is_persist) {
                    errors_.error(field.location, "state variant '" + spelling + "' cannot declare a `persist` field");
                }
            }
            traits.push_back(TraitNode{.name     = spelling,
                                       .is_pub   = state->is_pub,
                                       .fields   = std::move(variant.fields),
                                       .location = variant.location,
                                       .state    = state->name});
            variants.push_back(StateVariantNode{.name     = variant.name,
                                                .is_final = variant.is_final,
                                                .exits    = std::move(variant.exits),
                                                .location = variant.location});
        }
        state->variants = std::move(variants);
        validate_state_arrows(*state);
        declarations.push_back(std::move(decl));
        for (auto& trait : traits) {
            declarations.emplace_back(std::move(trait));
        }
    }
    program.declarations = std::move(declarations);
}

// Two-pass namespace population: import seeding, then the per-declaration-kind
// symbol-table registration below.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void SemanticAnalyzer::collect_types(ProgramNode& program) {
    // Seed event_names_ and event_structs_ from all imported modules.
    // std.core prelude events are always accessible unqualified; events from
    // other modules are also allowed unqualified because the `on event:` handler
    // syntax does not yet support qualified module prefixes.
    // event_structs_ stubs are required so handler_event is non-null for
    // marker/cross-module events, enabling world-access calls like exists() inside handlers.
    for (const auto& [qualifier, syms] : imports_.modules) {
        for (const auto& ev_name : syms.events) {
            event_names_.insert(ev_name);
            if (!event_structs_.contains(ev_name)) {
                const auto event_id = syms.event_symbols.contains(ev_name) && syms.event_symbols.at(ev_name).symbol_id
                                          ? *syms.event_symbols.at(ev_name).symbol_id
                                          : make_symbol_id(SymbolKind::Event, syms.module_name, ev_name);
                ResolvedStruct event_stub;
                event_stub.name = event_id.local_name;
                if (const auto imported_event = syms.event_symbols.find(ev_name);
                    imported_event != syms.event_symbols.end()) {
                    event_stub.fields = imported_event->second.fields;
                }
                assign_canonical_identity(event_stub, event_id);
                event_structs_[ev_name] = std::move(event_stub);
            }
        }
        for (const auto& [phase_name, _] : syms.phase_symbols) {
            phase_names_.insert(phase_name);
        }
    }

    // First pass: populate the complete module-scope namespace and all local
    // declaration-name sets before resolving any reference sites. This ensures
    // forward references in event fields and later semantic phases see the same
    // typed local symbol table.
    for (auto& decl : program.declarations) {
        std::visit(
            [this](auto& node) {  // NOLINT(readability-function-cognitive-complexity) -- exhaustive
                                  // per-declaration-kind symbol-table registration
                using T = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<T, StructNode>) {
                    declare_module_scope_symbol(SymbolKind::Struct, node.name, node.location);
                    struct_names_.insert(node.name);
                } else if constexpr (std::is_same_v<T, EnumNode>) {
                    declare_module_scope_symbol(SymbolKind::Enum, node.name, node.location);
                    enum_names_.insert(node.name);
                } else if constexpr (std::is_same_v<T, TraitNode>) {
                    node.is_stdlib = current_module_is_stdlib_;
                    if (!node.state.has_value()) {
                    declare_module_scope_symbol(SymbolKind::Trait, node.name, node.location);
                    }
                    trait_names_.insert(node.name);
                } else if constexpr (std::is_same_v<T, RelationNode>) {
                    declare_module_scope_symbol(SymbolKind::Relation, node.name, node.location);
                } else if constexpr (std::is_same_v<T, StateNode>) {
                    declare_module_scope_symbol(SymbolKind::State, node.name, node.location);
                    const auto state_id = make_symbol_id(SymbolKind::State, current_module_id_, node.name);
                    ResolvedState state;
                    state.name   = node.name;
                    state.is_pub = node.is_pub;
                    assign_canonical_identity(state, state_id);
                    for (const auto& variant : node.variants) {
                        state.variants.push_back({.name     = variant.name,
                                                  .is_final = variant.is_final,
                                                  .exits    = variant.exits,
                                                  .location = variant.location});
                    }
                    result_.states[node.name] = std::move(state);
                } else if constexpr (std::is_same_v<T, EventNode>) {
                    declare_module_scope_symbol(SymbolKind::Event, node.name, node.location);
                    event_names_.insert(node.name);
                    if (node.is_pub) {
                        result_.pub_events.insert(node.name);
                    }
                } else if constexpr (std::is_same_v<T, PhaseNode>) {
                    declare_module_scope_symbol(SymbolKind::Phase, node.name, node.location);
                    phase_names_.insert(node.name);
                } else if constexpr (std::is_same_v<T, GroupNode>) {
                    if (declare_module_scope_symbol(SymbolKind::Group, node.name, node.location)) {
                        node.resolved_group_id = make_symbol_id(SymbolKind::Group, current_module_id_, node.name);
                    }
                } else if constexpr (std::is_same_v<T, FuncNode>) {
                    node.is_stdlib = current_module_is_stdlib_;
                    declare_module_scope_symbol(SymbolKind::Func, node.name, node.location);
                    func_names_.insert(node.name);
                } else if constexpr (std::is_same_v<T, RuleNode> || std::is_same_v<T, ExternRuleNode>) {
                    node.is_stdlib = current_module_is_stdlib_;
                    declare_module_scope_symbol(SymbolKind::Rule, node.name, node.location);
                    rule_names_.insert(node.name);
                } else if constexpr (std::is_same_v<T, ConstBlockNode>) {
                    for (auto& a : node.assignments) {
                        declare_module_scope_symbol(SymbolKind::Const, a.name, a.location);
                        a.resolved_const_id         = make_symbol_id(SymbolKind::Const, current_module_id_, a.name);
                        const_initializers_[a.name] = a.value.get();
                        result_.string_pool.intern(a.name);
                    }
                } else if constexpr (std::is_same_v<T, TemplateNode>) {
                    // Track template names separately from units (5.2)
                    declare_module_scope_symbol(SymbolKind::Template, node.name, node.location);
                    template_names_.insert(node.name);
                    archetype_traits_[node.name] = &node.traits;
                    if (node.is_pub) {
                        result_.pub_templates.insert(node.name);
                    } else {
                        result_.non_pub_templates.insert(node.name);
                    }
                } else if constexpr (std::is_same_v<T, EntityNode>) {
                    // Track entity names to distinguish from templates (5.4)
                    declare_module_scope_symbol(SymbolKind::Entity, node.name, node.location);
                    entity_names_.insert(node.name);
                    archetype_traits_[node.name] = &node.traits;
                } else if constexpr (std::is_same_v<T, UseNode>) {
                    // Track declared module names for `load` reachability (5.6)
                    use_names_.insert(node.module_name);
                    if (node.alias.has_value()) {
                        use_names_.insert(*node.alias);
                    }
                } else if constexpr (std::is_same_v<T, AssetDeclNode>) {
                    // Register asset name → opaque ID TypeKind (task 6.1)
                    declare_module_scope_symbol(SymbolKind::Asset, node.name, node.location);
                    TypeKind tk                  = asset_kind_to_type_kind(node.asset_kind);
                    asset_decl_types_[node.name] = tk;
                    if (node.is_pub) {
                        result_.pub_assets[node.name] = tk;
                    }
                } else if constexpr (std::is_same_v<T, InputDeclNode>) {
                    // Register input name → InputButton or InputAxis (task 6.4)
                    declare_module_scope_symbol(SymbolKind::Input, node.name, node.location);
                    TypeKind tk = (node.input_kind == InputKind::Button) ? TypeKind::InputButton : TypeKind::InputAxis;
                    result_.inputs[node.name] = {.type = tk, .is_pub = node.is_pub};
                }
            },
            decl);
    }

    // Second pass: build resolved declarations that were historically produced
    // during collection but may contain reference sites (event field types).
    for (auto& decl : program.declarations) {
        std::visit(
            [this](auto& node) {
                using T = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<T, EnumNode>) {
                    const auto enum_id = make_symbol_id(SymbolKind::Enum, current_module_id_, node.name);
                    ResolvedEnum re;
                    re.name = enum_id.local_name;
                    assign_canonical_identity(re, enum_id);
                    for (auto& v : node.variants) {
                        re.variants.push_back(v.name);
                    }
                    result_.enums[node.name] = std::move(re);
                } else if constexpr (std::is_same_v<T, EventNode>) {
                    const auto event_id    = make_symbol_id(SymbolKind::Event, current_module_id_, node.name);
                    node.resolved_event_id = event_id;
                    ResolvedStruct rs;
                    rs.name = event_id.local_name;
                    assign_canonical_identity(rs, event_id);
                    ResolvedEvent re;
                    re.name        = event_id.local_name;
                    re.is_pub      = node.is_pub;
                    re.is_external = node.is_external;
                    assign_canonical_identity(re, event_id);
                    for (auto& f : node.fields) {
                        ResolvedField rf;
                        rf.name        = f.name;
                        rf.type        = resolve_type_ref(f.type);
                        rf.is_let      = true;
                        rf.is_var      = false;
                        rf.is_persist  = f.modifiers.is_persist;
                        rf.is_pub      = f.modifiers.is_pub;
                        rf.has_default = f.default_value.has_value();
                        rs.fields.push_back(rf);
                        re.fields.push_back(std::move(rf));
                    }
                    event_structs_[node.name] = std::move(rs);
                    result_.events[node.name] = std::move(re);
                } else if constexpr (std::is_same_v<T, PhaseNode>) {
                    const auto phase_id    = make_symbol_id(SymbolKind::Phase, current_module_id_, node.name);
                    node.resolved_phase_id = phase_id;
                    ResolvedPhase rp;
                    rp.name      = phase_id.local_name;
                    rp.is_pub    = node.is_pub;
                    rp.has_every = node.every.has_value();
                    rp.has_max   = node.max.has_value();
                    assign_canonical_identity(rp, phase_id);
                    for (auto& f : node.fields) {
                        ResolvedField rf;
                        rf.name        = f.name;
                        rf.type        = resolve_type_ref(f.type);
                        rf.is_let      = true;
                        rf.has_default = true;
                        rp.fields.push_back(std::move(rf));
                    }
                    result_.phases[node.name] = std::move(rp);
                }
            },
            decl);
    }
}

// ── Phase 2: Resolve Types ──────────────────────────────────────────────────

template <typename T>
void SemanticAnalyzer::resolve_declaration_types(T& node) {
    if constexpr (std::is_same_v<T, StructNode>) {
        const auto struct_id = make_symbol_id(SymbolKind::Struct, current_module_id_, node.name);
        ResolvedStruct rs;
        rs.name = struct_id.local_name;
        assign_canonical_identity(rs, struct_id);
        for (auto& f : node.fields) {
            ResolvedField rf;
            rf.name = f.name;
            rf.type = resolve_type_ref(f.type);
            rs.fields.push_back(std::move(rf));
        }
        result_.structs[node.name] = std::move(rs);
    } else if constexpr (std::is_same_v<T, TraitNode>) {
        const auto trait_id = make_symbol_id(SymbolKind::Trait, current_module_id_, node.name);
        ResolvedTrait rt;
        rt.name = trait_id.local_name;
        assign_canonical_identity(rt, trait_id);
        rt.is_pub    = node.is_pub;
        rt.is_stdlib = node.is_stdlib;
        rt.is_single = node.is_single;
        rt.state     = node.state.transform(
            [this](const std::string& state) { return make_symbol_id(SymbolKind::State, current_module_id_, state); });
        for (auto& f : node.fields) {
            ResolvedField rf;
            rf.name        = f.name;
            rf.type        = resolve_field_type(f.type);
            rf.is_let      = f.modifiers.is_let;
            rf.is_var      = f.modifiers.is_var;
            rf.is_persist  = f.modifiers.is_persist;
            rf.is_pub      = f.modifiers.is_pub;
            rf.has_default = f.default_value.has_value();
            if (is_link_type(rf.type) && rf.is_persist) {
                errors_.error(f.location, "link field '" + f.name + "' can't be `persist`");
            }
            rt.fields.push_back(std::move(rf));
        }
        for (auto& dimension : node.dimensions) {
            rt.dimensions.push_back(ResolvedDimension{.name = dimension.name, .type = resolve_field_type(dimension.type)});
        }
        for (auto& field : rt.fields) {
            field.is_cell = rt.is_dimensioned() && field.is_var;
        }
        result_.traits[node.name] = std::move(rt);
    } else if constexpr (std::is_same_v<T, FuncNode>) {
        const auto func_id = make_symbol_id(SymbolKind::Func, current_module_id_, node.name);
        ResolvedFunc rf;
        rf.name = func_id.local_name;
        assign_canonical_identity(rf, func_id);
        rf.is_pub    = node.is_pub;
        rf.is_extern = node.is_extern;
        rf.is_stdlib = node.is_stdlib;
        if (!rf.is_extern) {
            rf.effect_summary = std::unordered_set<std::string>{};
        } else {
            rf.effect_summary = known_stdlib_effect_summary(func_id);
        }
        rf.params = resolve_params(node, func_id);
        if (node.return_type.has_value()) {
            rf.return_type = resolve_type_ref(*node.return_type);
        }
        rf.stage_translatable = !node.is_extern;
        result_.funcs[node.name] = std::move(rf);
        func_nodes_[node.name]   = &node;
    }
}

void SemanticAnalyzer::resolve_all_types(ProgramNode& program) {
    for (auto& decl : program.declarations) {
        std::visit([this](auto& node) { resolve_declaration_types(node); }, decl);
    }
}

template <typename Node, typename ResolveTrait, typename ResolveChildren>
void SemanticAnalyzer::resolve_spawn_references(Node& node,
                                                const std::function<void(ExprNode&)>& resolve_expr,
                                                const ResolveTrait& resolve_trait_entry,
                                                const ResolveChildren& resolve_child_overrides) {
    node.resolved_template_id = try_resolve_template_ref_to_symbol(node.template_name);
    for (auto& argument : node.arguments.values) {
        resolve_expr(*argument.value);
    }
    for (auto& override_entry : node.overrides) {
        resolve_trait_entry(override_entry);
        for (auto& assignment : override_entry.assignments) {
            resolve_expr(*assignment.value);
        }
    }
    resolve_child_overrides(node.child_overrides);
}

template <typename E, typename ResolveTrait, typename ResolveChildren>
void SemanticAnalyzer::resolve_expression_references(E& e,
                                                     ExprNode& expr,
                                                     const std::function<void(ExprNode&)>& resolve_expr,
                                                     const ResolveTrait& resolve_trait_entry,
                                                     const ResolveChildren& resolve_child_overrides) {
    if constexpr (std::is_same_v<E, UnaryExpr>) {
        resolve_expr(*e.operand);
    } else if constexpr (std::is_same_v<E, BinaryExpr>) {
        resolve_expr(*e.left);
        resolve_expr(*e.right);
    } else if constexpr (std::is_same_v<E, CallExpr>) {
        e.resolved_callee_id = resolve_callee_symbol(*e.callee);
        e.resolved_struct_id = resolve_struct_callee(*e.callee);
        check_module_member_call(e);
        if (const auto* ident = std::get_if<IdentExpr>(&e.callee->expr);
            ident != nullptr && template_names_.contains(ident->name)) {
            errors_.error(e.location, "template applications are only valid at creation sites");
        }
        resolve_expr(*e.callee);
        for (auto& arg : e.args) {
            resolve_expr(*arg);
        }
    } else if constexpr (std::is_same_v<E, MemberExpr>) {
        resolve_expr(*e.object);
        // Enum member chains (`Key.A`, `inp.Key.A`, `std.input.Key.A`)
        // resolve here; non-enum chains fall through untouched.
        resolve_enum_member_expr(e, expr.location);
    } else if constexpr (std::is_same_v<E, MatchExpr>) {
        resolve_expr(*e.subject);
        for (auto& arm : e.arms) {
            resolve_expr(*arm.pattern);
            resolve_expr(*arm.body);
        }
    } else if constexpr (std::is_same_v<E, IfExpr>) {
        resolve_expr(*e.condition);
        resolve_expr(*e.then_expr);
        resolve_expr(*e.else_expr);
    } else if constexpr (std::is_same_v<E, ListExpr>) {
        for (auto& element : e.elements) {
            resolve_expr(*element);
        }
    } else if constexpr (std::is_same_v<E, SpawnExpr>) {
        resolve_spawn_references(e, resolve_expr, resolve_trait_entry, resolve_child_overrides);
    } else if constexpr (std::is_same_v<E, QueryCallExpr>) {
        e.resolved_callee_id = resolve_callee_symbol(*e.callee);
        resolve_expr(*e.callee);
        for (auto& pred : e.filters) {
            pred.resolved_trait_id = try_resolve_trait_ref_to_symbol(pred.trait_name);
        }
        for (auto& arg : e.named_args) {
            resolve_expr(*arg.value);
        }
    } else if constexpr (std::is_same_v<E, TraitAccessExpr>) {
        resolve_expr(*e.object);
        for_each_cell_key(e, resolve_expr);
    } else if constexpr (std::is_same_v<E, RelationTestExpr>) {
        for_each_relation_end(e, resolve_expr);
    }
}

template <typename S, typename ResolveTrait, typename ResolveChildren>
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- exhaustive per-command-statement dispatch
void SemanticAnalyzer::resolve_command_references(S& s,
                                                  const std::function<void(ExprNode&)>& resolve_expr,
                                                  const ResolveTrait& resolve_trait_entry,
                                                  const ResolveChildren& resolve_child_overrides) {
    if constexpr (std::is_same_v<S, SpawnStmt>) {
        resolve_spawn_references(s, resolve_expr, resolve_trait_entry, resolve_child_overrides);
    } else if constexpr (std::is_same_v<S, DestroyStmt>) {
        if (s.target_expr.has_value()) {
            resolve_expr(**s.target_expr);
        }
    } else if constexpr (std::is_same_v<S, AddTraitStmt>) {
        s.resolved_trait_id = try_resolve_trait_ref_to_symbol(s.trait_name);
        for (auto& arg : s.args) {
            resolve_expr(*arg.value);
        }
        if (s.target_expr.has_value()) {
            resolve_expr(**s.target_expr);
        }
    } else if constexpr (std::is_same_v<S, RemoveTraitStmt>) {
        s.resolved_trait_id = try_resolve_trait_or_slot_ref(s.trait_name);
        if (s.target_expr.has_value()) {
            resolve_expr(**s.target_expr);
        }
    } else if constexpr (std::is_same_v<S, ProjectTraitStmt>) {
        s.resolved_trait_id = try_resolve_trait_ref_to_symbol(s.trait_name);
        for (auto& arg : s.args) {
            resolve_expr(*arg.value);
        }
        if (s.target_expr.has_value()) {
            resolve_expr(**s.target_expr);
        }
    } else if constexpr (std::is_same_v<S, SetTraitStmt>) {
        s.resolved_trait_id = try_resolve_trait_ref_to_symbol(s.trait_name);
        if (s.target_expr != nullptr) {
            resolve_expr(*s.target_expr);
        }
        for (auto& arg : s.args) {
            resolve_expr(*arg.value);
        }
    } else if constexpr (std::is_same_v<S, AddRelationStmt> || std::is_same_v<S, RemoveRelationStmt>) {
        s.resolved_relation_id = try_resolve_ref_of_kind(s.relation_name, {SymbolKind::Relation});
        for_each_relation_end(s, resolve_expr);
        if constexpr (std::is_same_v<S, AddRelationStmt>) {
            std::ranges::for_each(s.args, [&](FieldAssignment& arg) { resolve_expr(*arg.value); });
        }
    }
}

template <typename S, typename ResolveTrait, typename ResolveChildren>
void SemanticAnalyzer::resolve_statement_references(
    S& s,
    const std::function<void(ExprNode&)>& resolve_expr,
    const std::function<void(std::vector<std::unique_ptr<StmtNode>>&)>& resolve_stmts,
    const ResolveTrait& resolve_trait_entry,
    const ResolveChildren& resolve_child_overrides) {
    if constexpr (std::is_same_v<S, LetStmt> || std::is_same_v<S, VarAssign>) {
        resolve_expr(*s.value);
        resolve_target_cell_keys(s, resolve_expr);
    } else if constexpr (std::is_same_v<S, EmitStmt>) {
        s.resolved_event_id = try_resolve_event_ref_to_symbol(s.event_name);
        if (s.target.has_value()) {
            resolve_expr(**s.target);
        }
        for (auto& field : s.payload) {
            resolve_expr(*field.value);
        }
    } else if constexpr (std::is_same_v<S, ReturnStmt>) {
        if (s.value.has_value()) {
            resolve_expr(**s.value);
        }
    } else if constexpr (std::is_same_v<S, ExprStmt>) {
        resolve_expr(*s.expr);
    } else if constexpr (std::is_same_v<S, IfStmt>) {
        resolve_expr(*s.condition);
        resolve_stmts(s.then_body);
        for (auto& branch : s.else_if_branches) {
            resolve_expr(*branch.condition);
            resolve_stmts(branch.body);
        }
        resolve_stmts(s.else_body);
    } else if constexpr (std::is_same_v<S, ForeachStmt>) {
        resolve_expr(*s.iterable);
        resolve_stmts(s.body);
    } else if constexpr (std::is_same_v<S, MatchStmt>) {
        resolve_expr(*s.subject);
        for (auto& arm : s.arms) {
            if (!arm.is_wildcard()) {
                arm.resolved_trait_id = try_resolve_trait_ref_to_symbol(arm.trait_name());
            }
            if (!arm.resolved_trait_id.has_value()) {
                resolve_expr(*arm.pattern);
            }
            resolve_stmts(arm.body);
        }
    } else {
        resolve_command_references(s, resolve_expr, resolve_trait_entry, resolve_child_overrides);
    }
}

// 282; the single AST-wide reference-resolution walk (trait/template/event/callee
// refs across every expression and statement kind, plus every declaration kind) —
// genuinely a full-tree traversal, not a candidate for further extraction here.
// The previous version of this comment was on the closing-paren line of this
// multi-line signature rather than the function-name line clang-tidy reports the
// diagnostic at, so it was silently not suppressing anything (same systemic bug
// documented in design.md's addendum).
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void SemanticAnalyzer::resolve_trait_references(ProgramNode& program) {
    auto resolve_trait_entry = [this](ArchetypeTraitEntry& entry) {
        entry.resolved_trait_id = try_resolve_trait_ref_to_symbol(entry.trait_name);
        if (entry.resolved_trait_id.has_value()) {
            return;
        }
        // A bare state starts in its first variant.
        const auto state_id = try_resolve_state_ref(entry.trait_name);
        const auto* state   = state_id.has_value() ? find_resolved_state(*state_id) : nullptr;
        if (state == nullptr || state->variants.empty()) {
            return;
        }
        entry.trait_name += "." + state->variants.front().name;
        entry.resolved_trait_id = state_variant_trait(*state_id, state->variants.front().name);
    };

    std::function<void(std::vector<ChildOverrideNode>&)> resolve_child_overrides;
    std::function<void(std::vector<ChildArchetypeNode>&)> resolve_child_archetypes;
    std::function<void(ExprNode&)> resolve_expr;
    std::function<void(std::vector<std::unique_ptr<StmtNode>>&)> resolve_stmts;
    std::unordered_map<std::string, std::pair<std::size_t, TypeInfo>> template_scope;

    resolve_child_overrides = [&](std::vector<ChildOverrideNode>& overrides) {
        for (auto& override_node : overrides) {
            for (auto& trait : override_node.traits) {
                resolve_trait_entry(trait);
            }
            resolve_child_overrides(override_node.children);
        }
    };

    resolve_child_archetypes = [&](std::vector<ChildArchetypeNode>& children) {
        for (auto& child : children) {
            for (auto& argument : child.arguments.values) {
                resolve_expr(*argument.value);
            }
            if (child.template_ref.has_value()) {
                child.resolved_template_ref_id = try_resolve_template_ref_to_symbol(*child.template_ref);
            }
            for (auto& use : child.template_uses) {
                use.resolved_template_id = try_resolve_template_ref_to_symbol(use.template_name);
                for (auto& argument : use.arguments.values) {
                    resolve_expr(*argument.value);
                }
            }
            for (auto& trait : child.traits) {
                resolve_trait_entry(trait);
                for (auto& assignment : trait.assignments) {
                    resolve_expr(*assignment.value);
                }
            }
            resolve_child_archetypes(child.children);
            resolve_child_overrides(child.child_overrides);
        }
    };

    auto resolve_filter_clause = [this](FilterClause& clause) {
        clause.resolved_trait_ids.clear();
        if (!clause.entries.empty()) {
            clause.resolved_trait_ids.reserve(clause.entries.size());
            for (auto& entry : clause.entries) {
                entry.resolved_trait_id = try_resolve_trait_or_slot_ref(entry.qualified_name);
                if (entry.resolved_trait_id.has_value()) {
                    clause.resolved_trait_ids.push_back(*entry.resolved_trait_id);
                }
            }
            return;
        }

        clause.resolved_trait_ids.reserve(clause.trait_names.size());
        for (const auto& trait_name : clause.trait_names) {
            auto resolved = try_resolve_trait_or_slot_ref(trait_name);
            if (resolved.has_value()) {
                clause.resolved_trait_ids.push_back(*resolved);
            }
        }
    };

    resolve_expr = [&](ExprNode& expr) {
        lower_struct_query_call(expr);
        lower_relation_test(expr);
        if (auto* ident = std::get_if<IdentExpr>(&expr.expr)) {
            if (const auto found = template_scope.find(ident->name); found != template_scope.end()) {
                ident->template_slot = found->second.first;
                ident->template_type = found->second.second;
            }
        }
        std::visit(
            [&](auto& e) {  // NOLINT(readability-function-cognitive-complexity) -- per-ExprNode-kind resolution
                resolve_expression_references(e, expr, resolve_expr, resolve_trait_entry, resolve_child_overrides);
            },
            expr.expr);
    };

    resolve_stmts = [&](std::vector<std::unique_ptr<StmtNode>>& stmts) {
        for (auto& stmt : stmts) {
            std::visit(
                [&](auto& s) {  // NOLINT(readability-function-cognitive-complexity) -- per-StmtNode-kind resolution
                    resolve_statement_references(
                        s, resolve_expr, resolve_stmts, resolve_trait_entry, resolve_child_overrides);
                },
                stmt->stmt);
        }
    };

    for (auto& decl : program.declarations) {
        std::visit(
            [&](auto& node) {  // NOLINT(readability-function-cognitive-complexity) -- per-declaration-kind resolution
                using T = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<T, ConstBlockNode>) {
                    for (auto& assignment : node.assignments) {
                        resolve_expr(*assignment.value);
                    }
                } else if constexpr (std::is_same_v<T, TraitNode>) {
                    for (auto& field : node.fields) {
                        if (field.default_value.has_value()) {
                            resolve_expr(**field.default_value);
                        }
                    }
                } else if constexpr (std::is_same_v<T, EntityNode>) {
                    node.resolved_entity_id = make_symbol_id(SymbolKind::Entity, current_module_id_, node.name);
                    for (auto& argument : node.arguments.values) {
                        resolve_expr(*argument.value);
                    }
                    if (node.template_ref.has_value()) {
                        node.resolved_template_ref_id = try_resolve_template_ref_to_symbol(*node.template_ref);
                    }
                    for (auto& trait : node.traits) {
                        resolve_trait_entry(trait);
                        for (auto& assignment : trait.assignments) {
                            resolve_expr(*assignment.value);
                        }
                    }
                    for (auto& use : node.template_uses) {
                        use.resolved_template_id = try_resolve_template_ref_to_symbol(use.template_name);
                        for (auto& argument : use.arguments.values) {
                            resolve_expr(*argument.value);
                        }
                    }
                    resolve_child_archetypes(node.children);
                    resolve_child_overrides(node.child_overrides);
                } else if constexpr (std::is_same_v<T, TemplateNode>) {
                    node.resolved_template_id = make_symbol_id(SymbolKind::Template, current_module_id_, node.name);
                    for (auto& parameter : node.parameters) {
                        if (parameter.default_value.has_value()) {
                            resolve_expr(**parameter.default_value);
                        }
                        template_scope.emplace(parameter.name, std::pair{template_scope.size(), resolve_field_type(parameter.type)});
                    }
                    for (auto& trait : node.traits) {
                        resolve_trait_entry(trait);
                        for (auto& assignment : trait.assignments) {
                            resolve_expr(*assignment.value);
                        }
                    }
                    for (auto& use : node.template_uses) {
                        use.resolved_template_id = try_resolve_template_ref_to_symbol(use.template_name);
                        for (auto& argument : use.arguments.values) {
                            resolve_expr(*argument.value);
                        }
                    }
                    resolve_child_archetypes(node.children);
                    template_scope.clear();
                } else if constexpr (std::is_same_v<T, PhaseNode>) {
                    node.resolved_phase_id = make_symbol_id(SymbolKind::Phase, current_module_id_, node.name);
                    node.resolved_from.clear();
                    for (const auto& source : node.from_sources) {
                        if (auto symbol = try_resolve_event_ref_to_symbol(source.spelling); symbol.has_value()) {
                            node.resolved_from.push_back(
                                ResolvedHandlerTrigger{.kind = HandlerTriggerKind::Event, .symbol = *symbol});
                        }
                    }
                    node.resolved_after.clear();
                    for (const auto& dependency : node.after_phases) {
                        if (auto symbol = try_resolve_phase_ref_to_symbol(dependency.spelling); symbol.has_value()) {
                            node.resolved_after.push_back(
                                ResolvedHandlerTrigger{.kind = HandlerTriggerKind::Phase, .symbol = *symbol});
                        }
                    }
                    if (node.every.has_value()) {
                        resolve_expr(**node.every);
                    }
                    if (node.max.has_value()) {
                        resolve_expr(**node.max);
                    }
                    for (auto& field : node.fields) {
                        resolve_expr(*field.initializer);
                    }
                    auto phase_it = result_.phases.find(node.name);
                    if (phase_it != result_.phases.end()) {
                        phase_it->second.from_sources = node.resolved_from;
                        phase_it->second.after_phases = node.resolved_after;
                    }
                } else if constexpr (std::is_same_v<T, RuleNode>) {
                    node.resolved_rule_id = make_symbol_id(SymbolKind::Rule, current_module_id_, node.name);
                    extract_row_bindings(node);
                    extract_row_domain(node);
                    resolve_filter_clause(node.filter);
                    resolve_filter_clause(node.exclude);
                    if (node.pairs.has_value()) {
                        for (auto& binding : node.pairs->bindings) {
                            for (auto& entry : binding.traits) {
                                entry.resolved_trait_id = try_resolve_trait_ref_to_symbol(entry.qualified_name);
                            }
                            resolve_filter_clause(binding.exclude);
                        }
                    }
                    if (node.where_clause.has_value()) {
                        for (auto& predicate : node.where_clause->predicates) {
                            resolve_expr(*predicate);
                        }
                    }
                    if (node.when_clause.has_value()) {
                        for (auto& predicate : node.when_clause->predicates) {
                            resolve_expr(*predicate);
                        }
                    }
                    for (auto& key : node.order_by) {
                        resolve_expr(*key.expression);
                    }
                    if (node.reduce.has_value()) {
                        for_each_reducer_expr(*node.reduce, resolve_expr);
                    }
                    if (node.repeat.has_value()) {
                        resolve_expr(*node.repeat->count);
                    }
                    if (node.keep.has_value()) {
                        node.keep->resolved_target =
                            node.keep->arguments.empty()
                                ? try_resolve_trait_ref_to_symbol(node.keep->target_name)
                                : try_resolve_ref_of_kind(node.keep->target_name, {SymbolKind::Relation});
                        for (auto& field : node.keep->fields) {
                            resolve_expr(*field.value);
                        }
                        if (node.keep->condition != nullptr) {
                            resolve_expr(*node.keep->condition);
                        }
                    }
                    for (auto& handler : node.handlers) {
                        handler.resolved_trigger = handler.trigger_form == HandlerTriggerForm::Event
                                                       ? try_resolve_handler_trigger(handler.event_name)
                                                       : try_resolve_lifecycle_trigger(handler);
                        resolve_stmts(handler.body);
                    }
                } else if constexpr (std::is_same_v<T, ExternRuleNode>) {
                    node.resolved_rule_id = make_symbol_id(SymbolKind::Rule, current_module_id_, node.name);
                    resolve_filter_clause(node.filter);
                    resolve_filter_clause(node.exclude);
                    for (auto& key : node.order_by) {
                        resolve_expr(*key.expression);
                    }
                    for (auto& handler : node.handlers) {
                        handler.resolved_trigger = try_resolve_handler_trigger(handler.trigger_name);
                    }
                } else if constexpr (std::is_same_v<T, FuncNode>) {
                    node.resolved_func_id = make_symbol_id(SymbolKind::Func, current_module_id_, node.name);
                    resolve_stmts(node.body);
                } else if constexpr (std::is_same_v<T, AssetDeclNode>) {
                    node.resolved_asset_id = make_symbol_id(SymbolKind::Asset, current_module_id_, node.name);
                } else if constexpr (std::is_same_v<T, InputDeclNode>) {
                    node.resolved_input_id = make_symbol_id(SymbolKind::Input, current_module_id_, node.name);
                    for (auto& prop : node.props) {
                        resolve_expr(*prop.value);
                    }
                    validate_input_decl_props(node);
                }
            },
            decl);
    }
}

static std::string state_not_value_message(const std::string& state) {
    return "state '" + state + "' is not a value type; a rule reads it with `each: " + state + " as m` and `match m:`";
}

// A trait or event name, which only a func parameter may use as a type.
std::optional<TypeInfo> SemanticAnalyzer::reference_type(const std::string& name) const {
    if (auto trait = try_resolve_trait_ref_to_symbol(name)) {
        return make_trait_ref_type(*trait);
    }
    if (auto event = try_resolve_event_ref_to_symbol(name)) {
        return make_event_ref_type(*event);
    }
    return std::nullopt;
}

std::vector<ResolvedParam> SemanticAnalyzer::resolve_params(const FuncNode& node, const SymbolId& func_id) {
    // A fragment-only extern is no C++ function, so it may take a trait the backend binds, whole.
    const bool binds_traits = node.is_extern && is_fragment_only_intrinsic(func_id);
    std::vector<ResolvedParam> params;
    for (const auto& param : node.params) {
        ResolvedParam resolved;
        resolved.name      = param.name;
        resolved.type      = resolve_param_type(param, node.is_extern && !binds_traits);
        resolved.reads.all = binds_traits && resolved.type.kind == TypeKind::TraitRef;
        params.push_back(std::move(resolved));
    }
    return params;
}

TypeInfo SemanticAnalyzer::resolve_param_type(const FuncParam& param, bool is_extern) {
    const auto& ref     = param.type;
    const auto prefix   = "parameter '" + param.name + "' can't have type '" + ref.name + "'";
    const auto not_kind = [&](const char* kind) {
        errors_.error(ref.location, prefix + ": a " + kind + " is not a trait or event");
        return make_unknown_type();
    };
    if (ref.param.has_value()) {
        return resolve_type_ref(ref);
    }
    if (auto type = reference_type(ref.name)) {
        if (is_extern) {
            errors_.error(ref.location, prefix + ": an `extern func` can't take a trait or event parameter");
            return make_unknown_type();
        }
        const auto* trait = type->kind == TypeKind::TraitRef ? find_resolved_trait(*type->symbol_id) : nullptr;
        if (trait != nullptr && trait->fields.empty()) {
            errors_.error(ref.location, prefix + ": a marker trait has no fields to read");
            return make_unknown_type();
        }
        return *type;
    }
    if (try_resolve_state_ref(ref.name).has_value()) {
        errors_.error(ref.location, "parameter '" + param.name + "': " + state_not_value_message(ref.name));
        return make_unknown_type();
    }
    if (try_resolve_ref_of_kind(ref.name, {SymbolKind::Relation}).has_value()) {
        return not_kind("relation");
    }
    if (try_resolve_phase_ref_to_symbol(ref.name).has_value()) {
        return not_kind("phase");
    }
    return resolve_type_ref(ref);
}

TypeInfo SemanticAnalyzer::resolve_field_type(const TypeRef& ref) {
    if (const auto trait = ref.param.has_value() ? std::nullopt : try_resolve_trait_ref_to_symbol(ref.name)) {
        return make_link_type(*trait);
    }
    return resolve_type_ref(ref);
}

TypeInfo SemanticAnalyzer::resolve_type_ref(const TypeRef& ref) {
    if (const auto type = ref.param.has_value() ? std::nullopt : reference_type(ref.name)) {
        const auto message = type->kind == TypeKind::TraitRef
                                 ? "trait '" + ref.name +
                                       "' is not a value type here; a link to it is allowed only on trait, state "
                                       "variant and template parameter fields"
                                 : reference_kind_name(*type) + " '" + ref.name +
                                       "' is not a value type; only a func parameter can name it";
        errors_.error(ref.location, message);
        return make_unknown_type();
    }
    // ── Qualified name: "module.Symbol" or "alias.Symbol" ──────────────────
    auto dot = ref.name.rfind('.');
    if (dot != std::string::npos) {
        auto qualifier = ref.name.substr(0, dot);
        auto sym_name  = ref.name.substr(dot + 1);
        return resolve_qualified_type(qualifier, sym_name, ref.location);
    }

    // ── Built-in list type ──────────────────────────────────────────────────
    if (ref.name == "list") {
        if (ref.param) {
            auto elem = resolve_type_ref(**ref.param);
            return make_list_type(std::move(elem));
        }
        errors_.error(ref.location, "list type requires a type parameter, e.g. list[int]");
        return make_unknown_type();
    }

    // ── Built-in primitive ──────────────────────────────────────────────────
    auto kind = type_kind_from_name(ref.name);
    if (kind != TypeKind::Unknown) {
        TypeInfo ti;
        ti.kind = kind;
        ti.name = ref.name;
        return ti;
    }

    // ── Local user-defined types ────────────────────────────────────────────
    if (struct_names_.contains(ref.name)) {
        return make_resolved_user_type(
            TypeKind::Struct, make_symbol_id(SymbolKind::Struct, current_module_id_, ref.name), ref.name);
    }
    if (enum_names_.contains(ref.name)) {
        return make_resolved_user_type(
            TypeKind::Enum, make_symbol_id(SymbolKind::Enum, current_module_id_, ref.name), ref.name);
    }

    if (try_resolve_state_ref(ref.name).has_value()) {
        errors_.error(ref.location, state_not_value_message(ref.name));
        return make_unknown_type();
    }

    // ── Prelude/ordinary import diagnostics ─────────────────────────────────
    if (!imports_.empty()) {
        return resolve_imported_type(ref.name, ref.location);
    }

    errors_.error(ref.location, "unknown type '" + ref.name + "'");
    return make_unknown_type();
}

// ── Task 4.2: Qualified type resolution ────────────────────────────────────

TypeInfo SemanticAnalyzer::resolve_qualified_type(const std::string& qualifier,
                                                  const std::string& sym_name,
                                                  const SourceLocation& loc) {
    // Unified lookup (task 3.2): current-module, alias, and canonical-path
    // qualifiers all resolve through resolve_name; only struct/enum symbols
    // name types.
    auto segments = dotted_segments(qualifier);
    segments.push_back(sym_name);
    if (auto resolved = resolve_name(segments); resolved.has_value() && resolved->member_segments.empty()) {
        if (resolved->symbol.kind == SymbolKind::Struct) {
            return make_resolved_user_type(TypeKind::Struct, resolved->symbol);
        }
        if (resolved->symbol.kind == SymbolKind::Enum) {
            return make_resolved_user_type(TypeKind::Enum, resolved->symbol);
        }
    }

    if (qualifier != current_module_name_ && find_imported_module(qualifier) == nullptr) {
        errors_.error(loc, "unknown module qualifier '" + qualifier + "'");
        return make_unknown_type();
    }

    // ── Task 4.6: Non-pub helpful error ─────────────────────────────────────
    auto np_it = imports_.non_pub_trait_names.find(qualifier);
    if (np_it != imports_.non_pub_trait_names.end() && np_it->second.contains(sym_name)) {
        errors_.error(
            loc,
            "trait '" + sym_name + "' is not public in module '" + qualifier + "'; did you mean to mark it as 'pub'?");
        return make_unknown_type();
    }

    errors_.error(loc, "unknown symbol '" + sym_name + "' in module '" + qualifier + "'");
    return make_unknown_type();
}

// ── Unqualified type lookup: local first, then std.core prelude only. Ordinary
// imports are namespace bindings and must be referenced with module/alias.

TypeInfo SemanticAnalyzer::resolve_imported_type(const std::string& name, const SourceLocation& loc) {
    // Unified lookup (task 3.2): bare names resolve local-first, then the
    // std.core prelude, matching resolve_name's precedence.
    if (auto resolved = resolve_name({name}); resolved.has_value() && resolved->member_segments.empty()) {
        if (resolved->symbol.kind == SymbolKind::Struct) {
            return make_resolved_user_type(TypeKind::Struct, resolved->symbol);
        }
        if (resolved->symbol.kind == SymbolKind::Enum) {
            return make_resolved_user_type(TypeKind::Enum, resolved->symbol);
        }
    }

    const auto providers = type_provider_qualifiers(imports_, name);
    if (providers.empty()) {
        errors_.error(loc, "unknown type '" + name + "'");
        return make_unknown_type();
    }
    errors_.error(loc, imported_reference_diagnostic(imports_, "type", name, providers));
    return make_unknown_type();
}

bool SemanticAnalyzer::is_known_type(const std::string& name) const {
    return (builtin_types().contains(name)) || (struct_names_.contains(name)) || (enum_names_.contains(name));
}

// ── Phase 3a: Const String Check ────────────────────────────────────────────

// Two-tier per-declaration/per-statement string-purity walk.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void SemanticAnalyzer::check_const_strings(ProgramNode& program) {
    for (auto& decl : program.declarations) {
        std::visit(
            [this](auto& node) {  // NOLINT(readability-function-cognitive-complexity) -- const block vs func body
                using T = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<T, ConstBlockNode>) {
                    for (auto& a : node.assignments) {
                        check_const_strings_expr(*a.value, true);
                    }
                } else if constexpr (std::is_same_v<T, FuncNode>) {
                    check_const_strings_stmts(node.body);
                }
            },
            decl);
    }
}

template <typename S>
void SemanticAnalyzer::check_const_strings_statement(const S& s) {
    if constexpr (std::is_same_v<S, VarAssign> || std::is_same_v<S, LetStmt>) {
        check_const_strings_expr(*s.value, false);
    } else if constexpr (std::is_same_v<S, ExprStmt>) {
        check_const_strings_expr(*s.expr, false);
    } else if constexpr (std::is_same_v<S, ReturnStmt>) {
        if (s.value) {
            check_const_strings_expr(**s.value, false);
        }
    } else if constexpr (std::is_same_v<S, EmitStmt>) {
        if (s.target.has_value()) {
            check_const_strings_expr(**s.target, false);
        }
        for (const auto& field : s.payload) {
            check_const_strings_expr(*field.value, false);
        }
    } else if constexpr (std::is_same_v<S, IfStmt>) {
        check_const_strings_expr(*s.condition, false);
        check_const_strings_stmts(s.then_body);
        for (const auto& branch : s.else_if_branches) {
            check_const_strings_expr(*branch.condition, false);
            check_const_strings_stmts(branch.body);
        }
        check_const_strings_stmts(s.else_body);
    } else if constexpr (std::is_same_v<S, MatchStmt>) {
        check_const_strings_expr(*s.subject, false);
        for (const auto& arm : s.arms) {
            check_const_strings_stmts(arm.body);
        }
    } else if constexpr (std::is_same_v<S, ForeachStmt>) {
        check_const_strings_expr(*s.iterable, false);
        check_const_strings_stmts(s.body);
    }
}

void SemanticAnalyzer::check_const_strings_stmts(const std::vector<std::unique_ptr<StmtNode>>& stmts) {
    for (const auto& stmt : stmts) {
        std::visit([this](const auto& s) { check_const_strings_statement(s); }, stmt->stmt);
    }
}

void SemanticAnalyzer::check_call_const_strings(const CallExpr& e, bool in_const) {
    check_const_strings_expr(*e.callee, in_const);
    const bool is_format = is_std_text_format_callee(*e.callee);
    for (size_t i = 0; i < e.args.size(); ++i) {
        check_const_strings_expr(*e.args[i], in_const || (is_format && i == 0));
    }
}

template <typename E>
void SemanticAnalyzer::check_expression_const_strings(const E& e, bool in_const) {
    if constexpr (std::is_same_v<E, LiteralExpr>) {
        if (e.kind == LiteralExpr::Kind::String && !in_const) {
            errors_.error(e.location, "string literals are only allowed in const blocks");
        }
    } else if constexpr (std::is_same_v<E, BinaryExpr>) {
        check_const_strings_expr(*e.left, in_const);
        check_const_strings_expr(*e.right, in_const);
    } else if constexpr (std::is_same_v<E, UnaryExpr>) {
        check_const_strings_expr(*e.operand, in_const);
    } else if constexpr (std::is_same_v<E, CallExpr>) {
        check_call_const_strings(e, in_const);
    } else if constexpr (std::is_same_v<E, MemberExpr> || std::is_same_v<E, TraitAccessExpr>) {
        check_const_strings_expr(*e.object, in_const);
        for_each_cell_key(e, [&](const ExprNode& key) { check_const_strings_expr(key, in_const); });
    } else if constexpr (std::is_same_v<E, IfExpr>) {
        check_const_strings_expr(*e.condition, in_const);
        check_const_strings_expr(*e.then_expr, in_const);
        check_const_strings_expr(*e.else_expr, in_const);
    } else if constexpr (std::is_same_v<E, MatchExpr>) {
        check_const_strings_expr(*e.subject, in_const);
        for (auto& arm : e.arms) {
            check_const_strings_expr(*arm.body, in_const);
        }
    } else if constexpr (std::is_same_v<E, ListExpr>) {
        for (auto& el : e.elements) {
            check_const_strings_expr(*el, in_const);
        }
    } else if constexpr (std::is_same_v<E, SpawnExpr>) {
        for (auto& trait : e.overrides) {
            for (auto& field : trait.assignments) {
                check_const_strings_expr(*field.value, in_const);
            }
        }
    } else if constexpr (std::is_same_v<E, QueryCallExpr>) {
        for (auto& arg : e.named_args) {
            check_const_strings_expr(*arg.value, in_const);
        }
    }
}

void SemanticAnalyzer::check_const_strings_expr(const ExprNode& expr, bool in_const) {
    std::visit([this, in_const](auto& e) { check_expression_const_strings(e, in_const); }, expr.expr);
}

// ── Phase 3b: Func Purity ───────────────────────────────────────────────────

void SemanticAnalyzer::check_func_purity(ProgramNode& program) {
    for (auto& decl : program.declarations) {
        if (auto* fn = std::get_if<FuncNode>(&decl)) {
            // Task 4.5: Skip extern funcs — no body, purity is guaranteed
            if (fn->is_extern) {
                continue;
            }
            check_func_purity_stmts(fn->body, fn->name);
        }
    }
}

template <typename S>
void SemanticAnalyzer::check_statement_purity(const S& s, const std::string& func_name) {
    if constexpr (std::is_same_v<S, EmitStmt>) {
        errors_.error(s.location, "func '" + func_name + "' cannot use 'emit' (funcs must be pure)");
    } else if constexpr (std::is_same_v<S, LetStmt> || std::is_same_v<S, VarAssign>) {
        check_func_purity_expr(*s.value, func_name);
    } else if constexpr (std::is_same_v<S, ExprStmt>) {
        check_func_purity_expr(*s.expr, func_name);
    } else if constexpr (std::is_same_v<S, ReturnStmt>) {
        if (s.value) {
            check_func_purity_expr(**s.value, func_name);
        }
    } else if constexpr (std::is_same_v<S, IfStmt>) {
        check_func_purity_expr(*s.condition, func_name);
        check_func_purity_stmts(s.then_body, func_name);
        for (auto& branch : s.else_if_branches) {
            check_func_purity_expr(*branch.condition, func_name);
            check_func_purity_stmts(branch.body, func_name);
        }
        check_func_purity_stmts(s.else_body, func_name);
    } else if constexpr (std::is_same_v<S, MatchStmt>) {
        check_func_purity_expr(*s.subject, func_name);
        for (auto& arm : s.arms) {
            check_func_purity_stmts(arm.body, func_name);
        }
    } else if constexpr (std::is_same_v<S, ForeachStmt>) {
        check_func_purity_expr(*s.iterable, func_name);
        check_func_purity_stmts(s.body, func_name);
    }
}

void SemanticAnalyzer::check_func_purity_stmt(const StmtNode& stmt, const std::string& func_name) {
    std::visit([this, &func_name](auto& s) { check_statement_purity(s, func_name); }, stmt.stmt);
}

void SemanticAnalyzer::check_func_purity_stmts(const std::vector<std::unique_ptr<StmtNode>>& stmts,
                                               const std::string& func_name) {
    for (const auto& stmt : stmts) {
        check_func_purity_stmt(*stmt, func_name);
    }
}

// The recursive deny-list traversal shared by check_func_purity_expr,
// check_where_purity_expr, and check_order_by_purity_expr (design.md: extract
// rather than add a third divergent copy). The traversal order and shape is
// identical across all three; what differs is which node kinds are impure and
// what diagnostic that produces, so those decisions are the caller-supplied
// hooks. visit_expression is pre-order, so a hook fires before the node's own
// children — nested impurities are reported outermost-first.
void SemanticAnalyzer::check_purity_deny_list(
    const ExprNode& expr,
    const std::function<void(const CallExpr&)>& on_call,
    const std::function<void(const SpawnExpr&)>& on_spawn,
    const std::function<void(const QueryCallExpr&)>& on_query) {
    visit_expression(expr, [&](const ExprNode& node) {
        std::visit([&](const auto& value) {
            using Value = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<Value, CallExpr>) {
                on_call(value);
            } else if constexpr (std::is_same_v<Value, SpawnExpr>) {
                on_spawn(value);
            } else if constexpr (std::is_same_v<Value, QueryCallExpr>) {
                on_query(value);
            }
        }, node.expr);
    });
}

void SemanticAnalyzer::check_func_purity_expr(const ExprNode& expr, const std::string& func_name) {
    check_purity_deny_list(
        expr,
        /*on_call=*/
        [this, &func_name](const CallExpr& e) {
            if (auto* ident = std::get_if<IdentExpr>(&e.callee->expr); ident != nullptr && ident->name == "exists") {
                errors_.error(e.location, "`exists()` requires world access; only allowed inside rule event handlers");
            }
            const auto* callee = e.resolved_callee_id.has_value() ? find_resolved_func(*e.resolved_callee_id) : nullptr;
            if (callee != nullptr && (!callee->effect_summary.has_value() || !callee->effect_summary->empty())) {
                errors_.error(e.location,
                              "func '" + func_name + "' cannot call '" + callee->name +
                                  "': its effects are not proven pure (funcs must be pure)");
            }
            if (auto* ident = std::get_if<IdentExpr>(&e.callee->expr)) {
                // Use canonical IDs so same simple names across modules don't
                // create false recursion edges (task 3.6).
                const auto callee_canonical = func_names_.contains(ident->name)
                                                  ? make_canonical_id(current_module_name_, ident->name)
                                                  : ident->name;
                call_graph_[make_canonical_id(current_module_name_, func_name)].insert(callee_canonical);
                // Ordinary imports are namespace bindings. Unqualified imported
                // function calls are rejected unless they come from std.core.
                if (!func_names_.contains(ident->name) && !imports_.empty()) {
                    auto pit = imports_.func_providers.find(ident->name);
                    if (pit != imports_.func_providers.end() && !pit->second.empty() &&
                        !find_std_core_provider(imports_, pit->second).has_value()) {
                        errors_.error(e.location,
                                      imported_reference_diagnostic(imports_, "function", ident->name, pit->second));
                    }
                }
            }
        },
        /*on_spawn=*/
        [this, &func_name](const SpawnExpr& e) {
            errors_.error(e.location, "func '" + func_name + "' cannot use 'spawn' (funcs must be pure)");
        },
        /*on_query=*/
        [this](const QueryCallExpr& e) {
            errors_.error(e.location, "query expressions require world access; only allowed inside rule event handlers");
        });
}

// ── Phase 3c: No Recursion ──────────────────────────────────────────────────

// Iterative cycle-detection DFS (self-recursion only) plus its own
// diagnostic-location lookup — one cohesive algorithm.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void SemanticAnalyzer::check_no_recursion(ProgramNode& program) {
    for (auto& [func_canonical, callees] : call_graph_) {
        std::unordered_set<std::string> visited;
        std::vector<std::string> stack = {func_canonical};
        visited.insert(func_canonical);

        while (!stack.empty()) {
            auto current = stack.back();
            stack.pop_back();

            auto it = call_graph_.find(current);
            if (it == call_graph_.end()) {
                continue;
            }

            for (const auto& callee : it->second) {
                if (callee == func_canonical) {
                    // Strip module prefix for readable diagnostic.
                    auto dot        = func_canonical.rfind('.');
                    auto local_name = dot != std::string::npos ? func_canonical.substr(dot + 1) : func_canonical;
                    for (auto& decl : program.declarations) {
                        if (auto* fn = std::get_if<FuncNode>(&decl)) {
                            if (fn->name == local_name) {
                                errors_.error(fn->location,
                                              "func '" + local_name + "' is recursive (recursion is not allowed)");
                                break;
                            }
                        }
                    }
                    break;
                }
                if (!visited.contains(callee)) {
                    visited.insert(callee);
                    stack.push_back(callee);
                }
            }
        }
    }
}

// ── Phase 3d: Persist Validation ────────────────────────────────────────────

void SemanticAnalyzer::check_persist(ProgramNode& program) {
    for (auto& decl : program.declarations) {
        if (auto* trait = std::get_if<TraitNode>(&decl)) {
            for (auto& field : trait->fields) {
                if (field.modifiers.is_persist && field.modifiers.is_let) {
                    errors_.error(field.location, "persist modifier can only be used on 'var' fields, not 'let'");
                }
            }
        } else if (auto* event = std::get_if<EventNode>(&decl)) {
            for (auto& field : event->fields) {
                if (field.modifiers.is_let || field.modifiers.is_var || field.modifiers.is_persist ||
                    field.modifiers.is_pub) {
                    errors_.error(field.location,
                                  "event fields use bare `name: type` syntax; trait field modifiers are not allowed in "
                                  "event declarations");
                }
            }
        }
    }
}

// ── Persistence Metadata ────────────────────────────────────────────────────

namespace {

std::vector<std::string> sorted_assigned_field_names(const ArchetypeTraitEntry& entry) {
    std::vector<std::string> names;
    names.reserve(entry.assignments.size());
    for (const auto& assignment : entry.assignments) {
        names.push_back(assignment.name);
    }
    std::ranges::sort(names);
    return names;
}

std::vector<std::string> child_role_names(const std::vector<ChildArchetypeNode>& children) {
    std::vector<std::string> roles;
    roles.reserve(children.size());
    for (const auto& child : children) {
        roles.push_back(child.role);
    }
    return roles;
}

std::vector<PersistenceBaselineTrait> baseline_traits_of(const std::vector<ArchetypeTraitEntry>& traits,
                                                         const std::string& module_name) {
    std::vector<PersistenceBaselineTrait> baseline;
    baseline.reserve(traits.size());
    for (const auto& entry : traits) {
        baseline.push_back(PersistenceBaselineTrait{
            .trait =
                resolved_or_local_symbol(SymbolKind::Trait, entry.resolved_trait_id, module_name, entry.trait_name),
            .assigned_fields = sorted_assigned_field_names(entry)});
    }
    std::ranges::sort(baseline, [](const PersistenceBaselineTrait& left, const PersistenceBaselineTrait& right) {
        return make_canonical_id(left.trait) < make_canonical_id(right.trait);
    });
    return baseline;
}

// A native `commands: add T` capability attaches traits just as an authored
// `add T` does, so both feed the same answer.
bool extern_rule_adds_persistent_trait(const Declaration& decl, const auto& is_persistent_trait) {
    const auto* extern_rule = std::get_if<ExternRuleNode>(&decl);
    if (extern_rule == nullptr) {
        return false;
    }
    return std::ranges::any_of(extern_rule->handlers, [&](const ExternHandlerNode& handler) {
        return std::ranges::any_of(handler.commands, [&](const HandlerCommandNode& command) {
            return command.kind == HandlerCommandKind::Add && command.target.has_value() &&
                   is_persistent_trait(command.resolved_target_id, command.target->spelling);
        });
    });
}

}  // namespace

void SemanticAnalyzer::build_persistence_metadata(const ProgramNode& program) {
    auto& metadata = result_.persistence;

    const std::string& module_name = current_module_id_.name;

    const auto is_persistent_trait = [this](const std::optional<SymbolId>& resolved, const std::string& spelling) {
        const ResolvedTrait* trait = find_resolved_trait(resolved, spelling);
        return trait != nullptr && trait_declares_persist_field(*trait);
    };

    const auto declares_persistent = [&](const std::vector<ArchetypeTraitEntry>& traits) {
        return std::ranges::any_of(traits, [&](const ArchetypeTraitEntry& entry) {
            return is_persistent_trait(entry.resolved_trait_id, entry.trait_name);
        });
    };

    const auto collect_children = [&](this const auto& self,
                                      const SymbolId& archetype,
                                      const std::vector<ChildArchetypeNode>& children,
                                      std::vector<std::string>& role_path) -> void {
        for (const auto& child : children) {
            role_path.push_back(child.role);
            metadata.archetypes.push_back(PersistenceArchetypeDescriptor{
                .node                      = ArchetypeNodeId{.archetype = archetype, .role_path = role_path},
                .baseline_traits           = baseline_traits_of(child.traits, module_name),
                .child_roles               = child_role_names(child.children),
                .declares_persistent_trait = declares_persistent(child.traits)});
            self(archetype, child.children, role_path);
            role_path.pop_back();
        }
    };

    const auto collect_archetype = [&](const SymbolId& archetype,
                                       const std::vector<ArchetypeTraitEntry>& traits,
                                       const std::vector<ChildArchetypeNode>& children,
                                       const std::vector<FieldNode>& parameters) {
        std::vector<std::string> parameter_names;
        parameter_names.reserve(parameters.size());
        for (const auto& parameter : parameters) {
            parameter_names.push_back(parameter.name);
        }
        metadata.archetypes.push_back(
            PersistenceArchetypeDescriptor{.node                      = ArchetypeNodeId{.archetype = archetype},
                                           .baseline_traits           = baseline_traits_of(traits, module_name),
                                           .parameters                = std::move(parameter_names),
                                           .child_roles               = child_role_names(children),
                                           .declares_persistent_trait = declares_persistent(traits)});
        std::vector<std::string> role_path;
        collect_children(archetype, children, role_path);
    };

    std::vector<const AddTraitStmt*> add_statements;
    for (const auto& decl : program.declarations) {
        if (const auto* tmpl = std::get_if<TemplateNode>(&decl)) {
            collect_archetype(
                resolved_or_local_symbol(SymbolKind::Template, tmpl->resolved_template_id, module_name, tmpl->name),
                tmpl->traits,
                tmpl->children,
                tmpl->parameters);
        } else if (const auto* entity = std::get_if<EntityNode>(&decl)) {
            collect_archetype(
                resolved_or_local_symbol(SymbolKind::Entity, entity->resolved_entity_id, module_name, entity->name),
                entity->traits,
                entity->children,
                std::vector<FieldNode>{});
        } else if (const auto* rule = std::get_if<RuleNode>(&decl)) {
            for (const auto& handler : rule->handlers) {
                collect_statements(handler.body, add_statements);
            }
        } else if (const auto* func = std::get_if<FuncNode>(&decl)) {
            collect_statements(func->body, add_statements);
        }
    }

    sort_archetype_descriptors(metadata.archetypes);

    metadata.attaches_persistent_trait =
        std::ranges::any_of(add_statements,
                            [&](const AddTraitStmt* add) {
                                return is_persistent_trait(add->resolved_trait_id, add->trait_name);
                            }) ||
        std::ranges::any_of(program.declarations, [&](const Declaration& decl) {
            return extern_rule_adds_persistent_trait(decl, is_persistent_trait);
        });
}

// A trait field default must match the field type and be a const expression.
void SemanticAnalyzer::validate_trait_default_values(ProgramNode& program) {
    for (auto& decl : program.declarations) {
        if (auto* trait = std::get_if<TraitNode>(&decl)) {
            for (auto& field : trait->fields) {
                if (!field.default_value.has_value()) {
                    continue;
                }
                auto expected = resolve_field_type(field.type);
                if (is_link_type(expected)) {
                    errors_.error(field.location, "link field '" + field.name + "' can't have a default");
                    continue;
                }
                auto actual   = infer_expr_type(**field.default_value, {}, {}, nullptr);
                if (!report_duration_mismatch(expected, actual, **field.default_value, field.location) &&
                    actual.kind != TypeKind::Unknown && expected.kind != TypeKind::Unknown &&
                    actual.kind != expected.kind) {
                    errors_.error(
                        field.location,
                        "default value type '" + actual.name + "' does not match field type '" + expected.name + "'");
                }
                validate_const_expression(
                    **field.default_value, "trait field default value must be a const expression", true);
            }
        } else if (auto* block = std::get_if<ConstBlockNode>(&decl)) {
            for (const auto& assignment : block->assignments) {
                validate_const_expression(*assignment.value, "constant '" + assignment.name + "'", true);
            }
        }
    }
}

std::unique_ptr<ExprNode> clone_expression(const ExprNode& expr) {
    return clone_expr(expr);
}

// ── Ranged let fields ───────────────────────────────────────────────────────

namespace {

const FieldNode* find_field_node(const TraitNode& trait, const std::string& name) {
    const auto found = std::ranges::find(trait.fields, name, &FieldNode::name);
    return found == trait.fields.end() ? nullptr : &*found;
}

bool is_int_arithmetic(const std::string& op) {
    return op == "+" || op == "-" || op == "*" || op == "/" || op == "%";
}

constexpr const char* RANGE_BOUND_NOT_INT = "must be an 'int' expression";

std::string range_bound_reads(const std::string& trait_name) {
    return "can read only literals, constants, 'let' fields of '" + trait_name + "' and container reads 'f[T].g'";
}

}  // namespace

void SemanticAnalyzer::validate_bounded_fields(ProgramNode& program) {
    for (auto& decl : program.declarations) {
        auto* trait = std::get_if<TraitNode>(&decl);
        if (trait == nullptr) {
            continue;
        }
        for (auto& field : trait->fields) {
            if (field.range.has_value()) {
                validate_field_range(*trait, field);
            }
            if (field.clamp.has_value()) {
                validate_field_clamp(*trait, field);
            }
        }
    }
}

ResolvedField* SemanticAnalyzer::find_resolved_field(const std::string& trait, const std::string& field) {
    const auto found = result_.traits.find(trait);
    if (found == result_.traits.end()) {
        return nullptr;
    }
    auto& fields        = found->second.fields;
    const auto resolved = std::ranges::find(fields, field, &ResolvedField::name);
    return resolved == fields.end() ? nullptr : &*resolved;
}

void SemanticAnalyzer::validate_field_range(TraitNode& trait, FieldNode& field) {
    const auto qualified = trait.name + "." + field.name;
    const auto prefix    = "range on field '" + qualified + "' ";
    auto& range          = *field.range;
    auto* resolved       = find_resolved_field(trait.name, field.name);
    if (resolved == nullptr) {
        return;
    }
    if (trait.state.has_value()) {
        errors_.error(range.location, prefix + "is not allowed on a state variant");
        return;
    }
    if (!field.modifiers.is_let) {
        errors_.error(range.location, prefix + "needs a 'let' field; declare it 'let'");
        return;
    }
    if (resolved->type.kind != TypeKind::Int) {
        errors_.error(range.location, prefix + "needs an 'int' field");
        return;
    }
    std::vector<SymbolId> containers;
    const bool lo_valid = validate_range_bound(*range.lo, trait, qualified, containers);
    const bool hi_valid = validate_range_bound(*range.hi, trait, qualified, containers);
    if (!lo_valid || !hi_valid) {
        return;
    }
    resolved->range = ResolvedFieldRange{
        .lo = clone_expr(*range.lo), .hi = clone_expr(*range.hi), .containers = std::move(containers)};
}

bool SemanticAnalyzer::validate_range_bound(ExprNode& bound,
                                            const TraitNode& trait,
                                            const std::string& field_name,
                                            std::vector<SymbolId>& containers) {
    const auto context     = "range bound of '" + field_name + "'";
    const auto reject      = [&](const std::string& reason) { return reject_range_bound(bound, context, reason); };
    const auto not_int     = [&] { return reject(RANGE_BOUND_NOT_INT); };
    const auto require_int = [&] { return infer_expr_type(bound, {}, {}, nullptr).kind == TypeKind::Int || not_int(); };
    const auto not_allowed = [&] { return reject(range_bound_reads(trait.name)); };
    return std::visit(
        [&](auto& e) -> bool {
            using E = std::decay_t<decltype(e)>;
            if constexpr (std::is_same_v<E, LiteralExpr>) {
                return e.kind == LiteralExpr::Kind::Int || not_int();
            } else if constexpr (std::is_same_v<E, IdentExpr>) {
                return validate_range_ident(e, bound, trait, context);
            } else if constexpr (std::is_same_v<E, UnaryExpr>) {
                return e.op == "-" ? validate_range_bound(*e.operand, trait, field_name, containers) : not_int();
            } else if constexpr (std::is_same_v<E, BinaryExpr>) {
                if (!is_int_arithmetic(e.op)) {
                    return not_int();
                }
                const bool left = validate_range_bound(*e.left, trait, field_name, containers);
                return validate_range_bound(*e.right, trait, field_name, containers) && left;
            } else if constexpr (std::is_same_v<E, CallExpr>) {
                return reject("can't call a function");
            } else if constexpr (std::is_same_v<E, MemberExpr>) {
                if (auto* access = std::get_if<TraitAccessExpr>(&e.object->expr)) {
                    return validate_container_read(*access, e.member, trait, context, containers);
                }
                return resolve_const_member(e, {}) ? require_int() : not_allowed();
            } else {
                return not_allowed();
            }
        },
        bound.expr);
}

bool SemanticAnalyzer::reject_range_bound(const ExprNode& bound,
                                          const std::string& context,
                                          const std::string& reason) {
    errors_.error(bound.location, context + " " + reason);
    return false;
}

bool SemanticAnalyzer::validate_range_ident(IdentExpr& ident,
                                            const ExprNode& bound,
                                            const TraitNode& trait,
                                            const std::string& context) {
    const auto* own = find_field_node(trait, ident.name);
    if (own == nullptr && !resolve_const_ident(ident)) {
        return reject_range_bound(bound, context, range_bound_reads(trait.name));
    }
    if (own == nullptr) {
        return infer_expr_type(bound, {}, {}, nullptr).kind == TypeKind::Int ||
               reject_range_bound(bound, context, RANGE_BOUND_NOT_INT);
    }
    if (!own->modifiers.is_let) {
        return reject_range_bound(
            bound, context, "reads '" + trait.name + "." + ident.name + "', which is not a 'let' field");
    }
    const auto* resolved = find_field_in(result_.traits.at(trait.name).fields, ident.name);
    return (resolved != nullptr && resolved->type.kind == TypeKind::Int) ||
           reject_range_bound(bound, context, RANGE_BOUND_NOT_INT);
}

bool SemanticAnalyzer::validate_container_read(TraitAccessExpr& access,
                                               const std::string& member,
                                               const TraitNode& trait,
                                               const std::string& context,
                                               std::vector<SymbolId>& containers) {
    const auto reject = [&](const std::string& reason) {
        errors_.error(access.location, context + " " + reason);
        return false;
    };
    const auto* handle       = std::get_if<IdentExpr>(&access.object->expr);
    const auto* handle_field = handle == nullptr ? nullptr : find_field_node(trait, handle->name);
    const auto* resolved_handle =
        handle_field == nullptr ? nullptr : find_field_in(result_.traits.at(trait.name).fields, handle->name);
    if (resolved_handle == nullptr || !resolved_handle->is_let || resolved_handle->type.kind != TypeKind::EntityId) {
        const auto spelling = handle == nullptr ? std::string{"its object"} : "'" + handle->name + "'";
        return reject("reads through " + spelling + ", which is not a 'let entity_id' field of '" + trait.name +
                      "'");
    }
    const auto container = try_resolve_trait_ref_to_symbol(access.trait_name);
    const auto* resolved = container.has_value() ? find_resolved_trait(*container) : nullptr;
    if (resolved == nullptr) {
        return reject("reads unknown trait '" + access.trait_name + "'");
    }
    access.resolved_trait_id = *container;
    const auto qualified     = access.trait_name + "." + member;
    const auto* field        = find_field_in(resolved->fields, member);
    if (field == nullptr) {
        return reject("reads unknown field '" + qualified + "'");
    }
    if (!field->is_let) {
        return reject("reads '" + qualified + "', which is not a 'let' field");
    }
    if (field->type.kind != TypeKind::Int) {
        return reject(RANGE_BOUND_NOT_INT);
    }
    if (!std::ranges::contains(containers, *container)) {
        containers.push_back(*container);
    }
    return true;
}

// ── Clamped var fields ──────────────────────────────────────────────────────

namespace {

bool clampable(TypeKind kind) {
    return kind == TypeKind::Int || kind == TypeKind::Float || kind == TypeKind::Duration;
}

std::string clamp_type_article(TypeKind kind) {
    switch (kind) {
        case TypeKind::Int:
            return "an 'int'";
        case TypeKind::Float:
            return "a 'float'";
        default:
            return "a 'duration'";
    }
}

// A constant bound folded at compile time: `int` or `duration` units, or a `float`.
struct FoldedBound {
    std::int64_t integer = 0;
    float real           = 0.0F;
};

std::optional<FoldedBound> fold_clamp_bound(const ExprNode& bound,
                                            const std::unordered_map<std::string, const ExprNode*>& constants) {
    std::unordered_set<std::string> evaluating;
    const auto value = evaluate_numeric_constant(bound, constants, evaluating, true);
    if (!value.has_value()) {
        return std::nullopt;
    }
    return FoldedBound{.integer = value->kind == TypeKind::Duration ? value->duration.units
                                                                    : static_cast<std::int64_t>(value->value),
                       .real    = static_cast<float>(value->value)};
}

std::string describe_clamp_constant(const FoldedBound& bound, TypeKind kind) {
    if (kind == TypeKind::Float) {
        auto text = std::format("{}", bound.real);
        return text.find_first_of(".ein") == std::string::npos ? text + ".0" : text;
    }
    if (kind == TypeKind::Duration) {
        return duration_text(Duration{bound.integer});
    }
    return std::to_string(bound.integer);
}

bool clamp_bounds_cross(const FoldedBound& min, const FoldedBound& max, TypeKind kind) {
    return kind == TypeKind::Float ? min.real > max.real : min.integer > max.integer;
}

}  // namespace

void SemanticAnalyzer::validate_field_clamp(const TraitNode& trait, FieldNode& field) {
    const auto qualified = trait.name + "." + field.name;
    const auto prefix    = "'clamped' on field '" + qualified + "' ";
    auto& clamp          = *field.clamp;
    auto* resolved       = find_resolved_field(trait.name, field.name);
    if (resolved == nullptr) {
        return;
    }
    const char* problem = nullptr;
    if (trait.state.has_value()) {
        problem = "is not allowed on a state variant";
    } else if (!field.modifiers.is_var) {
        problem = "needs a 'var' field; a 'let' field uses 'in range'";
    } else if (!clampable(resolved->type.kind)) {
        problem = "needs an 'int', 'float' or 'duration' field";
    } else if (!trait.dimensions.empty()) {
        problem = "is not supported on a cell field";
    } else if (clamp.min == nullptr && clamp.max == nullptr) {
        problem = "needs 'min', 'max' or both";
    }
    if (problem != nullptr) {
        errors_.error(clamp.location, prefix + problem);
        return;
    }
    const auto context = "clamped bound of '" + qualified + "'";
    ResolvedFieldClamp result;
    bool valid = true;
    for (auto [source, target] : {std::pair{&clamp.min, &result.min}, std::pair{&clamp.max, &result.max}}) {
        if (*source == nullptr) {
            continue;
        }
        *target = resolve_clamp_bound(**source, trait, *resolved, context);
        valid   = valid && target->has_value();
    }
    if (!valid) {
        return;
    }
    const auto fold = [&](const std::unique_ptr<ExprNode>& source,
                          const std::optional<ResolvedClampBound>& bound) -> std::optional<FoldedBound> {
        if (!bound.has_value() || !bound->let_field.empty()) {
            return std::nullopt;
        }
        return fold_clamp_bound(*source, const_initializers_);
    };
    const auto kind = resolved->type.kind;
    const auto min  = fold(clamp.min, result.min);
    const auto max  = fold(clamp.max, result.max);
    if (min.has_value() && max.has_value() && clamp_bounds_cross(*min, *max, kind)) {
        errors_.error(clamp.location,
                      "clamped bounds of '" + qualified + "' cross: min " + describe_clamp_constant(*min, kind) +
                          " is above max " + describe_clamp_constant(*max, kind));
        return;
    }
    resolved->clamp = std::move(result);
}

std::optional<ResolvedClampBound> SemanticAnalyzer::resolve_clamp_bound(ExprNode& bound,
                                                                        const TraitNode& trait,
                                                                        const ResolvedField& field,
                                                                        const std::string& context) {
    const auto reject = [&](const std::string& reason) -> std::optional<ResolvedClampBound> {
        errors_.error(bound.location, context + " " + reason);
        return std::nullopt;
    };
    const auto wrong_type = [&] { return reject("must be " + clamp_type_article(field.type.kind) + " expression"); };
    const auto* ident     = std::get_if<IdentExpr>(&bound.expr);
    const auto* own       = ident == nullptr ? nullptr : find_field_node(trait, ident->name);
    if (own != nullptr) {
        if (!own->modifiers.is_let) {
            return reject("reads '" + ident->name +
                          "', which is not a 'let' field: a bound must be fixed for the field's life");
        }
        const auto* resolved = find_field_in(result_.traits.at(trait.name).fields, ident->name);
        if (resolved == nullptr || resolved->type.kind != field.type.kind) {
            return wrong_type();
        }
        return ResolvedClampBound{.expr = clone_expr(bound), .let_field = ident->name};
    }
    if (ident != nullptr && !const_initializers_.contains(ident->name)) {
        return reject("reads unknown field '" + ident->name + "'");
    }
    if (!is_clamp_constant(bound)) {
        return reject("can read only literals, constants and 'let' fields of '" + trait.name + "'");
    }
    if (infer_expr_type(bound, {}, {}, nullptr).kind != field.type.kind) {
        return wrong_type();
    }
    return ResolvedClampBound{.expr = clone_expr(bound)};
}

// NOLINTNEXTLINE(misc-no-recursion) -- a bound is an expression tree
bool SemanticAnalyzer::is_clamp_constant(ExprNode& bound) {
    return std::visit(
        [&](auto& e) -> bool {
            using E = std::decay_t<decltype(e)>;
            if constexpr (std::is_same_v<E, LiteralExpr>) {
                return e.kind == LiteralExpr::Kind::Int || e.kind == LiteralExpr::Kind::Float ||
                       e.kind == LiteralExpr::Kind::Duration;
            } else if constexpr (std::is_same_v<E, IdentExpr>) {
                return resolve_const_ident(e);
            } else if constexpr (std::is_same_v<E, UnaryExpr>) {
                return e.op == "-" && is_clamp_constant(*e.operand);
            } else if constexpr (std::is_same_v<E, BinaryExpr>) {
                return is_int_arithmetic(e.op) && is_clamp_constant(*e.left) && is_clamp_constant(*e.right);
            } else if constexpr (std::is_same_v<E, MemberExpr>) {
                return !std::holds_alternative<TraitAccessExpr>(e.object->expr) && resolve_const_member(e, {});
            } else {
                return false;
            }
        },
        bound.expr);
}

// ── Module constants (dsl-const-expressions) ────────────────────────────────

bool SemanticAnalyzer::resolve_const_ident(IdentExpr& ident) const {
    if (ident.template_slot.has_value() || !const_initializers_.contains(ident.name)) {
        return false;
    }
    ident.resolved_const_id = make_symbol_id(SymbolKind::Const, current_module_id_, ident.name);
    return true;
}

bool SemanticAnalyzer::resolve_input_ident(IdentExpr& ident) const {
    if (ident.template_slot.has_value() || !result_.inputs.contains(ident.name)) {
        return false;
    }
    ident.resolved_input_id = make_symbol_id(SymbolKind::Input, current_module_id_, ident.name);
    return true;
}

bool SemanticAnalyzer::resolve_input_member(MemberExpr& member, const std::unordered_set<std::string>& shadowed) const {
    if (member.resolved_input_id.has_value()) {
        return true;
    }
    const auto chain = member_chain_segments(member);
    if (!chain.has_value() || shadowed.contains(chain->front())) {
        return false;
    }
    const auto resolved = resolve_name(*chain);
    if (!resolved.has_value() || !resolved->member_segments.empty() || resolved->symbol.kind != SymbolKind::Input) {
        return false;
    }
    const auto& input  = resolved->symbol;
    const auto* module = find_imported_module(input.module.name);
    const auto action  = module == nullptr ? result_.inputs.at(input.local_name) : module->inputs.at(input.local_name);
    if (module != nullptr && !action.is_pub) {
        errors_.error(member.location,
                      "input '" + input.local_name + "' is not public in module '" + input.module.name + "'");
    }
    member.resolved_input_id   = input;
    member.resolved_input_type = action.type;
    return true;
}

bool SemanticAnalyzer::resolve_const_member(MemberExpr& member, const std::unordered_set<std::string>& shadowed) const {
    const auto chain = member_chain_segments(member);
    if (!chain.has_value() || shadowed.contains(chain->front()) || const_initializers_.contains(chain->front())) {
        return false;
    }
    const auto resolved = resolve_name(*chain);
    if (!resolved.has_value() || !resolved->member_segments.empty()) {
        return false;
    }
    if (resolved->symbol.kind == SymbolKind::Asset) {
        return resolve_asset_member(member, resolved->symbol);
    }
    if (resolved->symbol.kind != SymbolKind::Const) {
        return false;
    }
    member.resolved_const_id = resolved->symbol;
    return true;
}

bool SemanticAnalyzer::resolve_asset_member(MemberExpr& member, const SymbolId& asset) const {
    for (const auto& [qualifier, syms] : imports_.modules) {
        if (syms.module_name != asset.module.name) {
            continue;
        }
        if (const auto found = syms.assets.find(asset.local_name); found != syms.assets.end()) {
            member.resolved_asset_id   = asset;
            member.resolved_asset_type = found->second;
            return true;
        }
    }
    return false;
}

bool SemanticAnalyzer::phase_is_periodic(const SymbolId& phase) const {
    if (const auto* local = find_local_phase(phase); local != nullptr) {
        return local->has_every;
    }
    const auto* imported = find_imported_phase(phase);
    return imported != nullptr && imported->every_seconds.has_value();
}

// `<phase>.dt` outside that phase's handlers: a periodic phase's interval is a
// constant; any other phase's dt only exists while its handlers run.
bool SemanticAnalyzer::resolve_phase_dt(MemberExpr& member, const std::unordered_set<std::string>& shadowed) const {
    if (member.resolved_phase_dt.has_value()) {
        return true;
    }
    if (member.member != "dt" && member.member != "delta") {
        return false;
    }
    const auto chain = member_chain_segments(member);
    if (!chain.has_value() || chain->size() < 2) {
        return false;
    }
    for (std::size_t length = 1; length < chain->size(); ++length) {
        if (shadowed.contains(join_segments(*chain, 0, length))) {
            return false;
        }
    }
    const auto resolved = resolve_name(*chain);
    if (!resolved.has_value() || resolved->symbol.kind != SymbolKind::Phase || resolved->member_segments.size() != 1) {
        return false;
    }
    member.resolved_phase_dt = resolved->symbol;
    if (!phase_is_periodic(resolved->symbol)) {
        const auto phase = join_segments(*chain, 0, chain->size() - 1);
        errors_.error(member.location,
                      "'" + phase + "." + member.member + "' is only available inside '" + phase +
                          "' handlers; only a phase with `every:` has a constant " + member.member);
    }
    return true;
}

// Declaration-level expressions have no locals, so every name that matches a
// constant is one. Handler and func bodies resolve through the named-access walk,
// which knows their lexical scopes.
void SemanticAnalyzer::resolve_declaration_const_refs(ProgramNode& program) {
    for (auto& decl : program.declarations) {
        if (auto* block = std::get_if<ConstBlockNode>(&decl)) {
            for (auto& assignment : block->assignments) {
                resolve_const_refs(*assignment.value);
            }
        } else if (auto* trait = std::get_if<TraitNode>(&decl)) {
            for (auto& field : trait->fields) {
                if (field.default_value.has_value()) {
                    resolve_const_refs(**field.default_value);
                }
            }
        } else if (auto* tmpl = std::get_if<TemplateNode>(&decl)) {
            for (auto& parameter : tmpl->parameters) {
                if (parameter.default_value.has_value()) {
                    resolve_const_refs(**parameter.default_value);
                }
            }
            resolve_const_refs(tmpl->traits);
            resolve_const_refs(tmpl->template_uses);
            resolve_const_refs(tmpl->children);
        } else if (auto* entity = std::get_if<EntityNode>(&decl)) {
            resolve_const_refs(entity->arguments.values);
            resolve_const_refs(entity->traits);
            resolve_const_refs(entity->template_uses);
            resolve_const_refs(entity->children);
            resolve_const_refs(entity->child_overrides);
        }
    }
}

void SemanticAnalyzer::resolve_const_refs(ExprNode& expr) const {
    const std::unordered_set<std::string> no_locals;
    visit_expression(expr, [&](ExprNode& node) {
        if (auto* ident = std::get_if<IdentExpr>(&node.expr)) {
            if (!resolve_const_ident(*ident)) {
                resolve_input_ident(*ident);
            }
        } else if (auto* member = std::get_if<MemberExpr>(&node.expr)) {
            if (!resolve_const_member(*member, no_locals) && !resolve_input_member(*member, no_locals)) {
                resolve_phase_dt(*member, no_locals);
            }
        }
    });
}

void SemanticAnalyzer::resolve_const_refs(std::vector<FieldAssignment>& fields) const {
    for (auto& field : fields) {
        resolve_const_refs(*field.value);
    }
}

void SemanticAnalyzer::resolve_const_refs(std::vector<ArchetypeTraitEntry>& traits) const {
    for (auto& trait : traits) {
        resolve_const_refs(trait.assignments);
    }
}

void SemanticAnalyzer::resolve_const_refs(std::vector<ArchetypeTemplateUseEntry>& uses) const {
    for (auto& use : uses) {
        resolve_const_refs(use.arguments.values);
    }
}

void SemanticAnalyzer::resolve_const_refs(std::vector<ChildOverrideNode>& overrides) const {
    for (auto& child : overrides) {
        resolve_const_refs(child.traits);
        resolve_const_refs(child.children);
    }
}

void SemanticAnalyzer::resolve_const_refs(std::vector<ChildArchetypeNode>& children) const {
    for (auto& child : children) {
        resolve_const_refs(child.arguments.values);
        resolve_const_refs(child.template_uses);
        resolve_const_refs(child.traits);
        resolve_const_refs(child.children);
        resolve_const_refs(child.child_overrides);
    }
}

TypeInfo SemanticAnalyzer::find_const_type(const SymbolId& symbol) const {
    const auto* constant = find_resolved_const(symbol);
    return constant == nullptr ? make_unknown_type() : constant->type;
}

const ResolvedConst* SemanticAnalyzer::find_resolved_const(const SymbolId& symbol) const {
    if (symbol.module == current_module_id_) {
        const auto found = result_.consts.find(symbol.local_name);
        return found == result_.consts.end() ? nullptr : &found->second;
    }
    for (const auto& [_, imported] : imports_.modules) {
        if (imported.module_name != symbol.module.name) {
            continue;
        }
        if (const auto found = imported.consts.find(symbol.local_name); found != imported.consts.end()) {
            return &found->second;
        }
    }
    return nullptr;
}

// A GLSL-portable constant has a scalar, vector, or color type and a value
// built only from operations the drawing-rule emitter can translate.
bool SemanticAnalyzer::const_is_glsl_portable(const ExprNode& value, const TypeInfo& type) const {
    if (!is_glsl_value_type(type.kind)) {
        return false;
    }
    bool portable = true;
    visit_expression(value, [&](const ExprNode& node) {
        std::visit(
            [&](const auto& e) {
                using E = std::decay_t<decltype(e)>;
                if constexpr (std::is_same_v<E, LiteralExpr>) {
                    portable = portable && e.kind != LiteralExpr::Kind::String;
                } else if constexpr (std::is_same_v<E, IdentExpr> || std::is_same_v<E, MemberExpr>) {
                    const auto* constant = e.resolved_const_id.has_value() ? find_resolved_const(*e.resolved_const_id)
                                                                          : nullptr;
                    portable = portable && (constant == nullptr || constant->glsl_portable);
                } else if constexpr (std::is_same_v<E, CallExpr>) {
                    portable = portable && call_is_glsl_translatable(e);
                } else if constexpr (!std::is_same_v<E, UnaryExpr> && !std::is_same_v<E, BinaryExpr> &&
                                     !std::is_same_v<E, IfExpr> && !std::is_same_v<E, MatchExpr>) {
                    portable = false;
                }
            },
            node.expr);
    });
    return portable;
}

bool SemanticAnalyzer::call_is_glsl_translatable(const CallExpr& call) const {
    if (is_shader_value_constructor(call)) {
        return true;
    }
    const auto* func = call.resolved_callee_id.has_value() ? find_resolved_func(*call.resolved_callee_id) : nullptr;
    return func != nullptr && stage_may_call(*func, *call.resolved_callee_id);
}

void SemanticAnalyzer::check_stage_constant(const SymbolId& symbol,
                                            const SourceLocation& location,
                                            const char* stage_desc) const {
    const auto* constant = find_resolved_const(symbol);
    if (constant == nullptr || constant->glsl_portable) {
        return;
    }
    const auto name = symbol.module == current_module_id_ ? symbol.local_name : make_canonical_id(symbol);
    errors_.error(location,
                  std::format("{}-stage handler cannot read constant '{}': a stage handler may only read "
                              "int, float, bool, vec2, vec3, or color constants built from GLSL-translatable "
                              "operations",
                              stage_desc,
                              name));
}

// Names of this module's constants that `assignment`'s value reads, in first-read order.
std::vector<std::string> SemanticAnalyzer::const_dependencies(const ConstAssignment& assignment) const {
    std::vector<std::string> names;
    visit_expression(*assignment.value, [&](const ExprNode& node) {
        std::optional<SymbolId> symbol;
        if (const auto* ident = std::get_if<IdentExpr>(&node.expr)) {
            symbol = ident->resolved_const_id;
        } else if (const auto* member = std::get_if<MemberExpr>(&node.expr)) {
            symbol = member->resolved_const_id;
        }
        if (symbol.has_value() && symbol->module == current_module_id_ &&
            !std::ranges::contains(names, symbol->local_name)) {
            names.push_back(symbol->local_name);
        }
    });
    return names;
}

// Depth-first order in which every constant follows the constants it reads;
// a back edge is a cycle, reported with every constant on it.
std::vector<ConstAssignment*> SemanticAnalyzer::order_constants(ProgramNode& program) {
    std::vector<ConstAssignment*> declared;
    std::unordered_map<std::string, ConstAssignment*> by_name;
    for (auto& decl : program.declarations) {
        if (auto* block = std::get_if<ConstBlockNode>(&decl)) {
            for (auto& assignment : block->assignments) {
                declared.push_back(&assignment);
                by_name.emplace(assignment.name, &assignment);
            }
        }
    }

    enum class Mark : std::uint8_t { Visiting, Done };
    std::unordered_map<std::string, Mark> marks;
    std::vector<std::string> stack;
    std::vector<ConstAssignment*> order;
    std::function<void(ConstAssignment&)> visit = [&](ConstAssignment& assignment) {
        marks[assignment.name] = Mark::Visiting;
        stack.push_back(assignment.name);
        for (const auto& name : const_dependencies(assignment)) {
            const auto mark  = marks.find(name);
            const auto found = by_name.find(name);
            if (mark == marks.end() && found != by_name.end()) {
                visit(*found->second);
            } else if (mark != marks.end() && mark->second == Mark::Visiting) {
                std::string cycle = "constant cycle: ";
                for (auto it = std::ranges::find(stack, name); it != stack.end(); ++it) {
                    cycle += *it;
                    cycle += " -> ";
                }
                cycle += name;
                errors_.error(found->second->location, cycle);
            }
        }
        stack.pop_back();
        marks[assignment.name] = Mark::Done;
        order.push_back(&assignment);
    };
    for (auto* assignment : declared) {
        if (!marks.contains(assignment->name)) {
            visit(*assignment);
        }
    }
    return order;
}

// Types each constant after the constants it reads, checking any declared type.
void SemanticAnalyzer::order_and_type_constants(ProgramNode& program) {
    for (auto* assignment : order_constants(program)) {
        ResolvedConst resolved;
        resolved.name          = assignment->name;
        resolved.type          = constant_type(*assignment);
        resolved.glsl_portable = const_is_glsl_portable(*assignment->value, resolved.type);
        assign_canonical_identity(resolved, *assignment->resolved_const_id);
        result_.consts[assignment->name] = std::move(resolved);
        result_.const_order.push_back(*assignment->resolved_const_id);
    }
}

static std::optional<TypeInfo> asset_handle_type(TypeKind kind);

std::optional<SemanticAnalyzer::AssetRead> SemanticAnalyzer::read_asset(const ExprNode& read) const {
    if (const auto* member = std::get_if<MemberExpr>(&read.expr);
        member != nullptr && member->resolved_asset_id && member->resolved_asset_type) {
        return AssetRead{.id = make_canonical_id(*member->resolved_asset_id), .kind = *member->resolved_asset_type};
    }
    const auto* ident = std::get_if<IdentExpr>(&read.expr);
    const auto found  = ident == nullptr ? asset_decl_types_.end() : asset_decl_types_.find(ident->name);
    if (found == asset_decl_types_.end()) {
        return std::nullopt;
    }
    return AssetRead{.id = current_module_name_ + "." + ident->name, .kind = found->second};
}

// Func translatability and constant portability can depend on each other, so both only narrow until stable.
void SemanticAnalyzer::refine_glsl_portability(const ProgramNode& program) {
    const StageTranslationLookups lookups{
        .func      = [this](const SymbolId& symbol) { return find_resolved_func(symbol); },
        .constant  = [this](const SymbolId& symbol) { return find_resolved_const(symbol); },
        .structure = [this](const SymbolId& symbol) { return find_resolved_struct(symbol); },
        .asset     = [this](const ExprNode& read) {
            auto asset = read_asset(read);
            return asset.has_value() ? std::move(asset->id) : std::string();
        }};
    const auto narrow_func = [&](const FuncNode& func) {
        const auto found = result_.funcs.find(func.name);
        if (found == result_.funcs.end() || !found->second.stage_translatable) {
            return false;
        }
        auto blocker = stage_func_blocker(func, found->second, lookups);
        if (blocker.empty()) {
            return false;
        }
        found->second.stage_translatable = false;
        found->second.stage_blocker      = std::move(blocker);
        return true;
    };
    const auto narrow_const = [this](const ConstAssignment& assignment) {
        const auto found = result_.consts.find(assignment.name);
        if (found == result_.consts.end() || !found->second.glsl_portable) {
            return false;
        }
        found->second.glsl_portable = const_is_glsl_portable(*assignment.value, found->second.type);
        return !found->second.glsl_portable;
    };
    for (bool changed = true; changed;) {
        changed = false;
        for (const auto& decl : program.declarations) {
            if (const auto* func = std::get_if<FuncNode>(&decl)) {
                changed = narrow_func(*func) || changed;
            } else if (const auto* block = std::get_if<ConstBlockNode>(&decl)) {
                for (const auto& assignment : block->assignments) {
                    changed = narrow_const(assignment) || changed;
                }
            }
        }
    }
    mark_fragment_only_funcs(program, lookups);
}

// A func that reaches a fragment-only extern, through any chain of calls, runs only in a fragment stage.
void SemanticAnalyzer::mark_fragment_only_funcs(const ProgramNode& program, const StageTranslationLookups& lookups) {
    for (bool changed = true; changed;) {
        changed = false;
        for (const auto& decl : program.declarations) {
            const auto* func = std::get_if<FuncNode>(&decl);
            const auto found = func == nullptr ? result_.funcs.end() : result_.funcs.find(func->name);
            if (found == result_.funcs.end() || !found->second.fragment_only_call.empty()) {
                continue;
            }
            found->second.fragment_only_call = fragment_only_call(*func, lookups);
            changed = changed || !found->second.fragment_only_call.empty();
        }
    }
}

TypeInfo SemanticAnalyzer::constant_type(const ConstAssignment& assignment) {
    auto type               = infer_expr_type(*assignment.value, {}, {}, nullptr);
    const bool open_element = type.kind == TypeKind::List &&
                              (type.element == nullptr || type.element->kind == TypeKind::Unknown);
    if (!assignment.type.has_value()) {
        if (open_element) {
            errors_.error(assignment.location, "constant '" + assignment.name +
                                                   "' needs a type annotation, for example `" + assignment.name +
                                                   ": list[T] = []`");
        }
        return type;
    }
    auto declared = resolve_type_ref(*assignment.type);
    if (report_duration_mismatch(declared, type, *assignment.value, assignment.location)) {
        return declared;
    }
    const bool fits = (open_element && declared.kind == TypeKind::List) || type.kind == TypeKind::Unknown ||
                      declared.kind == TypeKind::Unknown || same_type(declared, type);
    if (!fits) {
        errors_.error(assignment.location, "constant '" + assignment.name + "': value type '" +
                                               type_display_name(type) + "' does not match the declared type '" +
                                               type_display_name(declared) + "'");
    }
    return declared;
}

// Accepts exactly the const-expression forms; reports the first offending
// sub-expression as "<context>: <reason>".
bool SemanticAnalyzer::validate_const_expression(const ExprNode& expr, const std::string& context, bool whole_value) {
    return std::visit(
        [&](const auto& e) -> bool {
            using E = std::decay_t<decltype(e)>;
            if constexpr (std::is_same_v<E, LiteralExpr>) {
                return e.kind != LiteralExpr::Kind::String || whole_value ||
                       reject_const(expr.location, context, "string operators are not const expressions");
            } else if constexpr (std::is_same_v<E, IdentExpr>) {
                return validate_const_ident(e, expr.location, context);
            } else if constexpr (std::is_same_v<E, SelfExpr>) {
                return reject_const(expr.location, context, "a constant cannot use `self`");
            } else if constexpr (std::is_same_v<E, UnaryExpr>) {
                return validate_const_expression(*e.operand, context, false);
            } else if constexpr (std::is_same_v<E, BinaryExpr>) {
                return validate_const_expression(*e.left, context, false) &&
                       validate_const_expression(*e.right, context, false);
            } else if constexpr (std::is_same_v<E, ListExpr>) {
                return validate_const_expressions(e.elements, context, false);
            } else if constexpr (std::is_same_v<E, CallExpr>) {
                return validate_const_call(e, expr.location, context);
            } else if constexpr (std::is_same_v<E, MemberExpr>) {
                return validate_const_member(e, expr.location, context);
            } else if constexpr (std::is_same_v<E, SpawnExpr>) {
                return reject_const(expr.location, context, "a constant cannot spawn an entity");
            } else if constexpr (std::is_same_v<E, QueryCallExpr>) {
                return reject_const(expr.location, context, "a constant cannot query the world");
            } else if constexpr (std::is_same_v<E, IfExpr>) {
                return validate_const_expression(*e.condition, context, false) &&
                       validate_const_expression(*e.then_expr, context, whole_value) &&
                       validate_const_expression(*e.else_expr, context, whole_value);
            } else if constexpr (std::is_same_v<E, MatchExpr>) {
                return validate_const_expression(*e.subject, context, false) &&
                       std::ranges::all_of(e.arms, [&](const MatchArm& arm) {
                           return (is_wildcard_pattern(*arm.pattern) ||
                                   validate_const_expression(*arm.pattern, context, false)) &&
                                  validate_const_expression(*arm.body, context, whole_value);
                       });
            } else {
                return reject_const(expr.location, context, "this expression is not a const expression");
            }
        },
        expr.expr);
}

bool SemanticAnalyzer::reject_const(const SourceLocation& location,
                                    const std::string& context,
                                    const std::string& reason) {
    errors_.error(location, context + ": " + reason);
    return false;
}

bool SemanticAnalyzer::validate_const_expressions(const std::vector<std::unique_ptr<ExprNode>>& values,
                                                  const std::string& context,
                                                  bool whole_values) {
    return std::ranges::all_of(
        values, [&](const auto& value) { return validate_const_expression(*value, context, whole_values); });
}

bool SemanticAnalyzer::validate_const_ident(const IdentExpr& ident,
                                            const SourceLocation& location,
                                            const std::string& context) {
    if (ident.resolved_const_id.has_value()) {
        return true;
    }
    if (ident.resolved_entity_id.has_value() || entity_names_.contains(ident.name)) {
        return reject_const(location, context, "a constant cannot name an entity ('" + ident.name + "')");
    }
    return reject_const(location, context, "'" + ident.name + "' is not a constant");
}

bool SemanticAnalyzer::validate_const_call(const CallExpr& call,
                                           const SourceLocation& location,
                                           const std::string& context) {
    if (call.resolved_struct_id.has_value()) {
        return validate_const_expressions(call.args, context, true);
    }
    if (is_builtin_value_constructor(call)) {
        return validate_const_expressions(call.args, context, false);
    }
    const auto* function = call.resolved_callee_id.has_value() ? find_resolved_func(*call.resolved_callee_id) : nullptr;
    const auto segments = callee_chain_segments(*call.callee);
    const auto spelled  = segments.has_value() ? join_segments(*segments, 0, segments->size()) : "call";
    if (function != nullptr && measures_text(*call.resolved_callee_id)) {
        return reject_const(location, context, "call to '" + spelled + "' needs the font, which loads after constants");
    }
    if (function != nullptr && function->effect_summary.has_value() && function->effect_summary->empty()) {
        return validate_const_expressions(call.args, context, false);
    }
    return reject_const(location, context, "call to '" + spelled + "' is not pure; constants must be pure");
}

// A member read is constant when it names a constant or enum value, or reads a
// field of something constant (`ROBOT.speed`, `ORIGIN.x`, `UnitDef(...).health`).
bool SemanticAnalyzer::validate_const_member(const MemberExpr& member,
                                             const SourceLocation& location,
                                             const std::string& context) {
    if (member.resolved_const_id.has_value() || member.resolved_enum_member.has_value() ||
        member.resolved_phase_dt.has_value()) {
        return true;
    }
    const auto* owner = std::get_if<IdentExpr>(&member.object->expr);
    if (owner == nullptr) {
        const auto* inner = std::get_if<MemberExpr>(&member.object->expr);
        return (inner != nullptr && inner->resolved_const_id.has_value()) ||
               validate_const_expression(*member.object, context, false);
    }
    if (owner->resolved_const_id.has_value()) {
        return true;
    }
    const auto segments = member_chain_segments(member);
    const auto spelled  = segments.has_value() ? join_segments(*segments, 0, segments->size()) : member.member;
    const auto resolved = segments.has_value() ? resolve_name(*segments) : std::nullopt;
    if (resolved.has_value() && resolved->symbol.kind == SymbolKind::Trait) {
        return reject_const(location, context, "a constant cannot read a trait field ('" + spelled + "')");
    }
    if (member.resolved_entity_id.has_value()) {
        return reject_const(location, context, "a constant cannot name an entity ('" + spelled + "')");
    }
    return reject_const(location, context, "'" + spelled + "' is not a constant");
}

namespace {

std::string entity_id_object_spelling(const ExprNode& object) {
    if (const auto* ident = std::get_if<IdentExpr>(&object.expr)) {
        return ident->name;
    }
    if (std::holds_alternative<SelfExpr>(object.expr)) {
        return "self";
    }
    if (const auto* member = std::get_if<MemberExpr>(&object.expr)) {
        if (const auto chain = member_chain_segments(*member); chain.has_value()) {
            return join_segments(*chain, 0, chain->size());
        }
    }
    return "value";
}

std::string entity_id_write_message(const std::string& trait, const std::string& object) {
    return "can't write trait '" + trait + "' through entity_id '" + object + "'; use 'set " + trait + " on " +
           object + ":'";
}

std::string non_entity_trait_message(const ExprNode& object, const TypeInfo& type) {
    return "only entities carry traits; '" + entity_id_object_spelling(object) + "' is a '" + type_display_name(type) +
           "'";
}

const PairBindingScope* find_pair_binding(const PairScope* pair_scope, const std::string& name) {
    if (pair_scope == nullptr) {
        return nullptr;
    }
    const auto found = pair_scope->find(name);
    return found == pair_scope->end() ? nullptr : &found->second;
}

// The pair binding `expr` names, or null when it names no entity binding.
const PairBindingScope* pair_entity_binding(const PairScope* pair_scope, const ExprNode& expr) {
    const auto* ident   = std::get_if<IdentExpr>(&expr.expr);
    const auto* binding = ident == nullptr ? nullptr : find_pair_binding(pair_scope, ident->name);
    return binding == nullptr || binding->relation.has_value() ? nullptr : binding;
}

bool is_order_operator(const std::string& op) {
    return op == "<" || op == ">" || op == "<=" || op == ">=";
}

}  // namespace

std::string SemanticAnalyzer::entity_id_trait_label(const std::string& first, const std::string* second) const {
    if (second == nullptr || try_resolve_trait_ref_to_symbol(first).has_value()) {
        return first;
    }
    const auto qualified = first + "." + *second;
    return try_resolve_trait_ref_to_symbol(qualified).has_value() ? qualified : first;
}

void SemanticAnalyzer::report_entity_id_trait_read(const ExprNode& object,
                                                   const std::string& member,
                                                   const std::string* next_segment,
                                                   const SourceLocation& location) const {
    if (!reported_entity_id_reads_.emplace(object.location.filename, object.location.line, object.location.column)
             .second) {
        return;
    }
    errors_.error(location,
                  "can't read trait '" + entity_id_trait_label(member, next_segment) + "' through entity_id '" +
                      entity_id_object_spelling(object) + "'; read another entity's traits in a pairs: rule");
}

void SemanticAnalyzer::report_pair_read_only(const VarAssign& stmt, const PairBindingScope* binding) {
    if (binding != nullptr && binding->relation.has_value()) {
        errors_.error(stmt.location,
                      "relation rows are read-only; replace the row with `add " + binding->relation->local_name +
                          "(a, b):`");
        return;
    }
    if (binding != nullptr && binding->writability == PairBindingWritability::Writable) {
        errors_.error(stmt.location,
                      "pair-bound durable traits are read-only; assign a trait field through '" + stmt.name +
                          "' (e.g. '" + stmt.name + "[Trait].field = ...') rather than the binding itself");
        return;
    }
    if (binding != nullptr && binding->writability == PairBindingWritability::UnprovenPerLimit) {
        errors_.error(stmt.location,
                      "pair-bound durable traits are read-only; this rule's `limit:` count must be the literal 1 "
                      "(or a `const` initialized to 1) to make '" +
                          stmt.name + "' writable");
        return;
    }
    errors_.error(stmt.location, "pair-bound durable traits are read-only");
}

bool SemanticAnalyzer::reject_trait_access_write(
    const VarAssign& stmt,
    const TraitAccessExpr& access,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& locals,
    const ResolvedStruct* handler_event,
    const PairScope* pair_scope) {
    if (access.resolved_entity_id.has_value() || access.carrier_self || access.short_form) {
        return false;
    }
    if (access.pair_binding_index.has_value()) {
        const auto* binding = find_pair_binding(pair_scope, stmt.name);
        if (binding != nullptr && binding->writability == PairBindingWritability::Writable) {
            return false;
        }
        report_pair_read_only(stmt, binding);
        return true;
    }
    const auto row_end = row_end_trait(*access.object, pair_scope).has_value();
    const auto object =
        row_end ? make_unknown_type() : infer_expr_type(*access.object, filter_bindings, locals, handler_event, pair_scope);
    if (row_end || is_link_type(object)) {
        const auto spelling = entity_id_object_spelling(*access.object);
        const auto problem  = row_end ? "relation end '" + spelling + "' is read-only"
                                      : "can't write through link '" + spelling + "'";
        errors_.error(stmt.location, problem + "; use 'set " + access.trait_name + " on " + spelling + ":'");
    } else if (object.kind == TypeKind::EntityId) {
        errors_.error(stmt.location, entity_id_write_message(access.trait_name, entity_id_object_spelling(*access.object)));
    } else if (object.kind != TypeKind::Unknown) {
        errors_.error(stmt.location, non_entity_trait_message(*access.object, object));
    }
    return true;
}

bool SemanticAnalyzer::reject_entity_id_trait_write(
    const VarAssign& stmt,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& locals,
    const ResolvedStruct* handler_event,
    const PairScope* pair_scope) {
    if (stmt.path.empty() || (pair_scope != nullptr && pair_scope->contains(stmt.name))) {
        return false;
    }
    const auto local_it    = locals.find(stmt.name);
    const bool event_root = handler_event != nullptr && stmt.name == handler_event->name;
    if (local_it == locals.end() && !event_root) {
        return false;
    }
    ExprNode prefix(ExprNode::Variant{IdentExpr{.name = stmt.name, .location = stmt.location}}, stmt.location);
    auto prefix_type = local_it != locals.end() ? local_it->second : make_unknown_type();
    for (std::size_t index = 0; index < stmt.path.size(); ++index) {
        if (prefix_type.kind == TypeKind::EntityId) {
            std::vector<std::string> chain{stmt.name};
            chain.insert(chain.end(), stmt.path.begin(), stmt.path.begin() + static_cast<std::ptrdiff_t>(index));
            const auto* second = index + 1 < stmt.path.size() ? &stmt.path[index + 1] : nullptr;
            errors_.error(stmt.location,
                          entity_id_write_message(entity_id_trait_label(stmt.path[index], second),
                                                  join_segments(chain, 0, chain.size())));
            return true;
        }
        prefix = ExprNode(ExprNode::Variant{MemberExpr{.object = std::make_unique<ExprNode>(std::move(prefix)),
                                                       .member = stmt.path[index],
                                                       .resolved_enum_member = std::nullopt,
                                                       .location             = stmt.location}},
                          stmt.location);
        prefix_type = infer_expr_type(prefix, filter_bindings, locals, handler_event, pair_scope);
    }
    return false;
}

TypeInfo SemanticAnalyzer::infer_value_member_type(
    const MemberExpr& member,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& local_bindings,
    const ResolvedStruct* handler_event,
    const PairScope* pair_scope,
    const std::string* next_segment) const {
    const auto* inner = std::get_if<MemberExpr>(&member.object->expr);
    const auto object = inner != nullptr ? infer_member_expr_type(*inner,
                                                                  member.object->location,
                                                                  filter_bindings,
                                                                  local_bindings,
                                                                  handler_event,
                                                                  pair_scope,
                                                                  &member.member)
                                         : infer_expr_type(*member.object, filter_bindings, local_bindings,
                                                           handler_event, pair_scope);
    if (object.kind == TypeKind::EntityId) {
        report_entity_id_trait_read(*member.object, member.member, next_segment, member.location);
        return make_unknown_type();
    }
    if (object.kind == TypeKind::Struct && object.symbol_id.has_value()) {
        const auto* structure = find_resolved_struct(*object.symbol_id);
        return structure == nullptr ? make_unknown_type() : find_field_type_in(structure->fields, member.member);
    }
    return descend_vector_color_members(object, {member.member}, 0);
}

// ── Phase 3e: Rule Filter Validation (tasks 4.2, 4.4, 4.5, 4.6) ────────────

bool SemanticAnalyzer::resolve_filter_entry(const FilterEntry& entry, std::string& out_simple_name) {
    const auto& qname = entry.qualified_name;

    // Unified lookup: alias-, canonical-, and current-module-qualified plus
    // bare local/prelude spellings all resolve the same way.
    if (auto resolved = try_resolve_trait_or_slot_ref(qname)) {
        out_simple_name = resolved->local_name;
        return true;
    }

    auto dot = qname.rfind('.');
    if (dot != std::string::npos) {
        auto qualifier  = qname.substr(0, dot);
        auto trait_name = qname.substr(dot + 1);

        if (try_resolve_state_ref(qualifier).has_value()) {
            errors_.error(entry.location, "state '" + qualifier + "' has no variant '" + trait_name + "'");
            return false;
        }
        if (qualifier != current_module_name_ && find_imported_module(qualifier) == nullptr) {
            errors_.error(entry.location, "unknown module qualifier '" + qualifier + "' in filter");
            return false;
        }
        // ── Task 4.6: Non-pub helpful error ──────────────────────────────────
        auto np_it = imports_.non_pub_trait_names.find(qualifier);
        if (np_it != imports_.non_pub_trait_names.end() && np_it->second.contains(trait_name)) {
            errors_.error(entry.location,
                          "trait '" + trait_name + "' is not public in module '" + qualifier +
                              "'; did you mean to mark it as 'pub'?");
        } else {
            errors_.error(entry.location,
                          "rule filter references unknown trait '" + trait_name + "' in module '" + qualifier + "'");
        }
        return false;
    }

    // Bare name provided only by ordinary (non-prelude) imports: point at the
    // qualified spelling.
    if (!imports_.empty()) {
        auto it = imports_.trait_providers.find(qname);
        if (it != imports_.trait_providers.end()) {
            errors_.error(entry.location, imported_reference_diagnostic(imports_, "trait", qname, it->second));
            return false;
        }
    }

    errors_.error(entry.location, "unknown trait '" + qname + "' in filter");
    return false;
}

// ── Pair relations (dsl-pair-relations) ─────────────────────────────────────

PairScope SemanticAnalyzer::build_pair_scope(const RuleNode& rule) {
    auto scope = build_pair_scope(*rule.pairs);
    if (rule.reduce.has_value() && rule.reduce->per_binding.has_value()) {
        if (const auto binding = scope.find(*rule.reduce->per_binding); binding != scope.end()) {
            binding->second.writability = PairBindingWritability::Writable;
        }
        return scope;
    }
    if (!rule.limit.has_value()) {
        return scope;
    }
    for (const auto& part : rule.limit->parts) {
        if (part.from_endpoint.has_value()) {
            continue;
        }
        const auto binding = scope.find(part.binding);
        if (binding == scope.end()) {
            continue;
        }
        binding->second.writability =
            part.provably_one ? PairBindingWritability::Writable : PairBindingWritability::UnprovenPerLimit;
    }
    return scope;
}

PairScope SemanticAnalyzer::build_reduced_handler_scope(const RuleNode& rule) {
    if (!rule.reduce.has_value() || !rule.reduce->per_binding.has_value()) {
        return {};
    }
    return build_single_binding_scope(rule, *rule.reduce->per_binding);
}

PairScope SemanticAnalyzer::build_single_binding_scope(const RuleNode& rule, const std::string& binding) {
    PairScope scope;
    if (!rule.pairs.has_value()) {
        return scope;
    }
    auto full = build_pair_scope(rule);
    if (auto found = full.find(binding); found != full.end()) {
        scope.insert(std::move(*found));
    }
    return scope;
}

std::unordered_map<std::string, TypeInfo> SemanticAnalyzer::reducer_locals(const RuleNode& rule) {
    std::unordered_map<std::string, TypeInfo> locals;
    if (!rule.reduce.has_value()) {
        return locals;
    }
    for (const auto& reducer : rule.reduce->reducers) {
        TypeInfo type        = reducer.result_type;
        type.is_let          = true;
        locals[reducer.name] = std::move(type);
    }
    return locals;
}

PairScope SemanticAnalyzer::build_pair_scope(const PairClause& pairs) {
    PairScope scope;
    for (std::size_t index = 0; index < pairs.bindings.size(); ++index) {
        const auto& binding = pairs.bindings[index];
        PairBindingScope binding_scope;
        binding_scope.index    = index;
        binding_scope.relation = binding.resolved_relation_id;
        for (const auto& entry : binding.traits) {
            if (!entry.resolved_trait_id.has_value()) {
                continue;
            }
            binding_scope.trait_by_access_key[entry.qualified_name] = *entry.resolved_trait_id;
            if (entry.alias.has_value()) {
                binding_scope.trait_by_alias[*entry.alias] = entry.qualified_name;
            }
        }
        binding_scope.excluded = binding.exclude.resolved_trait_ids;
        scope[binding.name] = std::move(binding_scope);
    }
    return scope;
}

std::optional<std::pair<std::string, std::string>> find_pair_alias(const PairScope& pair_scope,
                                                                    const std::string& alias) {
    for (const auto& [binding_name, binding] : pair_scope) {
        if (const auto found = binding.trait_by_alias.find(alias); found != binding.trait_by_alias.end()) {
            return std::pair{binding_name, found->second};
        }
    }
    return std::nullopt;
}

void SemanticAnalyzer::validate_pair_bindings(RuleNode& rule) {
    if (!rule.pairs.has_value()) {
        return;
    }
    auto& pairs = *rule.pairs;

    // order by: is deliberately absent here — a pairs: rule may declare it
    // (dsl-pair-relations); only filter:/exclude: force a unary domain.
    const bool has_unary_clause = !rule.filter.entries.empty() || !rule.filter.trait_names.empty() ||
                                  !rule.exclude.entries.empty() || !rule.exclude.trait_names.empty();
    if (has_unary_clause) {
        errors_.error(pairs.location,
                      "rule '" + rule.name +
                          "' must choose one execution domain: `pairs:` cannot be combined with `each:` or "
                          "`without:`");
    }

    if (pairs.bindings.size() != 2) {
        return;  // cardinality already reported by the parser
    }

    if (pairs.bindings[0].name == pairs.bindings[1].name) {
        errors_.error(pairs.bindings[1].location,
                      "duplicate pair binding name '" + pairs.bindings[1].name + "' in rule '" + rule.name + "'");
    }

    for (auto& binding : pairs.bindings) {
        std::unordered_map<std::string, SourceLocation> seen_keys;
        for (auto& entry : binding.traits) {
            std::string simple_name;
            resolve_filter_entry(entry, simple_name);

            auto register_key = [&](const std::string& key, const SourceLocation& loc) {
                if (seen_keys.contains(key)) {
                    errors_.error(loc, "'" + key + "' is ambiguous on pair binding '" + binding.name + "'");
                } else {
                    seen_keys[key] = loc;
                }
            };
            register_key(entry.qualified_name, entry.location);
            if (entry.alias.has_value()) {
                register_key(*entry.alias, entry.location);
            }
        }
        validate_binding_exclusion(binding);
    }
    validate_pair_aliases(rule.name, pairs);
}

void SemanticAnalyzer::validate_binding_exclusion(const PairBindingNode& binding) {
    for (const auto& entry : binding.exclude.entries) {
        std::string simple_name;
        if (!resolve_filter_entry(entry, simple_name) || !entry.resolved_trait_id.has_value()) {
            continue;
        }
        const auto required = std::ranges::find(binding.traits, entry.resolved_trait_id, &FilterEntry::resolved_trait_id);
        if (required != binding.traits.end()) {
            errors_.error(entry.location,
                          "pair binding '" + binding.name + "' both requires and excludes '" + entry.qualified_name +
                              "'");
        }
    }
}

void SemanticAnalyzer::validate_pair_aliases(const std::string& rule_name, const PairClause& pairs) {
    std::unordered_set<std::string> earlier;
    for (const auto& binding : pairs.bindings) {
        std::unordered_set<std::string> own;
        for (const auto& entry : binding.traits) {
            if (!entry.alias.has_value()) {
                continue;
            }
            const auto& alias = *entry.alias;
            if (std::ranges::any_of(pairs.bindings, [&alias](const PairBindingNode& other) { return other.name == alias; })) {
                errors_.error(entry.location, std::format("alias '{}' clashes with a pair binding name", alias));
            } else if (earlier.contains(alias)) {
                errors_.error(entry.location, std::format("alias '{}' is declared twice in rule '{}'", alias, rule_name));
            }
            own.insert(alias);
        }
        earlier.merge(own);
    }
}

std::unordered_map<std::string, const ResolvedTrait*> SemanticAnalyzer::build_filter_bindings(
    const FilterClause& filter) const {
    std::unordered_map<std::string, const ResolvedTrait*> bindings;
    for (const auto& entry : filter.entries) {
        // Use the resolved id + full qualified name for canonical lookup so
        // this returns the correct trait even when multiple modules share a
        // local name (task 3.5).
        const auto* trait = find_resolved_trait(entry.resolved_trait_id, entry.qualified_name);
        auto dot          = entry.qualified_name.rfind('.');
        auto simple       = (dot != std::string::npos) ? entry.qualified_name.substr(dot + 1) : entry.qualified_name;
        if (trait != nullptr) {
            bindings[simple] = trait;
            if (entry.alias.has_value()) {
                bindings[*entry.alias] = trait;
            }
        }
    }
    for (const auto& name : filter.trait_names) {
        const auto* trait = find_resolved_trait(name);
        if (trait != nullptr) {
            bindings[name] = trait;
        }
    }
    return bindings;
}

std::vector<const ResolvedTrait*> SemanticAnalyzer::filter_trait_order(const FilterClause& filter) const {
    std::vector<const ResolvedTrait*> traits;
    const auto append = [&traits](const ResolvedTrait* trait) {
        if (trait != nullptr && !std::ranges::contains(traits, trait)) {
            traits.push_back(trait);
        }
    };
    for (const auto& entry : filter.entries) {
        append(find_resolved_trait(entry.resolved_trait_id, entry.qualified_name));
    }
    for (const auto& name : filter.trait_names) {
        append(find_resolved_trait(name));
    }
    return traits;
}

void SemanticAnalyzer::bind_lifecycle_trigger_alias(
    const EventHandlerNode& handler,
    std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    std::unordered_map<std::string, TypeInfo>& local_bindings) const {
    if (!handler.alias.has_value() || !handler.resolved_trigger.has_value() || !handler.has_lifecycle_trigger()) {
        return;
    }
    auto trait_symbol = handler.resolved_trigger->symbol;
    if (const auto lost = lost_link_of(handler); lost.has_value()) {
        trait_symbol = lost->holder;
    } else if (handler.resolved_trigger->kind == HandlerTriggerKind::TraitAdded) {
        if (const auto* trait = find_resolved_trait(make_canonical_id(trait_symbol)); trait != nullptr) {
            filter_bindings[*handler.alias] = trait;
        }
        return;
    }
    auto snapshot   = make_resolved_user_type(TypeKind::Struct, trait_symbol, trait_symbol.local_name);
    snapshot.is_let = true;
    local_bindings[*handler.alias] = std::move(snapshot);
}

/// The dotted source spelling of an expression that is a plain member chain
/// (`p.pos.y`), for diagnostics that want to name what they're rejecting.
/// Empty for any other expression shape — a computed key has no single
/// spelling to quote, so its diagnostics fall back to generic wording.
std::string member_chain_spelling(const ExprNode& expr) {
    const auto* member = std::get_if<MemberExpr>(&expr.expr);
    if (member == nullptr) {
        return {};
    }
    const auto chain = member_chain_segments(*member);
    if (!chain.has_value()) {
        return {};
    }
    return join_segments(*chain, 0, chain->size());
}

/// The binding a member-chain sort key reads through, or empty when the key
/// isn't rooted at a plain identifier. Takes the key's already-computed
/// member_chain_spelling so a caller that needs both doesn't walk the chain
/// twice.
std::string member_chain_root(const std::string& spelling) {
    const auto dot = spelling.find('.');
    return dot == std::string::npos ? spelling : spelling.substr(0, dot);
}

// Reports the out-of-scope-binding diagnostic for a sort key rooted at a name
// the rule's domain doesn't declare. Returns true when it reported, so the
// caller stops before type inference produces a vaguer second complaint.
bool SemanticAnalyzer::report_unbound_sort_key_root(
    const SortKey& key,
    const std::string& spelling,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const PairScope* pair_scope,
    const std::string& rule_name) {
    const auto root = member_chain_root(spelling);
    if (root.empty()) {
        return false;
    }
    if (pair_scope != nullptr && !pair_scope->contains(root)) {
        errors_.error(key.location, "'" + root + "' is not a declared pair binding in rule '" + rule_name + "'");
        return true;
    }
    if (pair_scope == nullptr && !filter_bindings.contains(root)) {
        errors_.error(key.location, "sort key alias '" + root + "' is not declared in each:");
        return true;
    }
    return false;
}

void SemanticAnalyzer::validate_order_by_key(
    const SortKey& key,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const PairScope* pair_scope,
    const std::string& rule_name,
    const std::unordered_map<std::string, TypeInfo>& locals) {
    // Computed once and threaded through below so scope-checking and the
    // eventual diagnostics don't each re-walk the same small chain.
    const auto spelling = member_chain_spelling(*key.expression);

    // Scope first: a key naming an undeclared binding gets that specific
    // dsl-rule-order-by diagnostic rather than a vaguer "not orderable" one
    // once type inference gives up on it.
    if (!locals.contains(member_chain_root(spelling)) &&
        report_unbound_sort_key_root(key, spelling, filter_bindings, pair_scope, rule_name)) {
        return;
    }

    // Purity before typing: an impure key is invalid whatever its type, and
    // typing it first would surface its own diagnostics (e.g. a query's
    // "requires world access") ahead of the more fundamental rejection.
    const auto error_count_before = errors_.error_count();
    check_clause_purity_expr(*key.expression, "order by: sort keys must be pure");
    if (errors_.error_count() > error_count_before) {
        return;
    }

    const auto type = infer_expr_type(*key.expression, filter_bindings, locals, nullptr, pair_scope);
    if (type.kind == TypeKind::Int || type.kind == TypeKind::Float || type.kind == TypeKind::Bool) {
        return;
    }

    if (type.kind == TypeKind::Unknown) {
        // A genuinely unresolvable reference was already reported by
        // infer_expr_type; a chain that resolves partway then hits an
        // unsupported member (e.g. `.z` on a vec2) reports nothing on its own,
        // so name it here.
        if (errors_.error_count() == error_count_before && !spelling.empty()) {
            errors_.error(key.location,
                          "order by field '" + spelling + "' is not valid for the referenced trait");
        }
        return;
    }

    const std::string subject = spelling.empty() ? "expression" : "'" + spelling + "'";
    std::string message       = "sort key " + subject + " has type '" + type.name + "' which is not orderable";
    if ((type.kind == TypeKind::Vec2 || type.kind == TypeKind::Vec3) && !spelling.empty()) {
        message += "; use a scalar field or member (e.g., '" + spelling + ".y')";
    }
    errors_.error(key.location, message);
}

// Shared by both validateOrderByClause overloads for the unary-filter-domain
// case (a pairs: domain only exists on RuleNode, so that branch stays on the
// RuleNode overload). Assumes rule.order_by is already known non-empty.
void SemanticAnalyzer::validate_unary_order_by(const FilterClause& filter,
                                               const std::vector<SortKey>& order_by,
                                               const SourceLocation& location,
                                               const std::string& rule_name) {
    if (filter.entries.empty() && filter.trait_names.empty()) {
        errors_.error(location, "rule '" + rule_name + "': `order by:` requires an `each:` or `pairs:` clause");
        return;
    }

    auto filter_bindings = build_filter_bindings(filter);
    for (const auto& key : order_by) {
        validate_order_by_key(key, filter_bindings, nullptr, rule_name);
    }
}

void SemanticAnalyzer::validateOrderByClause(const RuleNode& rule) {
    if (rule.order_by.empty()) {
        return;
    }

    // After `reduce:`, keys rank aggregate rows: they see the aggregates and
    // the retained `per` binding only.
    if (rule.reduce.has_value()) {
        const auto scope  = build_reduced_handler_scope(rule);
        const auto locals = reducer_locals(rule);
        for (const auto& key : rule.order_by) {
            validate_order_by_key(key, {}, &scope, rule.name, locals);
        }
        return;
    }

    if (const auto pair_scope = rule_scope(rule); pair_scope.has_value()) {
        for (const auto& key : rule.order_by) {
            validate_order_by_key(key, {}, &*pair_scope, rule.name);
        }
        return;
    }

    validate_unary_order_by(rule.filter, rule.order_by, rule.location, rule.name);
}

void SemanticAnalyzer::validateOrderByClause(const ExternRuleNode& rule) {
    if (rule.order_by.empty()) {
        return;
    }

    validate_unary_order_by(rule.filter, rule.order_by, rule.location, rule.name);
}

// ── Limit clause (dsl-rule-limit) ───────────────────────────────────────────

namespace {

// Whether a member chain anywhere in `expr` is rooted at `name`, which is all
// a limit count's scope check needs: the count may name constants freely, but
// naming a domain binding is legal only for the one `per` partitions by. At
// most two candidate names (the rule's two pair bindings) are ever checked,
// so a short-circuiting predicate avoids collecting every identifier root
// into a set just to test membership of one.
bool expr_references_ident(const ExprNode& expr, const std::string& name) {
    if (const auto* ident = std::get_if<IdentExpr>(&expr.expr)) {
        return ident->name == name;
    }
    if (const auto* member = std::get_if<MemberExpr>(&expr.expr)) {
        return expr_references_ident(*member->object, name);
    }
    if (const auto* access = std::get_if<TraitAccessExpr>(&expr.expr)) {
        return expr_references_ident(*access->object, name);
    }
    if (const auto* binary = std::get_if<BinaryExpr>(&expr.expr)) {
        return expr_references_ident(*binary->left, name) || expr_references_ident(*binary->right, name);
    }
    if (const auto* unary = std::get_if<UnaryExpr>(&expr.expr)) {
        return expr_references_ident(*unary->operand, name);
    }
    if (const auto* call = std::get_if<CallExpr>(&expr.expr)) {
        return std::ranges::any_of(call->args,
                                    [&](const auto& arg) { return expr_references_ident(*arg, name); });
    }
    return false;
}

// The pair bindings `expr` reads, one bit per binding index.
unsigned pair_bindings_read(const ExprNode& expr, const PairScope& pair_scope) {
    unsigned read = 0;
    visit_expression(expr, [&](const ExprNode& node) {
        const auto* ident = std::get_if<IdentExpr>(&node.expr);
        const auto scope  = ident == nullptr ? pair_scope.end() : pair_scope.find(ident->name);
        if (scope != pair_scope.end()) {
            read |= 1U << scope->second.index;
        }
    });
    return read;
}

// Every name a unary global limit count must not read: its filter aliases and
// trait names (the pair-relations equivalent of a pair binding), plus each
// field on those traits — bare unqualified field access is ordinarily legal
// DSL (dsl-where-clause), so the scope check has to deny it here too, not
// just the alias-qualified spelling. A global limit's count is evaluated once
// before the loop that would bind any of these (emit_filtered_handler_body),
// so referencing them is never resolvable at the point codegen emits it.
std::unordered_set<std::string> unary_domain_scope_names(
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings) {
    std::unordered_set<std::string> names;
    for (const auto& [name, trait] : filter_bindings) {
        names.insert(name);
        if (trait == nullptr) {
            continue;
        }
        for (const auto& field : trait->fields) {
            names.insert(field.name);
        }
    }
    return names;
}

}  // namespace

std::optional<int> SemanticAnalyzer::limit_constant_count(const ExprNode& count) const {
    std::unordered_set<std::string> evaluating;
    const auto value = evaluate_numeric_constant(count, const_initializers_, evaluating, true);
    if (!value.has_value() || value->kind != TypeKind::Int) {
        return std::nullopt;
    }
    return static_cast<int>(value->value);
}
// The scope a limit count may read from: just the part's `per` binding, and
// nothing at all for a global limit — a global limit's count may reference
// only constants, and a per-binding count must not reach for the binding it
// does not partition by, whose value varies across the very tuples the count
// is meant to bound. Reports and yields nullopt when either rule is violated.
std::optional<PairScope> SemanticAnalyzer::resolve_limit_count_scope(const RuleNode& rule,
                                                                     const ExprNode& count,
                                                                     const LimitPart* part) {
    PairScope per_scope;
    if (!rule.limit.has_value()) {
        return std::nullopt;
    }
    if (!rule.pairs.has_value()) {
        if (rule.rows.has_value() && expr_references_ident(count, rule.rows->alias)) {
            errors_.error(count.location, "limit: endpoint capacity counts may reference only constants");
            return std::nullopt;
        }
        // `per` requires `pairs:` (rejected earlier in validateLimitClause), so
        // this is always the global form here: its count may reference only
        // constants, exactly like the pair case below, just against the
        // unary domain's own names instead of a pair binding's.
        for (const auto& name : unary_domain_scope_names(build_filter_bindings(rule.filter))) {
            if (expr_references_ident(count, name)) {
                errors_.error(rule.limit->location, "limit: count expression cannot reference filter binding '" +
                                                         name +
                                                         "'; a global `limit:` count may reference only constants");
                return std::nullopt;
            }
        }
        return per_scope;
    }
    const auto& limit = *rule.limit;
    auto full_scope   = build_pair_scope(*rule.pairs);
    if (part != nullptr && !part->from_endpoint.has_value()) {
        const auto binding = full_scope.find(part->binding);
        if (binding == full_scope.end()) {
            errors_.error(part->location,
                          "'" + part->binding + "' is not a declared pair binding in rule '" + rule.name + "'");
            return std::nullopt;
        }
        per_scope.emplace(part->binding, binding->second);
    }

    // Scanned in the bindings' source order so a count naming both bindings
    // always reports the same one.
    const std::string* offender = nullptr;
    for (const auto& binding : rule.pairs.value().bindings) {
        if (!per_scope.contains(binding.name) && expr_references_ident(count, binding.name)) {
            offender = &binding.name;
            break;
        }
    }
    if (offender == nullptr) {
        return per_scope;
    }
    std::string allowed = "a global `limit:` count may reference only constants";
    if (part != nullptr && !part->from_endpoint.has_value()) {
        allowed = "a `per " + part->binding + "` count may only read '" + part->binding + "'";
    }
    errors_.error(limit.location,
                  "limit: count expression cannot reference pair binding '" + *offender + "'; " + allowed);
    return std::nullopt;
}

static bool rule_has_domain(const RuleNode& rule) {
    return !rule.filter.entries.empty() || !rule.filter.trait_names.empty() || rule.pairs.has_value() ||
           rule.rows.has_value();
}

void SemanticAnalyzer::validateLimitClause(RuleNode& rule) {
    if (!rule.limit.has_value()) {
        return;
    }
    auto& limit          = *rule.limit;
    const bool has_pairs = rule.pairs.has_value();
    if (!rule_has_domain(rule)) {
        errors_.error(limit.location, "rule '" + rule.name + "': `limit:` requires an `each:` or `pairs:` clause");
        return;
    }
    if (!limit.parts.empty() && rule.reduce.has_value()) {
        errors_.error(limit.parts.front().location,
                      "rule '" + rule.name +
                          "': `limit: ... per` cannot be combined with `reduce:`; each group is already one row");
        return;
    }
    if (!limit.parts.empty() && !has_pairs && !rule.rows.has_value()) {
        errors_.error(limit.parts.front().location,
                      "rule '" + rule.name +
                          "': `per` requires a `pairs:` clause; a unary domain has no binding to partition by");
        return;
    }
    resolve_limit_keys(rule, limit);
    if (limit.parts.size() == 2 && limit.parts[0].resolved_key.has_value() &&
        limit.parts[0].resolved_key == limit.parts[1].resolved_key) {
        errors_.error(limit.parts[1].location,
                      "rule '" + rule.name + "': the two parts of `limit:` must name different bindings");
    }
    if (limit.count != nullptr) {
        (void)validate_limit_count(rule, *limit.count, nullptr);
    }
    for (auto& part : limit.parts) {
        const bool valid_count = validate_limit_count(rule, *part.count, &part);
        part.constant_count = valid_count && part.resolved_key.has_value() ? limit_constant_count(*part.count) : std::nullopt;
        part.provably_one = part.constant_count == 1;
    }
}

// Whether `count` is a valid count for the global limit or for `part`.
bool SemanticAnalyzer::validate_limit_count(const RuleNode& rule, const ExprNode& count, const LimitPart* part) {
    if (part != nullptr && part->from_endpoint.has_value() &&
        !validate_const_expression(count, "limit: endpoint capacity counts may reference only constants", true)) {
        return false;
    }
    const auto per_scope = resolve_limit_count_scope(rule, count, part);
    if (!per_scope.has_value()) {
        return false;
    }

    // Purity before typing, for the same reason where:/order by: check it
    // first: an impure count is invalid whatever its type, and typing it
    // would surface its own diagnostics ahead of the more fundamental one.
    const auto error_count_before = errors_.error_count();
    check_clause_purity_expr(count, "limit: count expressions must be pure");
    if (errors_.error_count() > error_count_before) {
        return false;
    }

    const PairScope* scope_ptr = per_scope->empty() ? nullptr : &*per_scope;
    const auto type            = infer_expr_type(count, {}, {}, nullptr, scope_ptr);
    if (type.kind != TypeKind::Int && type.kind != TypeKind::Unknown) {
        errors_.error(count.location, "limit: count expression must be of type 'int', got '" + type.name + "'");
        return false;
    }
    return true;
}

// ── Reduce clause ───────────────────────────────────────────────────────────

static std::unordered_set<std::string> reducer_names(const RuleNode& rule) {
    std::unordered_set<std::string> names;
    if (rule.reduce.has_value()) {
        for (const auto& reducer : rule.reduce->reducers) {
            names.insert(reducer.name);
        }
    }
    return names;
}

void SemanticAnalyzer::validateReduceClause(RuleNode& rule) {
    if (!rule.reduce.has_value()) {
        return;
    }
    auto& reduce         = *rule.reduce;
    const bool has_pairs = rule.pairs.has_value();
    if (!rule_has_domain(rule)) {
        errors_.error(reduce.location, "rule '" + rule.name + "': `reduce:` requires an `each:` or `pairs:` clause");
        return;
    }
    if (rule.cells.has_value() && reduce.per_binding.has_value()) {
        if (!valid_cell_group(rule)) {
            return;
        }
    } else if (reduce.per_binding.has_value() && !has_pairs) {
        errors_.error(reduce.per_location,
                      "rule '" + rule.name +
                          "': `per` requires a `pairs:` clause; a unary domain has no binding to group by");
        return;
    }

    const auto row_scope = has_pairs ? build_pair_scope(*rule.pairs) : PairScope{};
    if (reduce.per_binding.has_value() && !rule.cells.has_value() && !row_scope.contains(*reduce.per_binding)) {
        errors_.error(reduce.per_location,
                      "'" + *reduce.per_binding + "' is not a declared pair binding in rule '" + rule.name + "'");
        return;
    }

    for (const auto& handler : rule.handlers) {
        if (handler.has_lifecycle_trigger()) {
            errors_.error(handler.trigger_location, "lifecycle triggers are not allowed in reduced rules");
        }
    }

    reject_eliminated_bindings(rule, reduce);

    std::unordered_set<std::string> taken;
    for (const auto& entry : row_scope) {
        taken.insert(entry.first);
    }
    for (const auto& handler : rule.handlers) {
        taken.insert(handler.alias.value_or(handler.event_name));
    }
    const auto filter_bindings        = build_filter_bindings(rule.filter);
    const PairScope* row_scope_ptr    = has_pairs ? &row_scope : nullptr;
    std::unordered_set<std::string> declared;
    for (auto& reducer : reduce.reducers) {
        if (!declared.insert(reducer.name).second) {
            errors_.error(reducer.location, "duplicate reducer name '" + reducer.name + "'");
        } else if (taken.contains(reducer.name)) {
            errors_.error(reducer.location,
                          "reducer '" + reducer.name + "' conflicts with a binding of rule '" + rule.name + "'");
        }
        validate_reducer(reducer, rule, filter_bindings, row_scope_ptr);
    }
    reject_unused_reducers(rule);
    check_default_free_reads(rule);
    split_group_predicates(rule);
}

// `where:` predicates that read only the `per` binding filter groups instead of rows.
void SemanticAnalyzer::split_group_predicates(RuleNode& rule) {
    auto& reduce = *rule.reduce;
    reduce.group_predicates.clear();
    if (!reduce.per_binding.has_value() || !rule.where_clause.has_value() || !rule.pairs.has_value()) {
        return;
    }
    const auto row_scope = build_pair_scope(*rule.pairs);
    const auto per       = row_scope.find(*reduce.per_binding);
    if (per == row_scope.end()) {
        return;
    }
    const auto& predicates = rule.where_clause->predicates;
    for (std::size_t index = 0; index < predicates.size(); ++index) {
        if (pair_bindings_read(*predicates[index], row_scope) == 1U << per->second.index) {
            reduce.group_predicates.push_back(index);
        }
    }
}

// The keep clause's field values and condition.
static std::vector<const ExprNode*> keep_clause_roots(const RuleNode& rule) {
    std::vector<const ExprNode*> roots;
    if (!rule.keep.has_value()) {
        return roots;
    }
    for (const auto& field : rule.keep->fields) {
        roots.push_back(field.value.get());
    }
    if (rule.keep->condition != nullptr) {
        roots.push_back(rule.keep->condition.get());
    }
    return roots;
}

// Clause expressions evaluated per aggregate row: sort keys and the keep clause.
static std::vector<const ExprNode*> post_reduce_clause_roots(const RuleNode& rule) {
    auto roots = keep_clause_roots(rule);
    for (const auto& key : rule.order_by) {
        roots.push_back(key.expression.get());
    }
    return roots;
}

std::unordered_set<std::string> SemanticAnalyzer::names_outside_binding(const RuleNode& rule,
                                                                        const std::optional<std::string>& retained) {
    std::unordered_set<std::string> names = unary_domain_scope_names(build_filter_bindings(rule.filter));
    if (rule.cells.has_value() && retained.has_value()) {
        names.erase(*retained);
    }
    if (!rule.pairs.has_value()) {
        return names;
    }
    for (const auto& binding : rule.pairs->bindings) {
        if (binding.name == retained) {
            continue;
        }
        names.insert(binding.name);
        for (const auto& entry : binding.traits) {
            if (entry.alias.has_value()) {
                names.insert(*entry.alias);
            }
        }
    }
    return names;
}

// Names the domain bound before `reduce:` but no handler or sort key may use
// after it: every unary alias and field, and each pair binding but `per`.
void SemanticAnalyzer::reject_eliminated_bindings(const RuleNode& rule, const ReduceClause& reduce) {
    const auto eliminated = names_outside_binding(rule, reduce.per_binding);
    const auto report = [&](const std::string& name, const SourceLocation& location) {
        errors_.error(location,
                      "'" + name + "' is not available after `reduce:` in rule '" + rule.name +
                          "'; use an aggregate" +
                          (reduce.per_binding.has_value() ? " or '" + *reduce.per_binding + "'" : ""));
    };
    const auto check_read = [&](const ExprNode& expr, const LocalNames& locals) {
        const auto* ident = std::get_if<IdentExpr>(&expr.expr);
        if (ident != nullptr && !ident->resolved_entity_id.has_value() && eliminated.contains(ident->name) &&
            !locals.contains(ident->name)) {
            report(ident->name, expr.location);
        }
        return false;
    };
    const auto check_assign = [&](const VarAssign& node, const LocalNames& locals) {
        const auto target = assign_trait_target(node);
        const bool named  = target.has_value() && target->first->resolved_entity_id.has_value();
        if (!named && eliminated.contains(node.name) && !locals.contains(node.name)) {
            report(node.name, node.location);
        }
    };
    InferredHandlerContract scratch;
    const auto aggregates = reducer_names(rule);
    for (const auto* root : post_reduce_clause_roots(rule)) {
        walk_expression_reads(*root, aggregates, scratch, check_read);
    }
    for (const auto& handler : rule.handlers) {
        walk_handler_body(handler.body, aggregates, scratch, check_read, check_assign, [](const SymbolId&, const EntityTarget&) {});
    }
}

// Every reducer is read by a handler, a sort key or the keep clause.
void SemanticAnalyzer::reject_unused_reducers(const RuleNode& rule) {
    if (!rule.reduce.has_value()) {
        return;
    }
    std::unordered_set<std::string> read;
    const auto note = [&](const ExprNode& expr, const LocalNames& locals) {
        const auto* ident = std::get_if<IdentExpr>(&expr.expr);
        if (ident != nullptr && !locals.contains(ident->name)) {
            read.insert(ident->name);
        }
        return false;
    };
    InferredHandlerContract scratch;
    for (const auto* root : post_reduce_clause_roots(rule)) {
        walk_expression_reads(*root, {}, scratch, note);
    }
    for (const auto& handler : rule.handlers) {
        walk_handler_body(
            handler.body, {}, scratch, note, [](const VarAssign&, const LocalNames&) {}, [](const SymbolId&, const EntityTarget&) {});
    }
    const auto* keep = rule.keep.has_value() ? &*rule.keep : nullptr;
    if (keep != nullptr) {
        for (const auto& argument : keep->arguments) {
            read.insert(argument.spelling);
        }
    }
    const auto& reducers = rule.reduce->reducers;
    const bool keep_only =
        keep != nullptr && std::ranges::none_of(reducers, [&](const ReducerDecl& r) { return read.contains(r.name); });
    for (const auto& reducer : reducers) {
        if (read.contains(reducer.name)) {
            continue;
        }
        errors_.error(reducer.location,
                      "reducer '" + reducer.name + "' is never read; " +
                          (keep_only ? "remove `reduce:` to keep '" + keep->target_name + "' while any row matches"
                                     : std::string("read it in a handler, a sort key or the keep clause, or remove it")));
    }
}

// A `min`/`max` without a default may be read only where every group has rows:
// the fields of a `reduce per` keep without a condition.
void SemanticAnalyzer::check_default_free_reads(const RuleNode& rule) {
    std::unordered_set<std::string> default_free;
    for (const auto& reducer : rule.reduce->reducers) {
        if (reducer_needs_default(reducer.kind) && reducer.default_value == nullptr) {
            default_free.insert(reducer.name);
        }
    }
    if (default_free.empty()) {
        return;
    }
    std::unordered_map<std::string, std::string> first_read;
    std::string reader;
    const auto note = [&](const ExprNode& expr, const LocalNames& locals) {
        const auto* ident = std::get_if<IdentExpr>(&expr.expr);
        if (ident != nullptr && default_free.contains(ident->name) && !locals.contains(ident->name)) {
            first_read.try_emplace(ident->name, reader + " reads it at line " + std::to_string(expr.location.line));
        }
        return false;
    };
    InferredHandlerContract scratch;
    for (const auto& handler : rule.handlers) {
        reader = "the handler on '" + handler.event_name + "'";
        walk_handler_body(
            handler.body, {}, scratch, note, [](const VarAssign&, const LocalNames&) {}, [](const SymbolId&, const EntityTarget&) {});
    }
    reader = "a sort key";
    for (const auto& key : rule.order_by) {
        walk_expression_reads(*key.expression, {}, scratch, note);
    }
    if (rule.keep.has_value()) {
        const auto& keep     = *rule.keep;
        const bool every_row = rule.reduce->per_binding.has_value() && keep.condition == nullptr;
        if (keep.condition != nullptr) {
            reader = "the keep condition";
            walk_expression_reads(*keep.condition, {}, scratch, note);
        }
        for (const auto& field : every_row ? std::span<const FieldAssignment>{} : std::span(keep.fields)) {
            reader = "the keep field '" + field.name + "'" + (keep.condition != nullptr ? " under `if`" : "");
            walk_expression_reads(*field.value, {}, scratch, note);
        }
    }
    for (const auto& reducer : rule.reduce->reducers) {
        const auto found = first_read.find(reducer.name);
        if (found == first_read.end()) {
            continue;
        }
        errors_.error(reducer.location,
                      std::string(reducer_kind_name(reducer.kind)) + "(...) '" + reducer.name +
                          "' needs `default = <value>`: " + found->second + ", where a group can have no rows");
    }
}

// `count()` counts rows; `count(binding)` names a pair binding and still counts rows.
void SemanticAnalyzer::validate_count_reducer(ReducerDecl& reducer, const RuleNode& rule, const PairScope* row_scope) {
    reducer.result_type = make_int_type();
    if (reducer.input == nullptr) {
        return;
    }
    const auto* ident = std::get_if<IdentExpr>(&reducer.input->expr);
    if (ident == nullptr || row_scope == nullptr || !row_scope->contains(ident->name)) {
        errors_.error(reducer.input->location,
                      "count(...) takes a pair binding of rule '" + rule.name + "'; use count() to count rows");
    }
}

void SemanticAnalyzer::validate_reducer(ReducerDecl& reducer,
                                        const RuleNode& rule,
                                        const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                        const PairScope* row_scope) {
    if (reducer.kind == ReducerKind::Best) {
        validate_best_reducer(reducer, rule, row_scope);
        return;
    }
    if (reducer.kind == ReducerKind::Count) {
        validate_count_reducer(reducer, rule, row_scope);
        return;
    }

    const std::string kind_name = reducer_kind_name(reducer.kind);
    const auto error_count_before = errors_.error_count();
    check_clause_purity_expr(*reducer.input, "reduce: reducer inputs must be pure");
    if (errors_.error_count() > error_count_before) {
        return;
    }
    const auto input = infer_expr_type(*reducer.input, filter_bindings, {}, nullptr, row_scope);
    if (input.kind == TypeKind::Unknown) {
        return;
    }

    if (reducer.kind == ReducerKind::Any) {
        if (input.kind != TypeKind::Bool) {
            errors_.error(reducer.input->location, "any(...) input must be of type 'bool', got '" + input.name + "'");
            return;
        }
        reducer.result_type = make_bool_type();
        return;
    }

    if (reducer.kind == ReducerKind::FirstHit) {
        if (!is_sweep_hit_type(input)) {
            errors_.error(reducer.input->location,
                          "first_hit(...) input must be of type '" + std::string(kSweepHitCanonical) + "', got '" +
                              type_display_name(input) + "'");
            return;
        }
        reducer.result_type = input;
        return;
    }

    if (reducer.kind == ReducerKind::Sum) {
        if (input.kind != TypeKind::Int && input.kind != TypeKind::Float && input.kind != TypeKind::Duration &&
            input.kind != TypeKind::Vec2 && input.kind != TypeKind::Vec3 && input.kind != TypeKind::Color) {
            errors_.error(reducer.input->location,
                          "sum(...) input must be of type 'int', 'float', 'duration', 'vec2', 'vec3' or 'color', got '" +
                              input.name + "'");
            return;
        }
        reducer.result_type = input;
        return;
    }

    const auto [third, third_name] = reducer.kind == ReducerKind::Product ? std::pair{TypeKind::Color, "color"}
                                                                           : std::pair{TypeKind::Duration, "duration"};
    if (input.kind != TypeKind::Int && input.kind != TypeKind::Float && input.kind != third) {
        errors_.error(reducer.input->location,
                      kind_name + "(...) input must be of type 'int', 'float' or '" + third_name + "', got '" +
                          input.name + "'");
        return;
    }
    reducer.result_type = make_type_info(input.kind, input.name);

    if (reducer.default_value == nullptr) {
        return;  // check_default_free_reads decides whether an empty group can be read
    }
    const auto default_errors = errors_.error_count();
    check_clause_purity_expr(*reducer.default_value, "reduce: reducer defaults must be pure");
    if (errors_.error_count() > default_errors) {
        return;
    }
    const auto fallback = infer_expr_type(*reducer.default_value, {}, {}, nullptr, nullptr);
    if (fallback.kind != TypeKind::Unknown && fallback.kind != input.kind) {
        errors_.error(reducer.default_value->location,
                      kind_name + "(...) default must be of type '" + input.name + "', got '" + fallback.name + "'");
    }
}

// Tables a handler writes, projects, or adds/sets/removes.
static std::unordered_set<TableRef> changed_tables(const HandlerContract& contract) {
    std::unordered_set<TableRef> changed = contract.writes;
    changed.insert(contract.projects.begin(), contract.projects.end());
    for (const auto& command : contract.commands) {
        if (command.target.has_value() && command.kind != HandlerCommandKind::Spawn &&
            command.kind != HandlerCommandKind::Destroy) {
            changed.insert(*command.target);
        }
    }
    return changed;
}

static std::string kept_trait_message(const SymbolId& trait, const std::string& keeper, const std::string& writer) {
    return "'" + trait.local_name + "' is kept by rule '" + keeper + "'; " + writer + " can't change it";
}

// `best(binding, by = key)`: the binding's entity in the row with the highest key.
void SemanticAnalyzer::validate_best_reducer(ReducerDecl& reducer, const RuleNode& rule, const PairScope* row_scope) {
    const auto per      = rule.reduce.has_value() ? rule.reduce->per_binding : std::nullopt;
    reducer.result_type = make_entity_id_type();
    const auto* ident   = std::get_if<IdentExpr>(&reducer.input->expr);
    if (ident == nullptr || row_scope == nullptr || !row_scope->contains(ident->name) || ident->name == per) {
        errors_.error(reducer.input->location,
                      per.has_value() ? "best(...) takes a pair binding other than the `per` binding '" + *per + "'"
                                      : "best(...) takes a pair binding of rule '" + rule.name + "'");
        return;
    }
    if (reducer.key == nullptr) {
        errors_.error(reducer.location, "best(...) needs `by = <key>`");
        return;
    }
    const auto error_count_before = errors_.error_count();
    check_clause_purity_expr(*reducer.key, "reduce: reducer keys must be pure");
    if (errors_.error_count() > error_count_before) {
        return;
    }
    const auto key = infer_expr_type(*reducer.key, {}, {}, nullptr, row_scope);
    if (key.kind == TypeKind::Unknown) {
        return;
    }
    if (key.kind != TypeKind::Int && key.kind != TypeKind::Float && key.kind != TypeKind::Duration) {
        errors_.error(reducer.key->location,
                      "best(...) key must be of type 'int', 'float' or 'duration', got '" + key.name + "'");
        return;
    }
    reducer.key_type = key;
}

// ── Keep clause ─────────────────────────────────────────────────────────────

void SemanticAnalyzer::validate_keep_clause(const RuleNode& rule) {
    if (!rule.keep.has_value()) {
        return;
    }
    const auto& keep = *rule.keep;
    if (!keep.arguments.empty()) {
        validate_relation_keep(rule);
        return;
    }
    if (try_resolve_ref_of_kind(keep.target_name, {SymbolKind::Relation}).has_value()) {
        errors_.error(keep.location,
                      "`keep " + keep.target_name + "` keeps a relation; write `keep " + keep.target_name + "(a, b)`");
        return;
    }
    reject_keep_rule_clauses(rule);
    if (!validate_keep_recipient(rule)) {
        return;
    }

    const auto* trait = find_resolved_trait(keep.resolved_target, keep.target_name);
    if (!keep.resolved_target.has_value() || trait == nullptr) {
        errors_.error(keep.location, "unknown trait '" + keep.target_name + "' in `keep`");
        return;
    }
    if (trait->state.has_value()) {
        errors_.error(keep.location, "state variant '" + keep.target_name + "' cannot be kept");
        return;
    }
    if (keep.resolved_target->module != current_module_id_) {
        errors_.error(keep.location,
                      "rule '" + rule.name + "' can't keep '" + keep.target_name +
                          "': a kept trait must be declared in the rule's own module");
    }
    if (std::ranges::any_of(trait->fields, &ResolvedField::is_persist)) {
        errors_.error(keep.location, "trait '" + keep.target_name + "' has persistent fields and cannot be kept");
    }
    validate_keep_values(rule, *trait);
}

// A keep rule is a definition: no handler, and no clause that only a handler could use.
void SemanticAnalyzer::reject_keep_rule_clauses(const RuleNode& rule) {
    if (!rule.keep.has_value()) {
        return;
    }
    const auto& trait  = rule.keep->target_name;
    const auto message = "keep rule '" + rule.name + "' can't have a handler; `keep " + trait +
                         "` is a definition. Move the body to another rule and react with `on added " + trait +
                         "` / `on removed " + trait + "` or a filter on '" + trait + "'";
    for (const auto& handler : rule.handlers) {
        errors_.error(handler.trigger_location, message);
    }
    const auto no_effect = [&](const char* clause, const SourceLocation& location) {
        errors_.error(location,
                      std::string("`") + clause + "` has no effect on `keep " + trait +
                          "`; narrow rows with `where:` or store `best(...)` in a kept field");
    };
    if (!rule.order_by.empty()) {
        no_effect("order by:", rule.order_by.front().location);
    }
    if (rule.limit.has_value()) {
        no_effect("limit:", rule.limit->location);
    }
}

bool SemanticAnalyzer::validate_keep_recipient(const RuleNode& rule) {
    const auto& keep  = *rule.keep;
    const auto prefix = "rule '" + rule.name + "': ";
    if (!rule_has_domain(rule)) {
        errors_.error(keep.location, prefix + "`keep` needs an `each:` or `pairs:` domain");
        return false;
    }
    if (rule.reduce.has_value() && !rule.reduce->per_binding.has_value()) {
        errors_.error(keep.location,
                      prefix + "`keep` can't follow a global `reduce:`; use `reduce per <binding>:` on a `pairs:` rule");
        return false;
    }
    const bool reduced = rule.reduce.has_value();
    if (keep.condition != nullptr && !reduced) {
        errors_.error(keep.condition->location,
                      prefix + "`if` works only on a `reduce per` keep; use `where:` to choose which entities carry '" +
                          keep.target_name + "'");
    }
    if (!rule.pairs.has_value()) {
        if (keep.binding.has_value()) {
            errors_.error(keep.binding_location,
                          prefix + "a unary `keep " + keep.target_name +
                              "` puts the trait on each matched entity; remove `on " + *keep.binding + "`");
        }
        return true;
    }
    if (!keep.binding.has_value()) {
        errors_.error(keep.location,
                      prefix + "`keep " + keep.target_name +
                          "` on a `pairs:` rule needs a recipient; name a pair binding with `on`");
        return false;
    }
    if (reduced && keep.binding != rule.reduce->per_binding) {
        errors_.error(keep.location,
                      prefix + "`keep " + keep.target_name + " on " + *keep.binding +
                          "` must name the `per` binding '" + *rule.reduce->per_binding + "'");
        return true;
    }
    if (build_single_binding_scope(rule, *keep.binding).empty()) {
        errors_.error(keep.binding_location,
                      "'" + *keep.binding + "' is not a pair binding of rule '" + rule.name + "'");
        return false;
    }
    return true;
}

// Fields (and a reduced keep's condition) read only what the form's recipient sees.
void SemanticAnalyzer::validate_keep_values(const RuleNode& rule, const ResolvedTrait& trait) {
    link_rule_       = &rule;
    const auto& keep = *rule.keep;
    std::unordered_set<std::string> assigned;
    for (const auto& field : keep.fields) {
        if (!assigned.insert(field.name).second) {
            errors_.error(field.location, "duplicate field '" + field.name + "' in `keep " + keep.target_name + "`");
        }
        check_clause_purity_expr(*field.value, "keep: field values must be pure");
    }
    const auto desc = "`keep " + keep.target_name + "`";
    if (!rule.pairs.has_value()) {
        const std::unordered_map<std::string, TypeInfo> self_context{{"__self_context", make_entity_id_type()}};
        validate_trait_field_supply(
            trait.fields, keep.fields, desc, keep.location, build_filter_bindings(rule.filter), self_context, nullptr, nullptr);
        return;
    }
    const auto scope = build_single_binding_scope(rule, *keep.binding);
    if (!rule.reduce.has_value()) {
        const auto other  = names_outside_binding(rule, keep.binding);
        const auto before = errors_.error_count();
        const auto check  = [&](const ExprNode& expr, const LocalNames&) {
            const auto* ident = std::get_if<IdentExpr>(&expr.expr);
            if (ident != nullptr && !ident->resolved_entity_id.has_value() && other.contains(ident->name)) {
                errors_.error(expr.location,
                              "'" + ident->name + "' is not available in `keep " + keep.target_name + " on " +
                                  *keep.binding + "`; only '" + *keep.binding + "' is. To keep a value from it, add `reduce per " +
                                  *keep.binding + ":` and store `best(" + ident->name + ", by = ...)`");
            }
            return false;
        };
        InferredHandlerContract scratch;
        for (const auto& field : keep.fields) {
            walk_expression_reads(*field.value, {}, scratch, check);
        }
        if (errors_.error_count() > before) {
            return;
        }
        validate_trait_field_supply(trait.fields, keep.fields, desc, keep.location, {}, {}, nullptr, &scope);
        return;
    }
    const auto locals = reducer_locals(rule);
    validate_trait_field_supply(trait.fields, keep.fields, desc, keep.location, {}, locals, nullptr, &scope);
    if (keep.condition == nullptr) {
        return;
    }
    const auto before = errors_.error_count();
    check_clause_purity_expr(*keep.condition, "keep: conditions must be pure");
    if (errors_.error_count() > before) {
        return;
    }
    const auto type = infer_expr_type(*keep.condition, {}, locals, nullptr, &scope);
    if (type.kind != TypeKind::Bool && type.kind != TypeKind::Unknown) {
        errors_.error(keep.condition->location, "keep: condition must be of type 'bool', got '" + type.name + "'");
    }
}

// A handler-less keep rule runs in its group's phase: give it that handler,
// so scheduling, contracts and codegen see an ordinary phase member.
void SemanticAnalyzer::synthesize_keep_handlers(ProgramNode& program) {
    for (auto& decl : program.declarations) {
        auto* rule = std::get_if<RuleNode>(&decl);
        if (rule == nullptr || !rule->keep.has_value() || !rule->handlers.empty()) {
            continue;
        }
        if (!rule->group_ref.has_value()) {
            errors_.error(rule->keep->location,
                          "keep rule '" + rule->name + "' has no handler to run in; add a `group:`");
            continue;
        }
        const auto group        = try_resolve_ref_of_kind(*rule->group_ref, {SymbolKind::Group});
        const auto* declaration = group.has_value() ? find_group_declaration(*group) : nullptr;
        if (declaration == nullptr) {
            continue;  // resolve_rule_ordering reports the bad group
        }
        EventHandlerNode handler;
        handler.event_name       = declaration->phase.local_name;
        handler.trigger_location = rule->keep->location;
        handler.resolved_trigger =
            ResolvedHandlerTrigger{.kind = HandlerTriggerKind::Phase, .symbol = declaration->phase};
        handler.location = rule->keep->location;
        rule->handlers.push_back(std::move(handler));
        // An unreduced pair keep is a `reduce per` keep with no reducers.
        if (rule->pairs.has_value() && !rule->reduce.has_value() && rule->keep->binding.has_value()) {
            rule->reduce.emplace(ReduceClause{.per_binding  = rule->keep->binding,
                                              .per_location = rule->keep->binding_location,
                                              .location     = rule->keep->location});
            split_group_predicates(*rule);
        }
    }
}

// One keeper per trait; every other handler, entity and template must leave
// a kept trait alone, whichever module keeps it.
void SemanticAnalyzer::validate_kept_traits(ProgramNode& program) {
    const auto clauses = collect_keep_clauses(program);
    check_kept_trait_handlers(clauses);
    check_keep_dependency_loops(program, clauses);
    reject_one_on_kept_relations(program, clauses);
    for (const auto& decl : program.declarations) {
        if (const auto* entity = std::get_if<EntityNode>(&decl)) {
            check_kept_trait_archetype(clauses, entity->traits, entity->children, "entity '" + entity->name + "'");
        } else if (const auto* tmpl = std::get_if<TemplateNode>(&decl)) {
            check_kept_trait_archetype(clauses, tmpl->traits, tmpl->children, "template '" + tmpl->name + "'");
        }
    }
}

SemanticAnalyzer::KeepClauses SemanticAnalyzer::collect_keep_clauses(const ProgramNode& program) {
    KeepClauses clauses;
    for (const auto& decl : program.declarations) {
        const auto* rule = std::get_if<RuleNode>(&decl);
        if (rule == nullptr || !rule->keep.has_value() || !rule->keep->resolved_target.has_value() ||
            !rule->resolved_rule_id.has_value()) {
            continue;
        }
        const auto& table = *rule->keep->resolved_target;
        if (const auto* trait = find_resolved_trait(table); trait != nullptr && trait->is_single) {
            errors_.error(rule->keep->location, "single trait '" + rule->keep->target_name + "' can't be kept");
            continue;
        }
        if (const auto* trait = find_resolved_trait(table); trait != nullptr && trait->is_dimensioned()) {
            errors_.error(rule->keep->location,
                          "a dimensioned trait can't be kept: '" + rule->keep->target_name + "' has cells");
            continue;
        }
        clauses.rule_tables.emplace_back(*rule->resolved_rule_id, table);
        const auto [existing, fresh] = clauses.keepers.emplace(table, rule->name);
        if (!fresh) {
            errors_.error(rule->keep->location,
                          "'" + table.local_name + "' is kept by both '" + existing->second + "' and '" + rule->name +
                              "'");
            continue;
        }
        if (table.module != current_module_id_) {
            if (table.kind == SymbolKind::Relation) {
                result_.imported_keepers.emplace(make_canonical_id(table), *rule->resolved_rule_id);
            }
            continue;
        }
        if (auto local = result_.traits.find(table.local_name); local != result_.traits.end()) {
            local->second.kept_by = rule->name;
        }
        if (auto local = result_.relations.find(table.local_name); local != result_.relations.end()) {
            local->second.kept_by = rule->name;
        }
    }
    return clauses;
}

std::unordered_set<TableRef> tables_read_by(const HandlerContract& contract) {
    std::unordered_set<TableRef> read(contract.reads.begin(), contract.reads.end());
    read.insert(contract.selection.begin(), contract.selection.end());
    read.insert(contract.exclusion.begin(), contract.exclusion.end());
    for (const auto& binding : contract.pair_bindings) {
        read.insert(binding.required_traits.begin(), binding.required_traits.end());
        read.insert(binding.excluded_traits.begin(), binding.excluded_traits.end());
        if (binding.relation.has_value()) {
            read.insert(*binding.relation);
        }
    }
    return read;
}

std::uint32_t deepest_keep_round(const ExecutionGraph& graph, const SymbolId& phase) {
    std::uint32_t deepest = 0;
    for (const auto& round : graph.keep_rounds) {
        if (round.phase == phase) {
            deepest = std::max(deepest, round.depth);
        }
    }
    return deepest;
}

std::unordered_set<HandlerIdentity, HandlerIdentityHash> keep_round_handlers(const ExecutionGraph& graph) {
    std::unordered_set<HandlerIdentity, HandlerIdentityHash> handlers;
    for (const auto& round : graph.keep_rounds) {
        handlers.insert(round.handlers.begin(), round.handlers.end());
    }
    return handlers;
}

namespace {
struct LocalKeeper {
    const RuleNode* rule    = nullptr;
    const KeepClause* keep  = nullptr;
    SymbolId rule_id;
    TableRef table;
};
}  // namespace

// This module's keep rules with a resolved kept table, in declaration order.
static std::vector<LocalKeeper> local_keep_rules(const ProgramNode& program,
                                                 const std::vector<std::pair<SymbolId, TableRef>>& rule_tables) {
    std::vector<LocalKeeper> keepers;
    for (const auto& decl : program.declarations) {
        const auto* rule = std::get_if<RuleNode>(&decl);
        if (rule == nullptr || !rule->resolved_rule_id.has_value() || !rule->keep.has_value() ||
            !rule->keep->resolved_target.has_value() ||
            !std::ranges::contains(rule_tables, *rule->resolved_rule_id, &std::pair<SymbolId, TableRef>::first)) {
            continue;
        }
        keepers.push_back({.rule     = rule,
                           .keep     = &*rule->keep,
                           .rule_id  = *rule->resolved_rule_id,
                           .table    = *rule->keep->resolved_target});
    }
    return keepers;
}

// What a keep loop's rules keep: "traits", "relations", or both.
static const char* kept_tables_noun(const std::vector<LocalKeeper>& keepers,
                                    const std::vector<StrongComponents::NodeIndex>& members) {
    const auto relations = std::ranges::count_if(members, [&](StrongComponents::NodeIndex member) {
        return keepers[member].table.kind == SymbolKind::Relation;
    });
    if (relations == 0) {
        return "traits";
    }
    return std::cmp_equal(relations, members.size()) ? "relations" : "traits and relations";
}

// A keep rule depends on the keeper of every table it reads. Imports are acyclic,
// so a loop can only pass through this module's keep rules.
void SemanticAnalyzer::check_keep_dependency_loops(const ProgramNode& program, const KeepClauses& clauses) {
    using NodeIndex    = StrongComponents::NodeIndex;
    const auto keepers = local_keep_rules(program, clauses.rule_tables);
    std::unordered_map<SymbolId, NodeIndex> by_rule;
    std::unordered_map<TableRef, NodeIndex> by_table;
    for (NodeIndex index = 0; index < keepers.size(); ++index) {
        by_rule.emplace(keepers[index].rule_id, index);
        by_table.emplace(keepers[index].table, index);
    }
    std::vector<std::vector<NodeIndex>> edges(keepers.size());
    std::vector<std::string> self_read(keepers.size());
    for (const auto& node : result_.execution_graph.handlers) {
        const auto from = by_rule.find(node.identity.rule);
        if (from == by_rule.end()) {
            continue;
        }
        for (const auto& table : tables_read_by(node.contract)) {
            const auto to = by_table.find(table);
            if (to == by_table.end()) {
                continue;
            }
            edges[from->second].push_back(to->second);
            if (to->second == from->second) {
                self_read[from->second] = table.local_name;
            }
        }
    }
    const auto component = StrongComponents(edges).components();
    std::vector<bool> reported(keepers.size(), false);
    for (NodeIndex index = 0; index < keepers.size(); ++index) {
        const auto& rule = *keepers[index].rule;
        const auto& keep = *keepers[index].keep;
        if (!self_read[index].empty()) {
            const auto* kind = symbol_kind_name(keepers[index].table.kind);
            errors_.error(keep.location,
                          "keep rule '" + rule.name + "' reads its own kept " + kind + " '" + self_read[index] +
                              "'; a kept " + kind + " can't depend on itself");
            continue;
        }
        if (reported[component[index]]) {
            continue;
        }
        const auto in_loop = [&](NodeIndex other) {
            return component[other] == component[index] && self_read[other].empty();
        };
        const auto members = std::views::iota(NodeIndex{0}, static_cast<NodeIndex>(keepers.size())) |
                             std::views::filter(in_loop) | std::ranges::to<std::vector>();
        if (members.size() < 2) {
            continue;
        }
        reported[component[index]] = true;
        const auto* tables = kept_tables_noun(keepers, members);
        std::string names;
        for (const auto member : members) {
            names += names.empty() ? "'" : ", '";
            names += keepers[member].rule->name;
            names += "' (line " + std::to_string(keepers[member].keep->location.line) + ")";
        }
        errors_.error(keep.location,
                      std::string("keep rules form a loop through their kept ") + tables + ": " + names +
                          "; a kept fact can't depend on itself");
    }
}

std::optional<std::string> SemanticAnalyzer::keeper_of(const KeepClauses& clauses, const TableRef& table) const {
    if (const auto found = clauses.keepers.find(table); found != clauses.keepers.end()) {
        return found->second;
    }
    if (const auto* relation = find_resolved_relation(table)) {
        return relation->kept_by;
    }
    const auto* declaration = find_resolved_trait(table);
    return declaration == nullptr ? std::nullopt : declaration->kept_by;
}

void SemanticAnalyzer::check_kept_trait_handlers(const KeepClauses& clauses) {
    for (const auto& node : result_.execution_graph.handlers) {
        const auto& rule = node.identity.rule;
        for (const auto& table : changed_tables(node.contract)) {
            const auto keeper = keeper_of(clauses, table);
            // A keep rule's own commands are its keep; a second keeper is reported by collect_keep_clauses.
            if (keeper.has_value() && !std::ranges::contains(clauses.rule_tables, std::pair{rule, table})) {
                errors_.error(node.location, kept_trait_message(table, *keeper, "rule '" + rule.local_name + "'"));
            }
        }
    }
}

void SemanticAnalyzer::check_kept_trait_archetype(const KeepClauses& clauses,
                                                  const std::vector<ArchetypeTraitEntry>& traits,
                                                  const std::vector<ChildArchetypeNode>& children,
                                                  const std::string& owner) {
    for (const auto& entry : traits) {
        const auto keeper =
            entry.resolved_trait_id.has_value() ? keeper_of(clauses, *entry.resolved_trait_id) : std::nullopt;
        if (keeper.has_value()) {
            errors_.error(entry.location, kept_trait_message(*entry.resolved_trait_id, *keeper, owner));
        }
    }
    for (const auto& child : children) {
        check_kept_trait_archetype(clauses, child.traits, child.children, owner);
    }
}

SemanticAnalyzer::PhaseCollection SemanticAnalyzer::collect_phase_declarations(ProgramNode& program) {
    PhaseCollection phases;
    for (auto& declaration : program.declarations) {
        if (auto* phase = std::get_if<PhaseNode>(&declaration)) {
            phases.local_phases[phase->name] = phase;
            phases.phase_order.push_back(phase->name);
        } else if (auto* block = std::get_if<ConstBlockNode>(&declaration)) {
            for (const auto& assignment : block->assignments) {
                phases.constants[assignment.name] = assignment.value.get();
            }
        }
    }
    return phases;
}

// 40 after extraction from validate_phase_declarations (task 6.10); still
// validates 4 independent clauses (from:/after:/every:/max:) per phase.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void SemanticAnalyzer::validate_phase_from_after_every_max(const PhaseCollection& phases) {
    for (const auto& name : phases.phase_order) {
        auto* phase = phases.local_phases.at(name);
        if (phase->from_sources.empty() && phase->after_phases.empty()) {
            errors_.error(phase->location,
                          "phase '" + phase->name + "' requires a non-empty 'from:' or 'after:' block");
        }
        for (const auto& source : phase->from_sources) {
            const auto resolved = resolve_name(dotted_segments(source.spelling));
            if (!resolved.has_value() || !resolved->member_segments.empty()) {
                (void)resolve_name_required(dotted_segments(source.spelling), source.location);
                continue;
            }
            if (resolved->symbol.kind != SymbolKind::Event) {
                errors_.error(source.location,
                              "phase 'from:' dependency '" + source.spelling +
                                  "' must reference an external event, got " + symbol_kind_name(resolved->symbol.kind));
            } else if (!is_external_event(resolved->symbol)) {
                errors_.error(source.location,
                              "phase 'from:' dependency '" + source.spelling + "' must reference an external event");
            }
        }
        for (const auto& dependency : phase->after_phases) {
            const auto resolved = resolve_name(dotted_segments(dependency.spelling));
            if (!resolved.has_value() || !resolved->member_segments.empty()) {
                (void)resolve_name_required(dotted_segments(dependency.spelling), dependency.location);
                continue;
            }
            if (resolved->symbol.kind != SymbolKind::Phase) {
                errors_.error(dependency.location,
                              "phase 'after:' dependency '" + dependency.spelling + "' must reference a phase, got " +
                                  symbol_kind_name(resolved->symbol.kind));
            }
        }

        auto& resolved_phase = result_.phases.at(name);
        if (phase->max.has_value() && !phase->every.has_value()) {
            errors_.error(phase->location, "phase '" + name + "' may declare 'max:' only together with 'every:'");
        }
        if (phase->every.has_value()) {
            std::unordered_set<std::string> evaluating;
            const auto value = evaluate_numeric_constant(**phase->every, phases.constants, evaluating);
            const bool positive_float = value.has_value() && value->kind == TypeKind::Float &&
                                        std::isfinite(value->value) && value->value > 0.0L;
            const bool positive_duration =
                value.has_value() && value->kind == TypeKind::Duration && value->duration.units > 0;
            if (positive_duration) {
                resolved_phase.every_units   = value->duration.units;
                resolved_phase.every_seconds = static_cast<double>(value->duration.units) /
                                               static_cast<double>(kDurationUnitsPerSecond);
            } else if (positive_float) {
                resolved_phase.every_seconds = static_cast<double>(value->value);
                resolved_phase.every_units =
                    duration_from_seconds(static_cast<float>(*resolved_phase.every_seconds)).units;
            } else {
                errors_.error((**phase->every).location,
                              "phase '" + name + "' every value must be a positive compile-time float or duration");
            }
        }
        if (phase->max.has_value()) {
            std::unordered_set<std::string> evaluating;
            const auto value = evaluate_numeric_constant(**phase->max, phases.constants, evaluating);
            if (!value.has_value() || value->kind != TypeKind::Int || value->value <= 0.0L ||
                value->value > static_cast<long double>(std::numeric_limits<std::int64_t>::max())) {
                errors_.error((**phase->max).location,
                              "phase '" + name + "' max value must be a positive compile-time integer");
            } else {
                resolved_phase.max_repetitions = static_cast<std::int64_t>(value->value);
            }
        }
        validate_phase_rate(*phase, resolved_phase);
    }
}

namespace {

std::string undeclared_trait_message(const SymbolId& entity, const std::string& trait_name) {
    return "entity '" + entity.local_name + "' does not declare trait '" + trait_name + "'";
}

std::string missing_field_message(const std::string& trait_name, const std::string& field) {
    return "trait '" + trait_name + "' has no field '" + field + "'";
}

}  // namespace

std::optional<SymbolId> SemanticAnalyzer::carried_trait(const SymbolId& entity, const std::string& trait_name) const {
    const auto trait = try_resolve_trait_ref_to_symbol(trait_name);
    return trait.has_value() && entity_carries(entity, *trait) ? trait : std::nullopt;
}

void SemanticAnalyzer::validate_phase_rate(const PhaseNode& phase, ResolvedPhase& resolved) {
    if (!phase.rate.has_value()) {
        return;
    }
    const auto& expr  = **phase.rate;
    const auto prefix = "phase '" + phase.name + "': ";
    if (!phase.every.has_value()) {
        errors_.error(expr.location, prefix + "'rate:' needs a periodic phase, one that declares 'every:'");
        return;
    }
    const auto* member = std::get_if<MemberExpr>(&expr.expr);
    const auto* access = member == nullptr ? nullptr : std::get_if<TraitAccessExpr>(&member->object->expr);
    const auto chain =
        access == nullptr || access->cell ? std::nullopt : callee_chain_segments(*access->object);
    const auto root = chain.has_value() ? find_named_entity_root(*chain) : std::nullopt;
    if (!root.has_value() || root->second != chain->size()) {
        errors_.error(expr.location, prefix + "'rate:' takes one named `float` field, written 'Entity[Trait].field'");
        return;
    }
    const auto& entity = root->first;
    const auto trait   = carried_trait(entity, access->trait_name);
    if (!trait.has_value()) {
        errors_.error(expr.location, undeclared_trait_message(entity, access->trait_name));
        return;
    }
    const auto* declared = find_resolved_trait(*trait);
    const auto* field    = declared == nullptr ? nullptr : find_field_in(declared->fields, member->member);
    if (field == nullptr) {
        errors_.error(expr.location, missing_field_message(access->trait_name, member->member));
        return;
    }
    const auto spelled = access->trait_name + "." + member->member;
    if (declared->is_cell_field(*field)) {
        errors_.error(expr.location, prefix + "'rate:' cannot read cell field '" + spelled + "'; it holds one value per cell");
        return;
    }
    if (field->type.kind != TypeKind::Float) {
        errors_.error(expr.location,
                      prefix + "'rate:' field '" + spelled + "' has type " + type_display_name(field->type) +
                          "; 'rate:' takes one named `float` field");
        return;
    }
    resolved.rate = PhaseRate{.entity = entity, .trait = *trait, .field = member->member};
}

// 48 after extraction from validate_phase_declarations (task 6.10); the DFS
// (cycle detection, runtime-root union, ambiguity reporting) is one cohesive
// algorithm, not further decomposable without threading more state around.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void SemanticAnalyzer::resolve_phase_lineage(const PhaseCollection& phases) {
    enum class Visit : std::uint8_t { Visiting, Done };
    std::unordered_map<std::string, Visit> visit;
    std::vector<std::string> stack;
    std::unordered_set<std::string> reported_cycles;
    const auto report_cycle = [&](const std::string& name) {
        const auto cycle_start = std::ranges::find(stack, name);
        std::ostringstream path;
        for (auto it = cycle_start; it != stack.end(); ++it) {
            if (it != cycle_start) {
                path << " -> ";
            }
            path << make_canonical_id(current_module_name_, *it);
        }
        path << " -> " << make_canonical_id(current_module_name_, name);
        if (reported_cycles.insert(path.str()).second) {
            errors_.error(phases.local_phases.at(name)->location, "phase cycle: " + path.str());
        }
    };
    std::function<void(const std::string&)> resolve_lineage = [&](const std::string& name) {
        if (visit.contains(name)) {
            if (visit.at(name) == Visit::Visiting) {
                report_cycle(name);
            }
            return;
        }

        visit[name] = Visit::Visiting;
        stack.push_back(name);
        auto& resolved_phase = result_.phases.at(name);
        std::unordered_set<SymbolId, SymbolIdHash> roots;
        std::unordered_set<SymbolId, SymbolIdHash> upstream;
        for (const auto& source : phases.local_phases.at(name)->resolved_from) {
            if (is_external_event(source.symbol)) {
                roots.insert(source.symbol);
            }
        }
        for (const auto& dependency : phases.local_phases.at(name)->resolved_after) {
            const auto& symbol = dependency.symbol;
            upstream.insert(symbol);
            if (symbol.module == current_module_id_) {
                resolve_lineage(symbol.local_name);
                const auto& local = result_.phases.at(symbol.local_name);
                if (local.runtime_root.has_value()) {
                    roots.insert(*local.runtime_root);
                }
                upstream.insert(local.upstream_phases.begin(), local.upstream_phases.end());
            } else if (const auto* imported = find_imported_phase(symbol); imported != nullptr) {
                if (imported->runtime_root.has_value()) {
                    roots.insert(*imported->runtime_root);
                } else {
                    errors_.error(phases.local_phases.at(name)->location,
                                  "imported phase '" + make_canonical_id(symbol) +
                                      "' has no runtime-root lineage metadata; recompile its module");
                }
                upstream.insert(imported->upstream_phases.begin(), imported->upstream_phases.end());
            }
        }
        resolved_phase.upstream_phases.assign(upstream.begin(), upstream.end());
        std::ranges::sort(resolved_phase.upstream_phases, [](const SymbolId& lhs, const SymbolId& rhs) {
            return make_canonical_id(lhs) < make_canonical_id(rhs);
        });
        if (roots.size() == 1) {
            resolved_phase.runtime_root = *roots.begin();
        } else if (roots.size() > 1) {
            std::vector<std::string> canonical_roots;
            canonical_roots.reserve(roots.size());
            for (const auto& root : roots) {
                canonical_roots.push_back(make_canonical_id(root));
            }
            std::ranges::sort(canonical_roots);
            std::ostringstream message;
            message << "phase '" << make_canonical_id(current_module_name_, name)
                    << "' has ambiguous runtime-root lineage:";
            for (const auto& root : canonical_roots) {
                message << " '" << root << "'";
            }
            errors_.error(phases.local_phases.at(name)->location, message.str());
        }
        stack.pop_back();
        visit[name] = Visit::Done;
    };
    for (const auto& name : phases.phase_order) {
        resolve_lineage(name);
    }
}

// 27 after extraction from validate_phase_declarations (task 6.10); just over
// threshold, from the dt/alpha synthesis plus its runtime-root dt-field check.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void SemanticAnalyzer::synthesize_phase_periodic_fields(const PhaseCollection& phases) {
    // Synthesize all periodic outputs before checking any downstream
    // initializer. This makes field availability follow the phase DAG rather
    // than unordered-map iteration order (for example, render may consume
    // fixed_tick.alpha regardless of declaration/container traversal order).
    for (const auto& name : phases.phase_order) {
        auto* phase          = phases.local_phases.at(name);
        auto& resolved_phase = result_.phases.at(name);
        std::unordered_set<std::string> field_names;
        for (const auto& field : phase->fields) {
            if (!field_names.insert(field.name).second) {
                errors_.error(field.location, "duplicate field '" + field.name + "' in phase '" + name + "'");
            }
        }
        if (resolved_phase.every_seconds.has_value()) {
            for (const auto* synthetic_name : {"dt", "delta", "alpha"}) {
                if (field_names.contains(synthetic_name)) {
                    errors_.error(
                        phase->location,
                        "periodic phase '" + name + "' cannot declare synthesized field '" + synthetic_name + "'");
                    continue;
                }
                ResolvedField synthetic;
                synthetic.name               = synthetic_name;
                synthetic.type               = phase_step_type(synthetic_name);
                synthetic.is_let             = true;
                synthetic.has_default        = true;
                synthetic.is_synthesized     = true;
                synthetic.is_completion_only = std::string_view{synthetic_name} == "alpha";
                resolved_phase.fields.push_back(std::move(synthetic));
            }
            if (resolved_phase.runtime_root.has_value()) {
                const auto* root_fields = find_event_fields(*resolved_phase.runtime_root);
                const auto* root_dt     = root_fields == nullptr ? nullptr : find_field_in(*root_fields, "dt");
                if (root_dt == nullptr || root_dt->type.kind != TypeKind::Float) {
                    errors_.error(phase->location,
                                  "periodic phase '" + name + "' requires runtime root '" +
                                      make_canonical_id(*resolved_phase.runtime_root) +
                                      "' to provide float field 'dt'");
                }
            }
        }
    }
}

// 69 after extraction from validate_phase_declarations (task 6.10); the
// recursive infer_phase_expr closure (literal/unary/binary/member-chain type
// inference) plus the per-field validate+bind loop that reuses it.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void SemanticAnalyzer::validate_phase_field_initializers(const PhaseCollection& phases) {
    for (const auto& name : phases.phase_order) {
        auto* phase          = phases.local_phases.at(name);
        auto& resolved_phase = result_.phases.at(name);
        std::unordered_set<SymbolId, SymbolIdHash> allowed_phases(resolved_phase.upstream_phases.begin(),
                                                                  resolved_phase.upstream_phases.end());
        std::function<TypeInfo(const ExprNode&)> infer_phase_expr = [&](const ExprNode& expr) -> TypeInfo {
            if (const auto* literal = std::get_if<LiteralExpr>(&expr.expr)) {
                switch (literal->kind) {
                    case LiteralExpr::Kind::Int:
                        return make_int_type();
                    case LiteralExpr::Kind::Float:
                        return make_float_type();
                    case LiteralExpr::Kind::String:
                        return make_string_type();
                    case LiteralExpr::Kind::HexColor:
                        return make_color_type();
                    case LiteralExpr::Kind::Bool:
                        return make_bool_type();
                    case LiteralExpr::Kind::Duration:
                        return make_duration_type();
                }
            }
            if (const auto* unary = std::get_if<UnaryExpr>(&expr.expr)) {
                return infer_phase_expr(*unary->operand);
            }
            if (const auto* binary = std::get_if<BinaryExpr>(&expr.expr)) {
                const auto left  = infer_phase_expr(*binary->left);
                const auto right = infer_phase_expr(*binary->right);
                if (left.kind == TypeKind::Float || right.kind == TypeKind::Float) {
                    return make_float_type();
                }
                return left.kind == TypeKind::Int && right.kind == TypeKind::Int ? make_int_type()
                                                                                 : make_unknown_type();
            }
            const auto* member  = std::get_if<MemberExpr>(&expr.expr);
            const auto segments = member == nullptr ? std::nullopt : member_chain_segments(*member);
            if (!segments.has_value()) {
                errors_.error(expr.location, "phase field initializer must read upstream activation data");
                return make_unknown_type();
            }
            const auto resolved = resolve_name(*segments);
            if (!resolved.has_value() || resolved->member_segments.size() != 1) {
                (void)resolve_name_required(*segments, expr.location);
                return make_unknown_type();
            }
            const auto& source_symbol                = resolved->symbol;
            const auto& member_name                  = resolved->member_segments.front();
            const std::vector<ResolvedField>* fields = nullptr;
            if (source_symbol.kind == SymbolKind::Event && resolved_phase.runtime_root == source_symbol) {
                fields = find_event_fields(source_symbol);
            } else if (source_symbol.kind == SymbolKind::Phase && allowed_phases.contains(source_symbol)) {
                fields = find_phase_fields(source_symbol);
            } else {
                errors_.error(expr.location,
                              "phase '" + name + "' initializer cannot read non-upstream value '" +
                                  make_canonical_id(source_symbol) + "'");
                return make_unknown_type();
            }
            const auto* source_field = fields == nullptr ? nullptr : find_field_in(*fields, member_name);
            if (source_field == nullptr) {
                errors_.error(
                    expr.location,
                    "unknown activation field '" + member_name + "' on '" + make_canonical_id(source_symbol) + "'");
                return make_unknown_type();
            }
            return source_field->type;
        };

        for (std::size_t index = 0; index < phase->fields.size(); ++index) {
            auto& field_node               = phase->fields[index];
            const auto* member_initializer = std::get_if<MemberExpr>(&field_node.initializer->expr);
            if (member_initializer == nullptr) {
                errors_.error(field_node.location,
                              "phase field '" + name + "." + field_node.name +
                                  "' initializer must be a plain member-chain read of upstream activation data");
                continue;
            }

            const auto actual   = infer_phase_expr(*field_node.initializer);
            const auto expected = resolved_phase.fields[index].type;
            if (actual.kind != TypeKind::Unknown && expected.kind != TypeKind::Unknown &&
                !same_type(actual, expected)) {
                errors_.error(field_node.location,
                              "phase field '" + name + "." + field_node.name + "' has type '" + expected.name +
                                  "' but initializer has type '" + actual.name + "'");
            }

            // Re-resolve the member chain (infer_phase_expr already validated it) so the
            // binding can be recorded for codegen without threading an out-parameter
            // through the recursive type-inference closure.
            const auto segments = member_chain_segments(*member_initializer);
            if (!segments.has_value()) {
                continue;
            }
            const auto resolved = resolve_name(*segments);
            if (!resolved.has_value() || resolved->member_segments.size() != 1) {
                continue;
            }
            const auto& source_symbol = resolved->symbol;
            const auto& member_name   = resolved->member_segments.front();
            if (source_symbol.kind == SymbolKind::Event && resolved_phase.runtime_root == source_symbol) {
                resolved_phase.fields[index].source_binding = PhaseFieldSource{
                    .kind = PhaseFieldSource::Kind::RootEvent, .source = source_symbol, .member = member_name};
            } else if (source_symbol.kind == SymbolKind::Phase && allowed_phases.contains(source_symbol)) {
                resolved_phase.fields[index].source_binding = PhaseFieldSource{
                    .kind = PhaseFieldSource::Kind::UpstreamPhase, .source = source_symbol, .member = member_name};
            }
        }
    }
}

void SemanticAnalyzer::validate_phase_declarations(ProgramNode& program) {
    const auto phases = collect_phase_declarations(program);
    validate_phase_from_after_every_max(phases);
    resolve_phase_lineage(phases);
    synthesize_phase_periodic_fields(phases);
    validate_phase_field_initializers(phases);
}

namespace {

template <typename Holds>
bool holds_on_every_path(const std::vector<std::unique_ptr<StmtNode>>& stmts, const Holds& holds);

// A loop may run zero times, so it never guarantees `holds`.
template <typename Holds>
bool holds_on_every_path(const StmtNode& stmt, const Holds& holds) {
    if (holds(stmt)) {
        return true;
    }
    if (const auto* branch = std::get_if<IfStmt>(&stmt.stmt)) {
        return !branch->else_body.empty() && holds_on_every_path(branch->then_body, holds) &&
               holds_on_every_path(branch->else_body, holds) &&
               std::ranges::all_of(branch->else_if_branches,
                                   [&](const ElseIfBranch& else_if) { return holds_on_every_path(else_if.body, holds); });
    }
    if (const auto* match = std::get_if<MatchStmt>(&stmt.stmt)) {
        return match->covers_every_case() &&
               std::ranges::all_of(match->arms, [&](const MatchStmtArm& arm) { return holds_on_every_path(arm.body, holds); });
    }
    return false;
}

template <typename Holds>
bool holds_on_every_path(const std::vector<std::unique_ptr<StmtNode>>& stmts, const Holds& holds) {
    return std::ranges::any_of(stmts, [&](const auto& stmt) { return stmt != nullptr && holds_on_every_path(*stmt, holds); });
}

[[nodiscard]] bool assigns_on_every_path(const std::vector<std::unique_ptr<StmtNode>>& body,
                                         const std::string& alias,
                                         const std::string& field) {
    return holds_on_every_path(body, [&](const StmtNode& stmt) { return assigns_stage_field(stmt, alias, field); });
}

[[nodiscard]] std::unordered_set<std::string> builtin_field_names(const std::vector<DrawingRuleBuiltinField>& fields) {
    std::unordered_set<std::string> names;
    for (const auto& field : fields) {
        names.insert(field.name);
    }
    return names;
}

// The fragment-only extern a call of `func` reaches; empty when none.
[[nodiscard]] std::string fragment_only_name(const ResolvedFunc& func, const SymbolId& symbol) {
    return is_fragment_only_intrinsic(symbol) ? symbol.local_name : func.fragment_only_call;
}

}  // namespace

void SemanticAnalyzer::validate_drawing_rule_shape(const RuleNode& rule) const {
    for (const bool vertex : {true, false}) {
        const auto count = std::ranges::count_if(rule.handlers, [&](const EventHandlerNode& handler) {
            return handler.resolved_trigger == drawing_stage_trigger(vertex);
        });
        if (count != 1) {
            errors_.error(rule.location,
                          std::format("drawing rule '{}' has {} `render.{}` handler",
                                      rule.name,
                                      count == 0 ? "no" : "more than one",
                                      vertex ? "vertex" : "fragment"));
        }
    }
    for (const auto& handler : rule.handlers) {
        const bool stage = is_stage_handler(handler);
        if (!stage && (handler.resolved_trigger.has_value() || handler.has_lifecycle_trigger())) {
            errors_.error(handler.trigger_location,
                          "a drawing rule has only its `render.vertex` and `render.fragment` handlers");
        }
        if (stage && !handler.alias.has_value()) {
            errors_.error(handler.location, "a stage handler must bind an alias (e.g. 'as v') to reach its built-in fields");
        }
    }
    if (rule.pairs.has_value() || rule.rows.has_value() ||
        (rule.filter.entries.empty() && rule.filter.trait_names.empty())) {
        errors_.error(rule.location, "a drawing rule needs a unary `each:`; it draws one quad per entity");
    }
    if (rule.reduce.has_value()) {
        errors_.error(rule.reduce->location, "a drawing rule can't declare `reduce:`; it draws each row");
    }
    if (rule.limit.has_value()) {
        errors_.error(rule.limit->location, "a drawing rule can't declare `limit:`; narrow its rows with `where:`");
    }
    if (rule.repeat.has_value()) {
        errors_.error(rule.repeat->location, "a drawing rule draws each row once; it can't declare `repeat:`");
    }
    if (rule.keep.has_value()) {
        errors_.error(rule.keep->location, "a drawing rule can't keep; it writes nothing but its stage outputs");
    }
}

void SemanticAnalyzer::validate_stage_call(const CallExpr& node,
                                           const SourceLocation& location,
                                           const char* stage_desc) const {
    const auto resolved = is_shader_value_constructor(node) ? std::nullopt : resolve_callee_symbol(*node.callee);
    if (!resolved.has_value()) {
        return;
    }
    const auto& symbol = *resolved;
    const auto* func   = find_resolved_func(symbol);
    if (func == nullptr) {
        return;
    }
    const auto name          = symbol.module == current_module_id_ ? symbol.local_name : make_canonical_id(symbol);
    const auto fragment_only = fragment_only_name(*func, symbol);
    if (std::string_view(stage_desc) == "vertex" && !fragment_only.empty()) {
        errors_.error(
            location,
            func->is_extern
                ? std::format("`{}` belongs to a fragment stage", fragment_only)
                : std::format("`{}` belongs to a fragment stage, and func '{}' calls it", fragment_only, name));
        return;
    }
    if (stage_may_call(*func, symbol)) {
        return;
    }
    if (func->is_extern) {
        errors_.error(location,
                      "extern func '" + make_canonical_id(symbol) +
                          "' has no registered portable GLSL translation for a stage handler");
        return;
    }
    errors_.error(location,
                  std::format("func '{}' cannot run in a {}-stage handler: {}", name, stage_desc, func->stage_blocker));
}

template <typename E>
void SemanticAnalyzer::validate_stage_expression(const E& node,
                                                 const ExprNode& expr,
                                                 const std::function<void(const ExprNode&)>& visit_expr,
                                                 const char* stage_desc) const {
    if constexpr (std::is_same_v<E, QueryCallExpr>) {
        errors_.error(expr.location,
                      "a stage handler can't run the world query '" + expression_spelling(*node.callee, "query") + "'");
    } else if constexpr (std::is_same_v<E, SpawnExpr>) {
        errors_.error(expr.location, "a stage handler writes only stage outputs; it can't `spawn`");
    } else if constexpr (std::is_same_v<E, SelfExpr>) {
        errors_.error(expr.location, "a stage handler can't read a value of type 'entity_id'; `self` is an entity");
    } else if constexpr (std::is_same_v<E, TraitAccessExpr>) {
        if (node.cell) {
            errors_.error(expr.location, "a stage handler does not read cells; a cell can change from sample to sample");
            return;
        }
        visit_expr(*node.object);
    } else if constexpr (std::is_same_v<E, BinaryExpr>) {
        visit_expr(*node.left);
        visit_expr(*node.right);
    } else if constexpr (std::is_same_v<E, UnaryExpr>) {
        visit_expr(*node.operand);
    } else if constexpr (std::is_same_v<E, CallExpr>) {
        validate_stage_call(node, expr.location, stage_desc);
        for (const auto& arg : node.args) {
            visit_expr(*arg);
        }
    } else if constexpr (std::is_same_v<E, MemberExpr>) {
        if (node.resolved_const_id.has_value()) {
            check_stage_constant(*node.resolved_const_id, expr.location, stage_desc);
        } else {
            visit_expr(*node.object);
        }
    } else if constexpr (std::is_same_v<E, IdentExpr>) {
        if (node.resolved_const_id.has_value()) {
            check_stage_constant(*node.resolved_const_id, expr.location, stage_desc);
        }
    } else if constexpr (std::is_same_v<E, MatchExpr>) {
        visit_expr(*node.subject);
        for (const auto& arm : node.arms) {
            visit_expr(*arm.pattern);
            visit_expr(*arm.body);
        }
    } else if constexpr (std::is_same_v<E, IfExpr>) {
        visit_expr(*node.condition);
        visit_expr(*node.then_expr);
        visit_expr(*node.else_expr);
    } else if constexpr (std::is_same_v<E, ListExpr>) {
        for (const auto& element : node.elements) {
            visit_expr(*element);
        }
    }
}

void SemanticAnalyzer::validate_stage_assignment(const VarAssign& node,
                                                 const std::string& alias,
                                                 const std::unordered_set<std::string>& filter_alias_names,
                                                 const std::unordered_set<std::string>& writable_output_fields) const {
    const bool output   = node.name == alias && node.path.size() == 1 && writable_output_fields.contains(node.path.front());
    const bool own_name = node.name == alias || filter_alias_names.contains(node.name) || !node.path.empty();
    if (node.target != nullptr || (!output && own_name)) {
        errors_.error(node.location, "a stage handler writes only stage outputs and its own locals");
    }
}

template <typename S, typename Forbid>
void SemanticAnalyzer::validate_stage_statement(
    const S& node,
    const std::string& alias,
    const std::unordered_set<std::string>& filter_alias_names,
    const std::unordered_set<std::string>& writable_output_fields,
    const std::function<void(const ExprNode&)>& visit_expr,
    const std::function<void(const std::vector<std::unique_ptr<StmtNode>>&)>& visit_stmts,
    const Forbid& forbid_statement) const {
    if constexpr (std::is_same_v<S, LetStmt>) {
        visit_expr(*node.value);
    } else if constexpr (std::is_same_v<S, VarAssign>) {
        visit_expr(*node.value);
        if (node.target != nullptr) {
            visit_expr(*node.target);
        }
        validate_stage_assignment(node, alias, filter_alias_names, writable_output_fields);
    } else if constexpr (std::is_same_v<S, IfStmt>) {
        visit_expr(*node.condition);
        visit_stmts(node.then_body);
        for (const auto& branch : node.else_if_branches) {
            visit_expr(*branch.condition);
            visit_stmts(branch.body);
        }
        visit_stmts(node.else_body);
    } else if constexpr (std::is_same_v<S, ExprStmt>) {
        visit_expr(*node.expr);
    } else if constexpr (std::is_same_v<S, EmitStmt>) {
        forbid_statement(node.location, "emit");
    } else if constexpr (std::is_same_v<S, SpawnStmt>) {
        forbid_statement(node.location, "spawn");
    } else if constexpr (std::is_same_v<S, DestroyStmt>) {
        forbid_statement(node.location, "destroy");
    } else if constexpr (std::is_same_v<S, LoadStmt>) {
        forbid_statement(node.location, "load");
    } else if constexpr (std::is_same_v<S, AddTraitStmt>) {
        forbid_statement(node.location, "add");
    } else if constexpr (std::is_same_v<S, RemoveTraitStmt>) {
        forbid_statement(node.location, "remove");
    } else if constexpr (std::is_same_v<S, ProjectTraitStmt>) {
        forbid_statement(node.location, "project");
    } else if constexpr (std::is_same_v<S, SetTraitStmt>) {
        forbid_statement(node.location, "set");
    } else if constexpr (std::is_same_v<S, ReturnStmt>) {
        errors_.error(node.location, "'return' is not allowed in a stage handler body");
    } else if constexpr (std::is_same_v<S, ForeachStmt>) {
        if (!is_constant_range(*node.iterable)) {
            errors_.error(node.location,
                          "a stage handler loops only over `range(...)` of constants; the loop bound is not constant");
        }
        visit_stmts(node.body);
    } else if constexpr (std::is_same_v<S, MatchStmt>) {
        if (std::ranges::any_of(node.arms, [](const MatchStmtArm& arm) { return arm.resolved_trait_id.has_value(); })) {
            errors_.error(node.location, "a trait 'match' is not allowed in a stage handler body");
            return;
        }
        visit_expr(*node.subject);
        for (const auto& arm : node.arms) {
            visit_stmts(arm.body);
        }
    }
}

// The type of a value a stage reads at `node`: a duration literal or conversion,
// a field of the row, or a field reached through a trait access.
std::optional<TypeInfo> SemanticAnalyzer::stage_read_type(const ExprNode& node, const StageBindings& bindings) const {
    const auto asset = read_asset(node);
    if (auto type = asset.has_value() ? asset_handle_type(asset->kind) : std::nullopt) {
        return type;
    }
    if (const auto* literal = std::get_if<LiteralExpr>(&node.expr)) {
        return literal->kind == LiteralExpr::Kind::Duration ? std::optional(make_duration_type()) : std::nullopt;
    }
    if (const auto* call = std::get_if<CallExpr>(&node.expr)) {
        const auto* callee = std::get_if<IdentExpr>(&call->callee->expr);
        return callee != nullptr && is_duration_conversion(callee->name) ? std::optional(make_duration_type())
                                                                         : std::nullopt;
    }
    const auto* member = std::get_if<MemberExpr>(&node.expr);
    if (member == nullptr) {
        return std::nullopt;
    }
    const auto* trait = stage_trait_of(*member->object, bindings);
    return trait == nullptr ? std::nullopt : std::optional(find_field_type_in(trait->fields, member->member));
}

// The whole trait `node` names in a stage: a trait access, through a link or not, or a row binding.
const ResolvedTrait* SemanticAnalyzer::stage_trait_of(const ExprNode& node, const StageBindings& bindings) const {
    if (const auto* access = std::get_if<TraitAccessExpr>(&node.expr); access != nullptr && !access->cell) {
        const auto& symbol = access->link_target.has_value() ? access->link_target : access->resolved_trait_id;
        return symbol.has_value() ? find_resolved_trait(*symbol) : nullptr;
    }
    const auto* owner = std::get_if<IdentExpr>(&node.expr);
    const auto found  = owner == nullptr ? bindings.end() : bindings.find(owner->name);
    return found == bindings.end() ? nullptr : found->second;
}

std::optional<SemanticAnalyzer::CalledFunc> SemanticAnalyzer::called_func(const ExprNode& node) const {
    const auto* call  = std::get_if<CallExpr>(&node.expr);
    const auto symbol = call == nullptr ? std::nullopt : resolve_callee_symbol(*call->callee);
    if (!symbol.has_value()) {
        return std::nullopt;
    }
    const auto* func = find_resolved_func(*symbol);
    if (func == nullptr) {
        return std::nullopt;
    }
    return CalledFunc{.call = call, .symbol = *symbol, .func = func};
}

// A stage handler runs on the GPU: it holds only shader values, and a duration
// would need a 64-bit integer GLSL lacks.
void SemanticAnalyzer::reject_stage_value_types(const RuleNode& rule, const EventHandlerNode& handler) const {
    const auto bindings = build_filter_bindings(rule.filter);
    // The link a trait access reads through is not a value the stage holds.
    std::unordered_set<const ExprNode*> link_owners;
    std::unordered_set<const ExprNode*> texture_uses;
    for_each_statement_expression(handler.body, [&](const ExprNode& top) {
        visit_expression(top, [&](const ExprNode& node) {
            if (const auto* access = std::get_if<TraitAccessExpr>(&node.expr)) {
                link_owners.insert(access->object.get());
            }
            if (const auto called = called_func(node)) {
                const auto uses = texture_arguments(*called->call, *called->func);
                texture_uses.insert(uses.begin(), uses.end());
            }
        });
    });
    const auto report = [&](const ExprNode& node, const TypeInfo& type) {
        if (type.kind == TypeKind::TextureId) {
            if (!texture_uses.contains(&node)) {
                errors_.error(node.location, "a stage uses a texture only in `textures.sample`");
            }
            return;
        }
        if (type.kind == TypeKind::Duration) {
            errors_.error(node.location,
                          "a stage handler can't use a `duration`; convert it with `seconds(...)` in a rule "
                          "before the stage");
            return;
        }
        errors_.error(node.location,
                      "a stage handler can't read a value of type '" + type_display_name(type) +
                          "'; a stage reads int, float, bool, vec2, vec3, color and enum values");
    };
    for_each_statement_expression(handler.body, [&](const ExprNode& top) {
        visit_expression(top, [&](const ExprNode& node) {
            const auto type = link_owners.contains(&node) ? std::nullopt : stage_read_type(node, bindings);
            if (type.has_value() && type->kind != TypeKind::Unknown && !is_glsl_value_type(type->kind)) {
                report(node, *type);
            }
        });
    });
}

// A whole Surface trait, through a named entity, a link or the row, is only the
// `surface` argument of `textures.sample_surface`, which binds its picture.
void SemanticAnalyzer::reject_stage_surface_uses(const RuleNode& rule, const EventHandlerNode& handler) const {
    const auto bindings = build_filter_bindings(rule.filter);
    // A parent is visited before its children, so the uses it allows are known when they are reached.
    std::unordered_set<const ExprNode*> allowed;
    for_each_statement_expression(handler.body, [&](const ExprNode& top) {
        visit_expression(top, [&](const ExprNode& node) {
            if (const auto* member = std::get_if<MemberExpr>(&node.expr)) {
                allowed.insert(member->object.get());
            }
            const auto called = called_func(node);
            if (called.has_value() && is_surface_sampler(called->symbol) && !called->call->args.empty()) {
                allowed.insert(called->call->args.front().get());
            }
            const auto* trait = allowed.contains(&node) ? nullptr : stage_trait_of(node, bindings);
            if (trait != nullptr && trait->canonical_id == kSurfaceTrait) {
                errors_.error(node.location, "a stage uses a surface only in `textures.sample_surface`");
            }
        });
    });
}

// A row value is a field of the row, or a field read through one of its links; a texture is bound, not sent per row.
void SemanticAnalyzer::check_drawing_row_value_count(const RuleNode& rule) const {
    const auto bindings = build_filter_bindings(rule.filter);
    std::unordered_set<const ExprNode*> link_owners;
    std::unordered_set<std::string> values;
    const auto is_row_value = [&](const ExprNode& node) {
        const auto* member = std::get_if<MemberExpr>(&node.expr);
        if (member == nullptr || link_owners.contains(&node)) {
            return false;
        }
        const auto* owner  = std::get_if<IdentExpr>(&member->object->expr);
        const auto* access = std::get_if<TraitAccessExpr>(&member->object->expr);
        const bool from_row = (owner != nullptr && bindings.contains(owner->name)) ||
                              (access != nullptr && !access->cell && !access->named_ref().has_value());
        const auto type = from_row ? stage_read_type(node, bindings) : std::nullopt;
        return type.has_value() && type->kind != TypeKind::TextureId;
    };
    for (const auto& handler : rule.handlers) {
        if (!is_stage_handler(handler)) {
            continue;
        }
        for_each_statement_expression(handler.body, [&](const ExprNode& top) {
            visit_expression(top, [&](const ExprNode& node) {
                if (const auto* access = std::get_if<TraitAccessExpr>(&node.expr)) {
                    link_owners.insert(access->object.get());
                }
            });
            visit_expression(top, [&](const ExprNode& node) {
                if (is_row_value(node)) {
                    values.insert(expression_spelling(node, "?"));
                }
            });
        });
    }
    if (std::cmp_greater(values.size(), kDrawingRowValueLimit)) {
        errors_.error(rule.location,
                      std::format("drawing rule '{}' reads {} distinct row values; a drawing rule reads at most {}",
                                  rule.name,
                                  values.size(),
                                  kDrawingRowValueLimit));
    }
}

void SemanticAnalyzer::validate_stage_outputs(const EventHandlerNode& handler, bool is_vertex) const {
    if (!handler.alias.has_value()) {
        return;
    }
    const auto& alias = *handler.alias;
    if (!is_vertex) {
        const auto assigns_output = [&](const StmtNode& stmt) {
            return assigns_stage_field(stmt, alias, "frag_color") || assigns_stage_field(stmt, alias, "light");
        };
        if (!holds_on_every_path(handler.body, assigns_output)) {
            errors_.error(handler.location,
                          "the fragment handler must assign `frag_color` or `light` on every path; a path "
                          "assigns no output");
        }
        return;
    }
    const bool world  = assigns_stage_output(handler.body, alias, "world_position");
    const bool screen = assigns_stage_output(handler.body, alias, "screen_position");
    if (world && screen) {
        errors_.error(handler.location,
                      "the vertex handler must assign exactly one of `world_position` and `screen_position`");
        return;
    }
    if (!assigns_on_every_path(handler.body, alias, screen ? "screen_position" : "world_position")) {
        errors_.error(handler.location,
                      "the vertex handler must assign `world_position` or `screen_position` on every path");
    }
}

// A stage body becomes GLSL: locals, `if`, value `match` and calls a shader can
// run; reads like a unary rule's; writes only to its outputs and locals.
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- single consolidated statement+expression walker
void SemanticAnalyzer::validate_stage_handler_body(const RuleNode& rule,
                                                   const EventHandlerNode& handler,
                                                   bool is_vertex) const {
    static const auto kVertexOutputs   = builtin_field_names(drawing_vertex_output_fields());
    static const auto kFragmentOutputs = builtin_field_names(drawing_fragment_output_fields());
    const char* stage_desc = is_vertex ? "vertex" : "fragment";

    std::unordered_set<std::string> filter_alias_names;
    for (const auto& entry : rule.filter.entries) {
        filter_alias_names.insert(entry.alias.value_or(
            entry.resolved_trait_id.has_value() ? entry.resolved_trait_id->local_name : entry.qualified_name));
    }
    filter_alias_names.insert(rule.filter.trait_names.begin(), rule.filter.trait_names.end());

    std::function<void(const ExprNode&)> visit_expr;
    std::function<void(const std::vector<std::unique_ptr<StmtNode>>&)> visit_stmts;
    visit_expr = [&](const ExprNode& expr) {
        std::visit([&](const auto& node) { validate_stage_expression(node, expr, visit_expr, stage_desc); }, expr.expr);
    };
    const auto forbid_statement = [&](const SourceLocation& loc, const char* keyword) {
        errors_.error(loc, std::string("a stage handler writes only stage outputs; it can't `") + keyword + "`");
    };
    const auto alias = handler.alias.value_or("");
    visit_stmts      = [&](const std::vector<std::unique_ptr<StmtNode>>& stmts) {
        for (const auto& stmt : stmts) {
            std::visit(
                [&](const auto& node) {
                    validate_stage_statement(node,
                                             alias,
                                             filter_alias_names,
                                             is_vertex ? kVertexOutputs : kFragmentOutputs,
                                             visit_expr,
                                             visit_stmts,
                                             forbid_statement);
                },
                stmt->stmt);
        }
    };
    visit_stmts(handler.body);
    reject_stage_value_types(rule, handler);
    reject_stage_surface_uses(rule, handler);
    validate_stage_outputs(handler, is_vertex);
}

// Outside a stage nothing can run a fragment-only function: rules run on the CPU.
void SemanticAnalyzer::reject_fragment_only_calls(const ProgramNode& program) const {
    const auto check = [&](const ExprNode& top) {
        visit_expression(top, [&](const ExprNode& node) {
            const auto called = called_func(node);
            const auto name   = called.has_value() ? fragment_only_name(*called->func, called->symbol) : std::string();
            if (!name.empty()) {
                errors_.error(node.location,
                              std::format("`{}` belongs to a fragment stage; a rule can't call it", name));
            }
        });
    };
    for (const auto& decl : program.declarations) {
        const auto* rule = std::get_if<RuleNode>(&decl);
        if (rule == nullptr) {
            continue;
        }
        if (rule->where_clause.has_value()) {
            for (const auto& predicate : rule->where_clause->predicates) {
                check(*predicate);
            }
        }
        for (const auto& handler : rule->handlers) {
            if (!is_stage_handler(handler)) {
                for_each_statement_expression(handler.body, check);
            }
        }
    }
}

// A rule with a handler on `render.vertex` or `render.fragment` is a drawing rule.
void SemanticAnalyzer::validate_drawing_rules(ProgramNode& program) {
    reject_fragment_only_calls(program);
    for (auto& decl : program.declarations) {
        auto* rule = std::get_if<RuleNode>(&decl);
        if (rule == nullptr || !is_drawing_rule(*rule)) {
            continue;
        }
        validate_drawing_rule_shape(*rule);
        for (const auto& handler : rule->handlers) {
            if (!is_stage_handler(handler)) {
                continue;
            }
            validate_stage_handler_body(*rule, handler, *handler.resolved_trigger == drawing_stage_trigger(true));
        }
        check_drawing_row_value_count(*rule);
        if (rule->resolved_rule_id.has_value()) {
            result_.execution_graph.drawing_rules.push_back(
                DrawingRulePlan{.rule             = *rule->resolved_rule_id,
                                .vertex_handler   = HandlerIdentity{.rule    = *rule->resolved_rule_id,
                                                                    .trigger = drawing_stage_trigger(true)},
                                .fragment_handler = HandlerIdentity{.rule    = *rule->resolved_rule_id,
                                                                    .trigger = drawing_stage_trigger(false)}});
        }
    }
}

void SemanticAnalyzer::validate_filter_clause_traits(FilterClause& filter, const std::string& owner_desc) {
    if (!filter.entries.empty()) {
        // Rich filter entries (multi-module parser path)
        for (auto& entry : filter.entries) {
            std::string simple_name;
            resolve_filter_entry(entry, simple_name);
        }
    } else {
        // Backward-compat: simple trait_names list
        for (auto& trait_name : filter.trait_names) {
            // Local trait — always valid
            if (trait_names_.contains(trait_name)) {
                continue;
            }
            const auto prev_errors = errors_.error_count();
            const auto canonical   = resolve_trait_ref_to_canonical(trait_name, filter.location);
            if (canonical.empty() && errors_.error_count() == prev_errors) {
                errors_.error(filter.location, std::format("{} filters on unknown trait '{}'", owner_desc, trait_name));
            }
        }
    }
}

void SemanticAnalyzer::validate_selectionless_handlers(RuleNode& rule) {
    // task 11.12: if rule has no filter traits, handler bodies cannot
    // access trait fields through a dotted assignment.
    // Pair rules get their own read-only/no-implicit-entity diagnostics
    // instead of this generic "no filter clause" message.
    bool has_filter = !rule.filter.entries.empty() || !rule.filter.trait_names.empty();
    if (!has_filter && !rule.pairs.has_value()) {
        for (auto& handler : rule.handlers) {
            // Stage handlers reach their built-in fields through their alias; validate_drawing_rules checks them.
            if (is_stage_handler(handler)) {
                continue;
            }
            std::unordered_set<std::string> trigger_aliases;
            if (handler.alias.has_value() && handler.has_lifecycle_trigger()) {
                trigger_aliases.insert(*handler.alias);
            }
            check_no_field_access(handler.body, rule.name, std::move(trigger_aliases));
        }
    }
}

void SemanticAnalyzer::validate_rule_filters(ProgramNode& program) {
    for (auto& decl : program.declarations) {
        if (auto* rule = std::get_if<RuleNode>(&decl)) {
            validate_filter_clause_traits(rule->filter, "rule '" + rule->name + "'");

            validate_selectionless_handlers(*rule);

            validate_pair_bindings(*rule);
            if (!reject_row_domain_clauses(*rule)) {
                validateReduceClause(*rule);
                validate_keep_clause(*rule);
            } else if (rule->keep.has_value() && !rule->keep->arguments.empty()) {
                validate_keep_clause(*rule);
            }
            validateOrderByClause(*rule);
            validateLimitClause(*rule);
            validate_repeat_clause(*rule);
        }
        if (auto* rule = std::get_if<ExternRuleNode>(&decl)) {
            validate_filter_clause_traits(rule->filter, "extern rule '" + rule->name + "'");
            validateOrderByClause(*rule);
        }
    }
}

// ── Phase 3e: Where Clause Validation (dsl-where-clause) ───────────────────

// Structurally identical to check_func_purity_expr's deny-list walk, applied
// to a where: predicate expression instead of a func body statement. Unlike
// func bodies, where: predicates are parsed as bare expressions, so the
// statement-level impure forms (emit, destroy, add, remove, project, trait
// mutation) cannot even appear here — the parser rejects them before this
// runs. Only the two impure *expression* forms need an explicit check:
// QueryCallExpr (world query) and SpawnExpr (structural command); CallExpr
// purity comes from the callee's already-computed ResolvedFunc::effect_summary
// (empty = pure, non-empty or unknown = impure), the same source contract
// inference's add_call_effects already trusts.
void SemanticAnalyzer::check_clause_purity_expr(const ExprNode& expr, const char* message) {
    check_purity_deny_list(
        expr,
        /*on_call=*/
        [this, message](const CallExpr& e) {
            if (e.resolved_callee_id.has_value()) {
                const auto* function = find_resolved_func(*e.resolved_callee_id);
                if (function != nullptr && (!function->effect_summary.has_value() || !function->effect_summary->empty())) {
                    errors_.error(e.location, message);
                }
            }
        },
        /*on_spawn=*/[this, message](const SpawnExpr& e) { errors_.error(e.location, message); },
        /*on_query=*/[this, message](const QueryCallExpr& e) { errors_.error(e.location, message); });
}

void SemanticAnalyzer::validate_where_clauses(ProgramNode& program) {
    for (auto& decl : program.declarations) {
        auto* rule = std::get_if<RuleNode>(&decl);
        if (rule == nullptr || !rule->where_clause.has_value()) {
            continue;
        }

        if (rule->filter.entries.empty() && !rule->pairs.has_value() && !rule->rows.has_value()) {
            errors_.error(rule->where_clause->location,
                          "'where:' requires rule '" + rule->name + "' to declare an existing 'each:' or 'pairs:'"
                                                                    " domain");
            continue;
        }

        auto filter_bindings            = build_filter_bindings(rule->filter);
        const auto pair_scope           = rule_scope(*rule);
        const PairScope* pair_scope_ptr = pair_scope.has_value() ? &*pair_scope : nullptr;
        const std::unordered_map<std::string, TypeInfo> self_context{{"__self_context", make_entity_id_type()}};

        for (auto& predicate : rule->where_clause->predicates) {
            // Purity first: an impure predicate is invalid regardless of its
            // type, and letting infer_expr_type run first would surface its
            // own diagnostics (e.g. a query's "requires world access") ahead
            // of the more fundamental "must be pure" rejection.
            const auto error_count_before = errors_.error_count();
            check_clause_purity_expr(*predicate, "where: predicates must be pure");
            if (errors_.error_count() > error_count_before) {
                continue;
            }
            auto predicate_type = infer_expr_type(*predicate, filter_bindings, self_context, nullptr, pair_scope_ptr);
            if (predicate_type.kind != TypeKind::Bool && predicate_type.kind != TypeKind::Unknown) {
                errors_.error(predicate->location, "where: predicate must be of type 'bool'");
            }
        }
    }
}

// ── When Clause ─────────────────────────────────────────────────────────

void SemanticAnalyzer::validate_when_clauses(ProgramNode& program) {
    for (const auto& decl : program.declarations) {
        const auto* rule = std::get_if<RuleNode>(&decl);
        if (rule == nullptr || !rule->when_clause.has_value()) {
            continue;
        }
        const auto bindings        = rule_binding_names(*rule);
        const auto report_binding = [this](const std::string& name, const SourceLocation& location) {
            errors_.error(location, "when: cannot read '" + name + "'; use where: for per-entity conditions");
        };
        for (const auto& predicate : rule->when_clause->predicates) {
            const auto error_count_before = errors_.error_count();
            check_clause_purity_expr(*predicate, "when: predicates must be pure");
            visit_expression(*predicate, [&](const ExprNode& node) {
                if (std::holds_alternative<SelfExpr>(node.expr)) {
                    report_binding("self", node.location);
                } else if (const auto* ident = std::get_if<IdentExpr>(&node.expr);
                           ident != nullptr && !ident->resolved_entity_id.has_value() &&
                           bindings.contains(ident->name)) {
                    report_binding(ident->name, node.location);
                }
            });
            if (errors_.error_count() > error_count_before) {
                continue;
            }
            const auto predicate_type = infer_expr_type(*predicate, {}, {}, nullptr, nullptr);
            if (predicate_type.kind != TypeKind::Bool && predicate_type.kind != TypeKind::Unknown) {
                errors_.error(predicate->location, "when: predicate must be of type 'bool'");
            }
        }
    }
}

namespace {

void insert_trigger_names(std::unordered_set<std::string>& names, const EventHandlerNode& handler) {
    if (handler.trigger_form == HandlerTriggerForm::Event) {
        names.insert(handler.event_name);
    }
    if (handler.alias.has_value()) {
        names.insert(*handler.alias);
    }
}

}  // namespace

std::unordered_set<std::string> SemanticAnalyzer::rule_binding_names(const RuleNode& rule) const {
    auto names = rule_domain_names(rule);
    for (const auto& handler : rule.handlers) {
        insert_trigger_names(names, handler);
    }
    return names;
}

std::unordered_set<std::string> SemanticAnalyzer::rule_domain_names(const RuleNode& rule) const {
    auto names = unary_domain_scope_names(build_filter_bindings(rule.filter));
    if (rule.rows.has_value()) {
        names.insert(rule.rows->alias);
    }
    if (rule.pairs.has_value()) {
        for (const auto& binding : rule.pairs.value().bindings) {
            names.insert(binding.name);
            for (const auto& entry : binding.traits) {
                if (entry.alias.has_value()) {
                    names.insert(*entry.alias);
                }
            }
        }
    }
    return names;
}

// ── Named Entity Access ──────────────────────────────────────────────────

void SemanticAnalyzer::resolve_archetype_entity_values(ProgramNode& program) {
    for (auto& decl : program.declarations) {
        if (auto* entity = std::get_if<EntityNode>(&decl)) {
            resolve_named_access_entries(entity->traits, {}, NamedAccessContext::Archetype);
            resolve_named_access_children(entity->children, {});
            resolve_named_access_overrides(entity->child_overrides, {}, NamedAccessContext::Archetype);
        } else if (auto* tmpl = std::get_if<TemplateNode>(&decl)) {
            std::unordered_set<std::string> parameters;
            for (const auto& parameter : tmpl->parameters) {
                parameters.insert(parameter.name);
            }
            resolve_named_access_entries(tmpl->traits, parameters, NamedAccessContext::Archetype);
            resolve_named_access_children(tmpl->children, parameters);
        }
    }
}

void SemanticAnalyzer::collect_named_entities(const ProgramNode& program) {
    for (const auto& decl : program.declarations) {
        const auto* entity = std::get_if<EntityNode>(&decl);
        if (entity == nullptr) {
            continue;
        }
        ImportedEntity named{.name        = entity->name,
                             .module_name = current_module_name_,
                             .symbol_id   = make_symbol_id(SymbolKind::Entity, current_module_id_, entity->name),
                             .traits      = {}};
        for (const auto& entry : entity->traits) {
            auto trait = entry.resolved_trait_id.has_value() ? entry.resolved_trait_id
                                                              : try_resolve_trait_ref_to_symbol(entry.trait_name);
            if (trait.has_value()) {
                named.traits.push_back(std::move(*trait));
            }
        }
        if (entity->is_pub) {
            result_.pub_entities[entity->name] = named;
        }
        named_entities_[entity->name] = std::move(named);
    }
}

// Clauses run outside handlers, so only the domain shadows names there; each
// handler body also sees its own trigger names. Pair aliases are left out of
// the shadowed names so they resolve; a local of the same name still shadows one.
void SemanticAnalyzer::resolve_named_rule_access(RuleNode& rule) {
    auto bindings          = rule_domain_names(rule);
    const auto full_scope  = rule_scope(rule).value_or(PairScope{});
    const auto after_scope = rule.reduce.has_value() ? build_reduced_handler_scope(rule) : full_scope;
    for (const auto& [_, binding] : full_scope) {
        for (const auto& [alias, _spelling] : binding.trait_by_alias) {
            bindings.erase(alias);
        }
    }
    const auto clause = [&](ExprNode& expr) {
        resolve_named_access_expr(expr, bindings, NamedAccessContext::Rule);
    };
    access_pair_scope_ = rule.pairs.has_value() || rule.rows.has_value() ? &full_scope : nullptr;
    access_self_traits_     = self_cell_traits(rule);
    access_carrier_aliases_ = carrier_aliases(rule);
    if (rule.where_clause.has_value()) {
        std::ranges::for_each(rule.where_clause->predicates, [&](auto& predicate) { clause(*predicate); });
    }
    if (rule.when_clause.has_value()) {
        std::ranges::for_each(rule.when_clause->predicates, [&](auto& predicate) { clause(*predicate); });
    }
    if (rule.limit.has_value()) {
        for_each_limit_count(*rule.limit, clause);
    }
    if (rule.repeat.has_value()) {
        clause(*rule.repeat->count);
    }
    auto scope = bindings;
    if (rule.reduce.has_value()) {
        for_each_reducer_expr(*rule.reduce, clause);
        scope.merge(reducer_names(rule));
    }
    access_pair_scope_ = rule.pairs.has_value() ? &after_scope : nullptr;
    for (auto& key : rule.order_by) {
        resolve_named_access_expr(*key.expression, scope, NamedAccessContext::Rule);
    }
    for (auto& handler : rule.handlers) {
        auto handler_scope = scope;
        insert_trigger_names(handler_scope, handler);
        resolve_named_access_stmts(handler.body, handler_scope, NamedAccessContext::Rule);
    }
    access_pair_scope_ = nullptr;
    if (rule.keep.has_value()) {
        resolve_named_keep_access(rule, scope, after_scope);
    }
    access_self_traits_.clear();
    access_carrier_aliases_.clear();
}

// An unreduced pair keep sees only its recipient binding.
void SemanticAnalyzer::resolve_named_keep_access(RuleNode& rule,
                                                 const std::unordered_set<std::string>& scope,
                                                 const PairScope& after_scope) {
    auto& keep              = *rule.keep;
    const bool unreduced    = rule.pairs.has_value() && !rule.reduce.has_value() && keep.binding.has_value();
    const auto keep_scope   = unreduced ? build_single_binding_scope(rule, *keep.binding) : after_scope;
    access_pair_scope_      = rule.pairs.has_value() ? &keep_scope : nullptr;
    for (auto& field : keep.fields) {
        resolve_named_access_expr(*field.value, scope, NamedAccessContext::Rule);
    }
    if (keep.condition != nullptr) {
        resolve_named_access_expr(*keep.condition, scope, NamedAccessContext::Rule);
    }
    access_pair_scope_ = nullptr;
}

void SemanticAnalyzer::resolve_named_entity_access(ProgramNode& program) {
    for (auto& decl : program.declarations) {
        if (auto* rule = std::get_if<RuleNode>(&decl)) {
            resolve_named_rule_access(*rule);
        } else if (auto* func = std::get_if<FuncNode>(&decl)) {
            std::unordered_set<std::string> parameters;
            for (const auto& parameter : func->params) {
                parameters.insert(parameter.name);
            }
            resolve_named_access_stmts(func->body, std::move(parameters), NamedAccessContext::Elsewhere);
        } else if (auto* consts = std::get_if<ConstBlockNode>(&decl)) {
            for (auto& assignment : consts->assignments) {
                resolve_named_access_expr(*assignment.value, {}, NamedAccessContext::Elsewhere);
            }
        }
    }
}

std::optional<std::pair<SymbolId, std::size_t>> SemanticAnalyzer::find_named_entity_root(
    const std::vector<std::string>& chain) const {
    if (entity_names_.contains(chain.front())) {
        return std::pair{make_symbol_id(SymbolKind::Entity, current_module_id_, chain.front()), std::size_t{1}};
    }
    if (chain.size() < 2) {
        return std::nullopt;
    }
    const auto module = imports_.modules.find(chain.front());
    if (module == imports_.modules.end()) {
        return std::nullopt;
    }
    const auto entity = module->second.entities.find(chain[1]);
    if (entity == module->second.entities.end()) {
        return std::nullopt;
    }
    return std::pair{entity->second.symbol_id, std::size_t{2}};
}

const ImportedEntity* SemanticAnalyzer::find_named_entity(const SymbolId& entity) const {
    if (entity.module.name == current_module_name_) {
        const auto found = named_entities_.find(entity.local_name);
        return found == named_entities_.end() ? nullptr : &found->second;
    }
    for (const auto& [_, symbols] : imports_.modules) {
        if (symbols.module_name != entity.module.name) {
            continue;
        }
        if (const auto found = symbols.entities.find(entity.local_name); found != symbols.entities.end()) {
            return &found->second;
        }
    }
    return nullptr;
}

TypeInfo SemanticAnalyzer::trait_field_type(const SymbolId& trait_id, const std::vector<std::string>& fields) const {
    const auto* trait = find_resolved_trait(trait_id);
    if (trait == nullptr || fields.empty()) {
        return make_unknown_type();
    }
    return descend_vector_color_members(find_field_type_in(trait->fields, fields.front()), fields, 1);
}

namespace {

std::unique_ptr<ExprNode> append_members(std::unique_ptr<ExprNode> expr,
                                         std::span<const std::string> members,
                                         const SourceLocation& location) {
    for (const auto& member : members) {
        expr = std::make_unique<ExprNode>(
            ExprNode::Variant{MemberExpr{.object = std::move(expr), .member = member, .location = location}}, location);
    }
    return expr;
}

std::unique_ptr<ExprNode> make_dotted_expr(const std::vector<std::string>& segments,
                                           std::size_t end,
                                           const SourceLocation& location) {
    auto root =
        std::make_unique<ExprNode>(ExprNode::Variant{IdentExpr{.name = segments.front(), .location = location}}, location);
    return append_members(std::move(root), std::span(segments).subspan(1, end - 1), location);
}

std::unique_ptr<ExprNode> make_trait_access_expr(std::unique_ptr<ExprNode> base,
                                                 const std::string& trait,
                                                 const std::vector<std::string>& fields,
                                                 const SourceLocation& location) {
    auto access = std::make_unique<ExprNode>(
        ExprNode::Variant{TraitAccessExpr{.object = std::move(base), .trait_name = trait, .location = location}},
        location);
    return append_members(std::move(access), fields, location);
}

std::string with_fields(std::string text, const std::vector<std::string>& fields) {
    for (const auto& field : fields) {
        text += '.';
        text += field;
    }
    return text;
}

std::vector<std::string> segments_after(const std::vector<std::string>& chain, std::size_t begin) {
    return {chain.begin() + static_cast<std::ptrdiff_t>(begin), chain.end()};
}

}  // namespace

void SemanticAnalyzer::check_trait_access_fields(const TraitAccessExpr& access,
                                                 const std::vector<std::string>& fields,
                                                 const SourceLocation& location,
                                                 const std::string& kind) {
    if (fields.empty() && &access == whole_access_argument_) {
        return;
    }
    if (fields.empty()) {
        errors_.error(location,
                      kind + " field access needs a field after '" + dotted_name_of(*access.object) + "[" +
                          access.trait_name + "]'");
        return;
    }
    const auto* trait = access.resolved_trait_id.has_value() ? find_resolved_trait(*access.resolved_trait_id) : nullptr;
    if (trait != nullptr && !trait->is_state_slot() && find_field_in(trait->fields, fields.front()) == nullptr) {
        errors_.error(location, missing_field_message(access.trait_name, fields.front()));
    }
}

void SemanticAnalyzer::resolve_named_trait_access(TraitAccessExpr& access,
                                                  const SymbolId& entity,
                                                  const std::vector<std::string>& fields,
                                                  const SourceLocation& location,
                                                  NamedAccessContext context) {
    access.resolved_entity_id = entity;
    access.resolved_trait_id  = carried_trait(entity, access.trait_name);
    if (context != NamedAccessContext::Rule) {
        errors_.error(location, "named field access is only allowed in rules");
        return;
    }
    if (!access.resolved_trait_id.has_value()) {
        errors_.error(location, undeclared_trait_message(entity, access.trait_name));
        return;
    }
    check_trait_access_fields(access, fields, location, "named");
}

void SemanticAnalyzer::resolve_pair_trait_access(TraitAccessExpr& access,
                                                 const std::string& binding_name,
                                                 const PairBindingScope& binding,
                                                 const std::vector<std::string>& fields,
                                                 const SourceLocation& location) {
    access.pair_binding_index = binding.index;
    if (binding.relation.has_value()) {
        errors_.error(location,
                      "'" + binding_name + "' is a relation row; join a `" + access.trait_name + "` binding on `" +
                          binding_name + ".from` or `" + binding_name + ".to`");
        return;
    }
    if (const auto found = binding.trait_by_access_key.find(access.trait_name);
        found != binding.trait_by_access_key.end()) {
        access.resolved_trait_id = found->second;
    } else if (const auto trait = try_resolve_trait_ref_to_symbol(access.trait_name);
               trait.has_value() && std::ranges::contains(binding.trait_by_access_key | std::views::values, *trait)) {
        access.resolved_trait_id = trait;
    }
    if (access.resolved_trait_id.has_value()) {
        check_trait_access_fields(access, fields, location, "pair");
        return;
    }
    if (find_pair_alias(*access_pair_scope_, access.trait_name).has_value()) {
        errors_.error(location,
                      "'" + access.trait_name + "' is an alias; use '" + with_fields(access.trait_name, fields) + "'");
        return;
    }
    const auto trait = try_resolve_trait_or_slot_ref(access.trait_name);
    const bool excluded = trait.has_value() && std::ranges::contains(binding.excluded, *trait);
    errors_.error(location,
                  "pair binding '" + binding_name + (excluded ? "' excludes trait '" : "' does not select trait '") +
                      access.trait_name + "'");
}

void SemanticAnalyzer::resolve_trait_access(TraitAccessExpr& access,
                                            const std::vector<std::string>& fields,
                                            const SourceLocation& location,
                                            const std::unordered_set<std::string>& shadowed,
                                            NamedAccessContext context) {
    for (auto& key : access.cell_keys) {
        resolve_named_access_expr(*key, shadowed, context);
    }
    if (access.cell && context != NamedAccessContext::Rule) {
        errors_.error(location, "cells are read and written only in rules");
        return;
    }
    if (resolve_cell_short_form(access, location, shadowed, context) || resolve_self_cell_access(access)) {
        return;
    }
    const auto* ident = std::get_if<IdentExpr>(&access.object->expr);
    if (ident != nullptr && access_pair_scope_ != nullptr) {
        if (const auto binding = access_pair_scope_->find(ident->name); binding != access_pair_scope_->end()) {
            resolve_pair_trait_access(access, ident->name, binding->second, fields, location);
            return;
        }
    }
    if (const auto chain = callee_chain_segments(*access.object); chain.has_value()) {
        const auto root = shadowed.contains(chain->front()) ? std::nullopt : find_named_entity_root(*chain);
        if (root.has_value() && root->second == chain->size()) {
            resolve_named_trait_access(access, root->first, fields, location, context);
            return;
        }
    }
    resolve_named_access_expr(*access.object, shadowed, context);
}

std::unique_ptr<ExprNode> SemanticAnalyzer::renamed_trait_access(const std::vector<std::string>& chain,
                                                                 std::size_t base_end,
                                                                 std::size_t trait_end,
                                                                 const SourceLocation& location) {
    const auto trait  = join_segments(chain, base_end, trait_end);
    const auto fields = segments_after(chain, trait_end);
    errors_.error(location,
                  "trait access needs brackets: use '" +
                      with_fields(join_segments(chain, 0, base_end) + "[" + trait + "]", fields) + "'");
    return make_trait_access_expr(make_dotted_expr(chain, base_end, location), trait, fields, location);
}

std::unique_ptr<ExprNode> SemanticAnalyzer::dotted_pair_access(const std::vector<std::string>& chain,
                                                               const PairBindingScope& binding,
                                                               const SourceLocation& location) {
    for (std::size_t length = 2; length >= 1; --length) {
        if (1 + length <= chain.size() && binding.trait_by_access_key.contains(join_segments(chain, 1, 1 + length))) {
            return renamed_trait_access(chain, 1, 1 + length, location);
        }
    }
    const auto alias = binding.trait_by_alias.find(chain[1]);
    if (alias == binding.trait_by_alias.end()) {
        return nullptr;
    }
    const auto fields = segments_after(chain, 2);
    errors_.error(location, "aliases are written bare: use '" + with_fields(chain[1], fields) + "'");
    return make_trait_access_expr(make_dotted_expr(chain, 1, location), alias->second, fields, location);
}

std::unique_ptr<ExprNode> SemanticAnalyzer::dotted_named_access(const std::vector<std::string>& chain,
                                                                std::size_t entity_segments,
                                                                const SourceLocation& location) {
    for (std::size_t length = 2; length >= 1; --length) {
        const auto trait_end = entity_segments + length;
        if (trait_end <= chain.size() &&
            try_resolve_trait_ref_to_symbol(join_segments(chain, entity_segments, trait_end)).has_value()) {
            return renamed_trait_access(chain, entity_segments, trait_end, location);
        }
    }
    const auto entity = join_segments(chain, 0, entity_segments);
    errors_.error(location,
                  "entity '" + entity + "' has no member '" + chain[entity_segments] + "'; trait access is written '" +
                      entity + "[Trait].field'");
    return nullptr;
}

std::unique_ptr<ExprNode> SemanticAnalyzer::dotted_trait_access(const std::vector<std::string>& chain,
                                                                const SourceLocation& location,
                                                                const std::unordered_set<std::string>& shadowed) {
    const auto& root = chain.front();
    if (access_pair_scope_ != nullptr) {
        if (const auto binding = access_pair_scope_->find(root); binding != access_pair_scope_->end()) {
            return dotted_pair_access(chain, binding->second, location);
        }
        const auto alias = shadowed.contains(root) ? std::nullopt : find_pair_alias(*access_pair_scope_, root);
        if (alias.has_value()) {
            return make_trait_access_expr(
                make_dotted_expr({alias->first}, 1, location), alias->second, segments_after(chain, 1), location);
        }
    }
    if (shadowed.contains(root)) {
        return nullptr;
    }
    const auto entity = find_named_entity_root(chain);
    if (!entity.has_value() || entity->second >= chain.size()) {
        return nullptr;
    }
    return dotted_named_access(chain, entity->second, location);
}

bool SemanticAnalyzer::resolve_named_access_chain(MemberExpr& member,
                                                  const std::unordered_set<std::string>& shadowed,
                                                  NamedAccessContext context) {
    const auto chain = member_chain_segments(member);
    if (!chain.has_value() || shadowed.contains(chain->front())) {
        return false;
    }
    const auto root = find_named_entity_root(*chain);
    if (!root.has_value() || root->second != chain->size()) {
        return false;
    }
    if (context != NamedAccessContext::Elsewhere) {
        member.resolved_entity_id = root->first;
    }
    return true;
}

void SemanticAnalyzer::resolve_named_ident(IdentExpr& e,
                                           const std::unordered_set<std::string>& shadowed,
                                           NamedAccessContext context) {
    if (e.template_slot.has_value() || shadowed.contains(e.name)) {
        return;
    }
    if (resolve_const_ident(e) || resolve_input_ident(e)) {
        return;
    }
    if (entity_names_.contains(e.name) && context != NamedAccessContext::Elsewhere) {
        e.resolved_entity_id = make_symbol_id(SymbolKind::Entity, current_module_id_, e.name);
    } else if (template_names_.contains(e.name) && context == NamedAccessContext::Rule) {
        errors_.error(e.location, "template '" + e.name + "' is not an entity_id value; spawn it instead");
    }
}

template <typename E>
void SemanticAnalyzer::resolve_named_expression(E& e,
                                                const std::unordered_set<std::string>& shadowed,
                                                NamedAccessContext context) {
    const auto walk = [&](ExprNode& child) { resolve_named_access_expr(child, shadowed, context); };
    if constexpr (std::is_same_v<E, IdentExpr>) {
        resolve_named_ident(e, shadowed, context);
    } else if constexpr (std::is_same_v<E, MemberExpr>) {
        if (resolve_const_member(e, shadowed) || resolve_input_member(e, shadowed) || resolve_phase_dt(e, shadowed)) {
            return;
        }
        if (!resolve_named_access_chain(e, shadowed, context)) {
            walk(*e.object);
        }
    } else if constexpr (std::is_same_v<E, UnaryExpr>) {
        walk(*e.operand);
    } else if constexpr (std::is_same_v<E, BinaryExpr>) {
        walk(*e.left);
        walk(*e.right);
    } else if constexpr (std::is_same_v<E, CallExpr>) {
        if (!std::holds_alternative<IdentExpr>(e.callee->expr)) {
            walk(*e.callee);
        }
        const bool older = is_older_call(e);
        if (older) {
            check_older_arguments(e);
        }
        for (auto& arg : e.args) {
            if (!older) {
                rewrite_pair_alias_argument(*arg, shadowed);
            }
            whole_access_argument_ = std::get_if<TraitAccessExpr>(&arg->expr);
            walk(*arg);
            whole_access_argument_ = nullptr;
        }
    } else if constexpr (std::is_same_v<E, MatchExpr>) {
        walk(*e.subject);
        for (auto& arm : e.arms) {
            walk(*arm.pattern);
            walk(*arm.body);
        }
    } else if constexpr (std::is_same_v<E, IfExpr>) {
        walk(*e.condition);
        walk(*e.then_expr);
        walk(*e.else_expr);
    } else if constexpr (std::is_same_v<E, ListExpr>) {
        std::ranges::for_each(e.elements, [&](auto& element) { walk(*element); });
    } else if constexpr (std::is_same_v<E, SpawnExpr>) {
        std::ranges::for_each(e.arguments.values, [&](FieldAssignment& argument) { walk(*argument.value); });
        resolve_named_access_entries(e.overrides, shadowed, context);
        resolve_named_access_overrides(e.child_overrides, shadowed, context);
    } else if constexpr (std::is_same_v<E, QueryCallExpr>) {
        std::ranges::for_each(e.named_args, [&](FieldAssignment& argument) { walk(*argument.value); });
    } else if constexpr (std::is_same_v<E, RelationTestExpr>) {
        for_each_relation_end(e, walk);
    }
}

void SemanticAnalyzer::check_older_arguments(const CallExpr& call) {
    if (call.args.size() != 2) {
        errors_.error(call.location, "`older` takes two arguments, the bindings of a pair rule");
        return;
    }
    for (const auto& argument : call.args) {
        if (pair_entity_binding(access_pair_scope_, *argument) == nullptr) {
            errors_.error(argument->location,
                          "`" + expression_spelling(*argument, "the argument") +
                              "` is not a binding of a `pairs:` rule; `older` compares only the two bindings, because "
                              "no other entity is sure to be alive");
            return;
        }
    }
    if (pair_entity_binding(access_pair_scope_, *call.args[0]) == pair_entity_binding(access_pair_scope_, *call.args[1])) {
        errors_.error(call.location, "`older` needs two different bindings; no entity is older than itself");
    }
}

// A bare pair alias passed to a func names its binding's trait: `mb` becomes `mover[Body]`.
void SemanticAnalyzer::rewrite_pair_alias_argument(ExprNode& arg, const std::unordered_set<std::string>& shadowed) const {
    const auto* ident = std::get_if<IdentExpr>(&arg.expr);
    if (ident == nullptr || access_pair_scope_ == nullptr || shadowed.contains(ident->name)) {
        return;
    }
    const auto alias = find_pair_alias(*access_pair_scope_, ident->name);
    if (!alias.has_value()) {
        return;
    }
    const auto location = arg.location;
    arg = std::move(*make_trait_access_expr(make_dotted_expr({alias->first}, 1, location), alias->second, {}, location));
}

void SemanticAnalyzer::resolve_named_access_expr(ExprNode& expr,
                                                 const std::unordered_set<std::string>& shadowed,
                                                 NamedAccessContext context) {
    if (const auto* member = std::get_if<MemberExpr>(&expr.expr)) {
        if (const auto chain = member_chain_segments(*member); chain.has_value()) {
            if (auto rewritten = dotted_trait_access(*chain, expr.location, shadowed); rewritten != nullptr) {
                expr = std::move(*rewritten);
            }
        }
    }
    if (auto path = trait_field_path(expr); path.has_value()) {
        resolve_trait_access(*path->first, path->second, expr.location, shadowed, context);
        return;
    }
    std::visit([&](auto& e) { this->resolve_named_expression(e, shadowed, context); }, expr.expr);
}

void SemanticAnalyzer::resolve_named_access_entries(std::vector<ArchetypeTraitEntry>& entries,
                                                    const std::unordered_set<std::string>& shadowed,
                                                    NamedAccessContext context) {
    for (auto& entry : entries) {
        for (auto& assignment : entry.assignments) {
            if (assignment.value != nullptr) {
                resolve_named_access_expr(*assignment.value, shadowed, context);
            }
        }
    }
}

void SemanticAnalyzer::resolve_named_access_overrides(std::vector<ChildOverrideNode>& overrides,
                                                      const std::unordered_set<std::string>& shadowed,
                                                      NamedAccessContext context) {
    for (auto& override_node : overrides) {
        resolve_named_access_entries(override_node.traits, shadowed, context);
        resolve_named_access_overrides(override_node.children, shadowed, context);
    }
}

void SemanticAnalyzer::resolve_named_access_children(std::vector<ChildArchetypeNode>& children,
                                                     const std::unordered_set<std::string>& shadowed) {
    for (auto& child : children) {
        resolve_named_access_entries(child.traits, shadowed, NamedAccessContext::Archetype);
        resolve_named_access_children(child.children, shadowed);
        resolve_named_access_overrides(child.child_overrides, shadowed, NamedAccessContext::Archetype);
    }
}

void SemanticAnalyzer::resolve_named_assignment(VarAssign& s,
                                                const std::unordered_set<std::string>& shadowed,
                                                NamedAccessContext context) {
    if (s.target == nullptr && !s.path.empty()) {
        std::vector<std::string> chain{s.name};
        chain.insert(chain.end(), s.path.begin(), s.path.end());
        s.target = dotted_trait_access(chain, s.location, shadowed);
    }
    if (s.target == nullptr) {
        return;
    }
    resolve_named_access_expr(*s.target, shadowed, context);
    const auto path = trait_field_path(std::as_const(*s.target));
    if (!path.has_value()) {
        return;
    }
    const auto base = dotted_segments(dotted_name_of(*path->first->object));
    s.name          = base.front();
    s.path          = path->second;
}

void SemanticAnalyzer::resolve_named_block(std::vector<std::unique_ptr<StmtNode>>& body,
                                           const std::unordered_set<std::string>& shadowed,
                                           NamedAccessContext context,
                                           const std::string* bound) {
    auto inner = shadowed;
    if (bound != nullptr) {
        inner.insert(*bound);
        inner.insert(local_shadow_key(*bound));
    }
    resolve_named_access_stmts(body, std::move(inner), context);
}

void SemanticAnalyzer::resolve_named_match(MatchStmt& s,
                                           std::unordered_set<std::string>& shadowed,
                                           NamedAccessContext context) {
    const auto walk = [&](const std::unique_ptr<ExprNode>& expression) {
        if (expression != nullptr) {
            resolve_named_access_expr(*expression, shadowed, context);
        }
    };
    walk(s.subject);
    for (auto& arm : s.arms) {
        if (!arm.resolved_trait_id.has_value()) {
            walk(arm.pattern);
        }
        resolve_named_block(arm.body, shadowed, context, arm.alias.has_value() ? &*arm.alias : nullptr);
    }
}

template <typename S>
void SemanticAnalyzer::resolve_named_statement(S& s,
                                               std::unordered_set<std::string>& shadowed,
                                               NamedAccessContext context) {
    const auto walk = [&](const std::unique_ptr<ExprNode>& expr) {
        if (expr != nullptr) {
            resolve_named_access_expr(*expr, shadowed, context);
        }
    };
    const auto walk_optional = [&](const std::optional<std::unique_ptr<ExprNode>>& expr) {
        if (expr.has_value()) {
            walk(*expr);
        }
    };
    const auto walk_fields = [&](std::vector<FieldAssignment>& fields) {
        std::ranges::for_each(fields, [&](const FieldAssignment& field) { walk(field.value); });
    };
    const auto walk_block = [&](std::vector<std::unique_ptr<StmtNode>>& body, const std::string* bound) {
        resolve_named_block(body, shadowed, context, bound);
    };
    if constexpr (std::is_same_v<S, LetStmt>) {
        walk(s.value);
        shadowed.insert(s.name);
        shadowed.insert(local_shadow_key(s.name));
    } else if constexpr (std::is_same_v<S, VarAssign>) {
        walk(s.value);
        resolve_named_assignment(s, shadowed, context);
    } else if constexpr (std::is_same_v<S, EmitStmt>) {
        walk_optional(s.target);
        walk_fields(s.payload);
    } else if constexpr (std::is_same_v<S, SpawnStmt>) {
        walk_fields(s.arguments.values);
        resolve_named_access_entries(s.overrides, shadowed, context);
        resolve_named_access_overrides(s.child_overrides, shadowed, context);
    } else if constexpr (std::is_same_v<S, DestroyStmt> || std::is_same_v<S, RemoveTraitStmt>) {
        walk_optional(s.target_expr);
    } else if constexpr (std::is_same_v<S, AddTraitStmt> || std::is_same_v<S, ProjectTraitStmt>) {
        walk_fields(s.args);
        walk_optional(s.target_expr);
    } else if constexpr (std::is_same_v<S, SetTraitStmt>) {
        walk_fields(s.args);
        walk(s.target_expr);
    } else if constexpr (std::is_same_v<S, ReturnStmt>) {
        walk_optional(s.value);
    } else if constexpr (std::is_same_v<S, ExprStmt>) {
        walk(s.expr);
    } else if constexpr (std::is_same_v<S, IfStmt>) {
        walk(s.condition);
        walk_block(s.then_body, nullptr);
        for (auto& branch : s.else_if_branches) {
            walk(branch.condition);
            walk_block(branch.body, nullptr);
        }
        walk_block(s.else_body, nullptr);
    } else if constexpr (std::is_same_v<S, ForeachStmt>) {
        walk(s.iterable);
        walk_block(s.body, &s.var_name);
    } else if constexpr (std::is_same_v<S, MatchStmt>) {
        resolve_named_match(s, shadowed, context);
    } else if constexpr (std::is_same_v<S, AddRelationStmt> || std::is_same_v<S, RemoveRelationStmt>) {
        walk(s.from);
        walk(s.to);
        if constexpr (std::is_same_v<S, AddRelationStmt>) {
            walk_fields(s.args);
        }
    }
}

void SemanticAnalyzer::resolve_named_access_stmts(std::vector<std::unique_ptr<StmtNode>>& stmts,
                                                  std::unordered_set<std::string> shadowed,
                                                  NamedAccessContext context) {
    for (auto& stmt : stmts) {
        std::visit([&](auto& s) { this->resolve_named_statement(s, shadowed, context); }, stmt->stmt);
    }
}

struct SemanticAnalyzer::ExternalContractValidator {
    SemanticAnalyzer* analyzer = nullptr;
    ExternRuleNode* rule;
    std::unordered_map<std::string, SymbolId> aliases;
    std::unordered_set<SymbolId> selected_traits;

    static bool valid_effect_domain(const std::string& domain) {
        if (domain.empty() || domain.front() == '.' || domain.back() == '.') {
            return false;
        }
        bool at_segment_start = true;
        for (const unsigned char ch : domain) {
            if (ch == '.') {
                if (at_segment_start) {
                    return false;
                }
                at_segment_start = true;
                continue;
            }
            if (at_segment_start ? std::isalpha(ch) == 0 && ch != '_' : std::isalnum(ch) == 0 && ch != '_') {
                return false;
            }
            at_segment_start = false;
        }
        return !at_segment_start;
    }

    void add_filter_aliases(const FilterClause& clause) {
        for (const auto& entry : clause.entries) {
            auto symbol = entry.resolved_trait_id.has_value()
                              ? entry.resolved_trait_id
                              : analyzer->try_resolve_trait_ref_to_symbol(entry.qualified_name);
            if (!symbol.has_value()) {
                continue;
            }
            const auto dot = entry.qualified_name.rfind('.');
            aliases[dot == std::string::npos ? entry.qualified_name : entry.qualified_name.substr(dot + 1)] = *symbol;
            if (entry.alias.has_value()) {
                aliases[*entry.alias] = *symbol;
            }
        }
        for (const auto& name : clause.trait_names) {
            if (auto symbol = analyzer->try_resolve_trait_ref_to_symbol(name); symbol.has_value()) {
                aliases[name] = *symbol;
            }
        }
    }

    void collect_selected_traits() {
        for (const auto& entry : rule->filter.entries) {
            const auto symbol = entry.resolved_trait_id.has_value()
                                    ? entry.resolved_trait_id
                                    : analyzer->try_resolve_trait_ref_to_symbol(entry.qualified_name);
            if (symbol.has_value()) {
                selected_traits.insert(*symbol);
            }
        }
        for (const auto& name : rule->filter.trait_names) {
            if (const auto symbol = analyzer->try_resolve_trait_ref_to_symbol(name); symbol.has_value()) {
                selected_traits.insert(*symbol);
            }
        }
    }

    void resolve_traits(const std::vector<LocatedName>& entries,
                        std::vector<SymbolId>& output,
                        const char* clause,
                        bool must_be_selected = false) {
        std::unordered_set<SymbolId> seen;
        for (const auto& entry : entries) {
            std::optional<SymbolId> symbol;
            if (const auto alias = aliases.find(entry.spelling); alias != aliases.end()) {
                symbol = alias->second;
            } else {
                symbol = analyzer->try_resolve_trait_ref_to_symbol(entry.spelling);
            }
            if (!symbol.has_value()) {
                symbol = analyzer->try_resolve_ref_of_kind(entry.spelling, {SymbolKind::Relation});
                if (symbol.has_value() && std::string_view(clause) != "reads") {
                    analyzer->errors_.error(entry.location,
                                            "extern rule '" + rule->name + "' may only read relations; '" +
                                                entry.spelling + "' is under '" + clause + ":'");
                    continue;
                }
            }
            if (!symbol.has_value()) {
                analyzer->errors_.error(entry.location,
                                        "unknown " + std::string(clause) + " contract entry '" + entry.spelling +
                                            "' in extern rule '" + rule->name + "'");
                continue;
            }
            if (!seen.insert(*symbol).second) {
                analyzer->errors_.error(
                    entry.location,
                    "duplicate " + std::string(clause) + " contract entry '" + make_canonical_id(*symbol) + "'");
                continue;
            }
            if (must_be_selected && !selected_traits.contains(*symbol)) {
                analyzer->errors_.error(entry.location,
                                        std::string(clause) + " contract entry '" + make_canonical_id(*symbol) +
                                            "' must be selected by extern rule '" + rule->name + "' filter");
                continue;
            }
            output.push_back(*symbol);
        }
    }

    void resolve_emits(ExternHandlerNode& handler) const {
        std::unordered_set<SymbolId> emitted;
        for (const auto& entry : handler.emits) {
            auto symbol = analyzer->try_resolve_event_ref_to_symbol(entry.spelling);
            if (!symbol.has_value()) {
                analyzer->errors_.error(entry.location, "unknown emits contract event '" + entry.spelling + "'");
                continue;
            }
            if (!emitted.insert(*symbol).second) {
                analyzer->errors_.error(entry.location,
                                        "duplicate emits contract entry '" + make_canonical_id(*symbol) + "'");
                continue;
            }
            handler.resolved_emits.push_back(*symbol);
        }
    }

    void resolve_commands(ExternHandlerNode& handler) const {
        std::unordered_set<std::string> commands;
        for (auto& command : handler.commands) {
            std::optional<SymbolId> target;
            if (command.kind == HandlerCommandKind::Destroy) {
                if (command.target.has_value()) {
                    analyzer->errors_.error(command.location, "destroy command must not name a target");
                }
            } else if (!command.target.has_value()) {
                analyzer->errors_.error(
                    command.location,
                    std::string(handler_command_kind_name(command.kind)) + " command requires a target");
            } else if (command.kind == HandlerCommandKind::Spawn) {
                target = analyzer->try_resolve_ref_of_kind(command.target->spelling, {SymbolKind::Template});
                if (!target.has_value()) {
                    analyzer->errors_.error(
                        command.target->location,
                        "spawn command target '" + command.target->spelling + "' is not a template");
                }
            } else {
                target = analyzer->try_resolve_trait_ref_to_symbol(command.target->spelling);
                if (!target.has_value()) {
                    analyzer->errors_.error(command.target->location,
                                            std::string(handler_command_kind_name(command.kind)) + " command target '" +
                                                command.target->spelling + "' is not a trait");
                }
            }
            command.resolved_target_id = target;
            const auto key             = std::string(handler_command_kind_name(command.kind)) +
                                         (target.has_value() ? ":" + make_canonical_id(*target) : "");
            if (!commands.insert(key).second) {
                analyzer->errors_.error(command.location, "duplicate commands contract entry '" + key + "'");
            }
        }
    }

    void resolve_effects(ExternHandlerNode& handler) const {
        std::unordered_set<std::string> effects;
        for (const auto& entry : handler.effects) {
            if (!valid_effect_domain(entry.spelling)) {
                analyzer->errors_.error(entry.location, "invalid effect domain '" + entry.spelling + "'");
                continue;
            }
            if (!effects.insert(entry.spelling).second) {
                analyzer->errors_.error(entry.location, "duplicate effects contract entry '" + entry.spelling + "'");
                continue;
            }
            handler.resolved_effects.push_back(entry.spelling);
        }
    }

    void validate_handler(ExternHandlerNode& handler) {
        handler.resolved_reads.clear();
        handler.resolved_writes.clear();
        handler.resolved_projects.clear();
        handler.resolved_emits.clear();
        handler.resolved_effects.clear();

        resolve_traits(handler.reads, handler.resolved_reads, "reads");
        resolve_traits(handler.writes, handler.resolved_writes, "writes");
        resolve_traits(handler.projects, handler.resolved_projects, "projects", true);

        const std::unordered_set<SymbolId> durable_writes(handler.resolved_writes.begin(),
                                                          handler.resolved_writes.end());
        for (const auto& projected : handler.resolved_projects) {
            if (durable_writes.contains(projected)) {
                analyzer->errors_.error(handler.location,
                                        "trait '" + make_canonical_id(projected) +
                                            "' cannot be both a writes and projects contract entry in extern rule '" +
                                            rule->name + "'");
            }
        }

        resolve_emits(handler);
        resolve_commands(handler);
        resolve_effects(handler);
        reject_hierarchy_writes(handler);
    }

    // Only a checked `add Parent` command keeps the hierarchy a forest.
    void reject_hierarchy_writes(const ExternHandlerNode& handler) const {
        const auto reject = [&](const SourceLocation& location, std::string_view access, const SymbolId& trait) {
            analyzer->errors_.error(location,
                                    "extern rule '" + rule->name + "' handler 'on " + handler.trigger_name +
                                        "' can't " + std::string(access) + " '" + trait.local_name +
                                        "'; the hierarchy changes only at commit, so use an 'add " +
                                        trait.local_name + "' command");
        };
        for (const auto& trait : handler.resolved_writes) {
            if (is_hierarchy_trait(trait)) {
                reject(handler.location, "write", trait);
            }
        }
        for (const auto& command : handler.commands) {
            if (command.kind == HandlerCommandKind::Set && command.resolved_target_id.has_value() &&
                is_hierarchy_trait(*command.resolved_target_id)) {
                reject(command.location, "set", *command.resolved_target_id);
            }
        }
    }
};

void SemanticAnalyzer::validate_external_handler_contracts(ProgramNode& program) {
    for (auto& declaration : program.declarations) {
        auto* rule = std::get_if<ExternRuleNode>(&declaration);
        if (rule == nullptr) {
            continue;
        }
        if (rule->handlers.empty()) {
            errors_.error(rule->location,
                          "extern rule '" + rule->name + "' requires at least one external handler contract");
            continue;
        }
        ExternalContractValidator validator{.analyzer = this, .rule = rule, .aliases = {}, .selected_traits = {}};
        validator.add_filter_aliases(rule->filter);
        validator.add_filter_aliases(rule->exclude);
        validator.collect_selected_traits();
        for (auto& handler : rule->handlers) {
            validator.validate_handler(handler);
        }
    }
}

// ── Phase 3f: Event Usage Validation ────────────────────────────────────────

namespace {

bool block_always_returns(const std::vector<std::unique_ptr<StmtNode>>& stmts) {
    return holds_on_every_path(stmts, [](const StmtNode& stmt) { return std::holds_alternative<ReturnStmt>(stmt.stmt); });
}

}  // namespace

void SemanticAnalyzer::validate_event_usage(  // NOLINT(readability-function-cognitive-complexity)
    ProgramNode& program) {
    for (auto& decl : program.declarations) {
        if (const auto* func = std::get_if<FuncNode>(&decl); func != nullptr && !func->is_extern) {
            std::unordered_map<std::string, TypeInfo> params;
            if (const auto resolved = result_.funcs.find(func->name); resolved != result_.funcs.end()) {
                for (const auto& param : resolved->second.params) {
                    params[param.name] = param.type;
                }
            }
            validate_event_stmts(func->body, {}, params, nullptr, "");
            if (func->return_type.has_value() && !block_always_returns(func->body)) {
                errors_.error(func->location, "func '" + func->name + "' does not return a value on every path");
            }
        }
        if (auto* rule = std::get_if<ExternRuleNode>(&decl)) {
            for (const auto& handler : rule->handlers) {
                for (const auto& emitted : handler.emits) {
                    const auto symbol = try_resolve_event_ref_to_symbol(emitted.spelling);
                    if (symbol.has_value() && is_external_event(*symbol)) {
                        errors_.error(
                            emitted.location,
                            "external event '" + make_canonical_id(*symbol) + "' can only be emitted by the runtime");
                    }
                }
            }
        }
        if (auto* rule = std::get_if<RuleNode>(&decl)) {
            // Build set of filter-bound names (trait names and their aliases) for alias conflict check
            std::unordered_set<std::string> filter_bound;
            for (const auto& entry : rule->filter.entries) {
                auto dot    = entry.qualified_name.rfind('.');
                auto simple = (dot != std::string::npos) ? entry.qualified_name.substr(dot + 1) : entry.qualified_name;
                filter_bound.insert(simple);
                if (entry.alias.has_value()) {
                    filter_bound.insert(*entry.alias);
                }
            }
            for (const auto& t : rule->filter.trait_names) {
                filter_bound.insert(t);
            }

            PairScope pair_scope = rule_scope(*rule).value_or(PairScope{});
            if (rule->rows.has_value()) {
                filter_bound.insert(rule->rows->alias);
            }
            if (rule->pairs.has_value()) {
                for (const auto& binding : rule->pairs->bindings) {
                    filter_bound.insert(binding.name);
                    for (const auto& entry : binding.traits) {
                        if (entry.alias.has_value()) {
                            filter_bound.insert(*entry.alias);
                        }
                    }
                }
            }
            const PairScope* pair_scope_ptr =
                rule->pairs.has_value() || rule->rows.has_value() ? &pair_scope : nullptr;
            // A reduced handler runs once per group (or once in total), so it
            // has no implicit entity, only the retained binding and aggregates.
            const bool reduced = rule->reduce.has_value();
            if (reduced) {
                pair_scope     = build_reduced_handler_scope(*rule);
                pair_scope_ptr = rule->cells.has_value() && rule->reduce->per_binding.has_value() ? nullptr : &pair_scope;
            }
            const auto aggregates = reducer_locals(*rule);
            link_rule_            = rule;

            for (auto& handler : rule->handlers) {
                auto filter_bindings =
                    reduced ? retained_cell_bindings(*rule) : build_filter_bindings(rule->filter);

                const bool event_trigger =
                    handler.resolved_trigger.has_value() && handler.resolved_trigger->kind == HandlerTriggerKind::Event;
                const bool phase_trigger =
                    handler.resolved_trigger.has_value() && handler.resolved_trigger->kind == HandlerTriggerKind::Phase;
                const bool render_stage_trigger = handler.resolved_trigger.has_value() &&
                                                  handler.resolved_trigger->kind == HandlerTriggerKind::RenderStage;
                const bool lifecycle_trigger = handler.has_lifecycle_trigger();
                if (handler.trigger_form == HandlerTriggerForm::Lost && !lifecycle_trigger) {
                    errors_.error(handler.trigger_location, "'" + handler.event_name + "' is not a link field");
                } else if (handler.trigger_form != HandlerTriggerForm::Event && !lifecycle_trigger) {
                    errors_.error(handler.trigger_location, "unknown trait '" + handler.event_name + "'");
                } else if (!event_trigger && !phase_trigger && !render_stage_trigger && !lifecycle_trigger) {
                    diagnose_unresolved_handler_trigger("rule '" + rule->name + "'", handler.event_name, handler.location);
                }
                if (const auto lost = lost_link_of(handler);
                    lost.has_value() && !resolves_on_every_path(handler.body, *lost)) {
                    errors_.error(handler.trigger_location,
                                  "`on lost " + handler.event_name +
                                      "` may finish without resolving the link; on every path swap the variant, "
                                      "give a new target with `add`, remove the holder trait, or `destroy`");
                }
                if (lifecycle_trigger && rule->pairs.has_value()) {
                    errors_.error(handler.trigger_location,
                                  handler.trigger_form == HandlerTriggerForm::Lost
                                      ? "`on lost` can't be used in a `pairs:` rule; it is delivered to the holder"
                                      : "lifecycle triggers are not allowed in pair rules");
                }
                // Task 3.4: Validate handler alias doesn't conflict with filter aliases in scope
                if (handler.alias.has_value() && filter_bound.contains(*handler.alias)) {
                    errors_.error(handler.location,
                                  "handler alias '" + *handler.alias + "' conflicts with filter alias '" +
                                      *handler.alias + "' already in scope");
                }

                std::optional<ResolvedStruct> phase_activation;
                // handler.event_name is the raw source spelling, which is
                // dotted/qualified for a cross-module trigger (e.g.
                // "pointer.Click") and would never match event_structs_'
                // simple-name keys — resolved_trigger's already-resolved
                // symbol carries the correct local_name regardless of how
                // the author wrote the reference (bare, aliased, or fully
                // qualified), the same way the phase_trigger branch below
                // already does for phase symbols.
                const ResolvedStruct* handler_event =
                    event_trigger ? find_resolved_event(handler.resolved_trigger->symbol.local_name) : nullptr;
                if (phase_trigger) {
                    const auto& phase_symbol = handler.resolved_trigger->symbol;
                    if (const auto* fields = find_phase_fields(phase_symbol); fields != nullptr) {
                        phase_activation.emplace();
                        phase_activation->name   = phase_symbol.local_name;
                        phase_activation->fields = *fields;
                        assign_canonical_identity(*phase_activation, phase_symbol);
                        handler_event = &*phase_activation;
                    }
                }
                if (render_stage_trigger) {
                    phase_activation = build_render_stage_activation_struct(handler.resolved_trigger->symbol);
                    handler_event    = phase_activation.has_value() ? &*phase_activation : nullptr;
                }
                std::unordered_map<std::string, TypeInfo> local_bindings;
                if (handler_event != nullptr) {
                    const auto symbol = resolved_decl_symbol(
                        *handler_event, SymbolKind::Event, current_module_name_, handler_event->name);
                    local_bindings[handler.event_name] =
                        make_resolved_user_type(TypeKind::Struct, symbol, handler_event->name);
                }
                if (handler.alias.has_value() && handler_event != nullptr) {
                    const auto symbol = resolved_decl_symbol(
                        *handler_event, SymbolKind::Event, current_module_name_, handler_event->name);
                    local_bindings[*handler.alias] =
                        make_resolved_user_type(TypeKind::Struct, symbol, handler_event->name);
                }
                bind_lifecycle_trigger_alias(handler, filter_bindings, local_bindings);
                if (lifecycle_trigger && pair_scope_ptr == nullptr) {
                    local_bindings.emplace("__self_context", make_entity_id_type());
                }
                local_bindings.insert(aggregates.begin(), aggregates.end());

                bare_field_traits_ = reduced ? std::vector<const ResolvedTrait*>{} : filter_trait_order(rule->filter);
                validate_event_stmts(
                    handler.body, filter_bindings, local_bindings, handler_event, rule->name, pair_scope_ptr);
                bare_field_traits_.clear();
            }
        }
    }
}

void SemanticAnalyzer::require_optional_entity_id_target(
    const std::optional<std::unique_ptr<ExprNode>>& target_expr,
    const SourceLocation& location,
    const std::string& wrong_type_message,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& locals,
    const ResolvedStruct* handler_event,
    const PairScope* pair_scope) {
    if (!target_expr.has_value()) {
        return;
    }
    require_entity_id_target(
        **target_expr, location, wrong_type_message, filter_bindings, locals, handler_event, pair_scope);
}

void SemanticAnalyzer::require_entity_id_target(
    const ExprNode& target_expr,
    const SourceLocation& location,
    const std::string& wrong_type_message,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& locals,
    const ResolvedStruct* handler_event,
    const PairScope* pair_scope) {
    auto t = infer_expr_type(target_expr, filter_bindings, locals, handler_event, pair_scope);
    if (t.kind != TypeKind::EntityId && t.kind != TypeKind::Unknown) {
        errors_.error(location, wrong_type_message);
    }
}

void SemanticAnalyzer::validate_trait_field_supply(
    const std::vector<ResolvedField>& fields,
    const std::vector<FieldAssignment>& args,
    const std::string& context_desc,
    const SourceLocation& required_field_location,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& locals,
    const ResolvedStruct* handler_event,
    const PairScope* pair_scope) {
    validate_trait_field_values(fields, args, context_desc, filter_bindings, locals, handler_event, pair_scope);
    for (const auto& field : fields) {
        const bool supplied = std::ranges::any_of(args, [&](const auto& arg) { return arg.name == field.name; });
        if (is_link_type(field.type) && !supplied) {
            errors_.error(required_field_location,
                          "link field '" + field.name + "' must be assigned in " + context_desc);
            break;
        }
        if (!field.has_default && !supplied) {
            errors_.error(required_field_location,
                          "required field '" + field.name + "' must be supplied in " + context_desc);
            break;
        }
    }
}

void SemanticAnalyzer::validate_trait_field_values(
    const std::vector<ResolvedField>& fields,
    const std::vector<FieldAssignment>& args,
    const std::string& context_desc,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& locals,
    const ResolvedStruct* handler_event,
    const PairScope* pair_scope) {
    std::unordered_map<std::string, const ResolvedField*> fields_by_name;
    for (const auto& field : fields) {
        fields_by_name[field.name] = &field;
    }

    for (const auto& arg : args) {
        auto it = fields_by_name.find(arg.name);
        if (it == fields_by_name.end()) {
            errors_.error(arg.location, "unknown field '" + arg.name + "' in " + context_desc);
            continue;
        }

        auto actual          = infer_expr_type(*arg.value, filter_bindings, locals, handler_event, pair_scope);
        const auto& expected = it->second->type;
        if (report_duration_mismatch(expected, actual, *arg.value, arg.location)) {
            continue;
        }
        if (actual.kind != TypeKind::Unknown && expected.kind != TypeKind::Unknown && actual.kind != expected.kind) {
            errors_.error(arg.location, "type mismatch for field '" + arg.name + "' in " + context_desc);
            continue;
        }
        if (is_link_type(expected) && actual.kind != TypeKind::Unknown &&
            !proves_link(*arg.value, *expected.symbol_id, actual, filter_bindings, pair_scope)) {
            report_unproven_link(arg.name, *expected.symbol_id, arg.location);
        }
    }
}

void SemanticAnalyzer::report_unproven_link(const std::string& field,
                                            const SymbolId& target,
                                            const SourceLocation& location) const {
    const auto trait = "'" + target.local_name + "'";
    errors_.error(location,
                  "link field '" + field + "' needs a value that carries " + trait +
                      "; join the target in `pairs:` with " + trait +
                      " required, or use `self`, a named entity or another link to " + trait);
}

void SemanticAnalyzer::validate_archetype_link_entries(const std::vector<ArchetypeTraitEntry>& entries,
                                                       const std::string& context_desc,
                                                       const std::unordered_set<SymbolId>& inherited) {
    for (const auto& entry : entries) {
        const auto* trait = find_resolved_trait(entry.resolved_trait_id, entry.trait_name);
        if (trait == nullptr) {
            continue;
        }
        for (const auto& field : trait->fields) {
            if (!is_link_type(field.type)) {
                continue;
            }
            const auto& target = *field.type.symbol_id;
            const auto assigned =
                std::ranges::find(entry.assignments, field.name, &FieldAssignment::name);
            if (assigned == entry.assignments.end()) {
                if (!trait->symbol_id.has_value() || !inherited.contains(*trait->symbol_id)) {
                    errors_.error(entry.location,
                                  "link field '" + field.name + "' must be assigned in " + context_desc);
                }
                continue;
            }
            const auto* ident = std::get_if<IdentExpr>(&assigned->value->expr);
            const bool slot   = ident != nullptr && ident->template_slot.has_value() &&
                              is_link_type(ident->template_type) && *ident->template_type.symbol_id == target;
            if (!slot && !proves_link(*assigned->value, target, make_unknown_type(), {}, nullptr)) {
                report_unproven_link(field.name, target, assigned->location);
            }
        }
    }
}

void SemanticAnalyzer::validate_archetype_links(const ProgramNode& program) {
    const auto symbols_of = [](const std::vector<ArchetypeTraitEntry>& entries) {
        std::unordered_set<SymbolId> symbols;
        for (const auto& entry : entries) {
            if (entry.resolved_trait_id.has_value()) {
                symbols.insert(*entry.resolved_trait_id);
            }
        }
        return symbols;
    };
    const auto check_children = [&](this auto&& self,
                                    const std::vector<ChildArchetypeNode>& children,
                                    const std::string& owner) -> void {
        for (const auto& child : children) {
            const auto desc = "child '" + child.role + "' of " + owner;
            validate_archetype_link_entries(child.traits, desc, child.template_ref.has_value() ? symbols_of(child.traits)
                                                                                               : std::unordered_set<SymbolId>{});
            self(child.children, desc);
        }
    };
    for (const auto& decl : program.declarations) {
        if (const auto* entity = std::get_if<EntityNode>(&decl)) {
            const auto desc = "entity '" + entity->name + "'";
            validate_archetype_link_entries(entity->traits, desc, {});
            check_children(entity->children, desc);
        } else if (const auto* tmpl = std::get_if<TemplateNode>(&decl)) {
            const auto desc = "template '" + tmpl->name + "'";
            validate_archetype_link_entries(tmpl->traits, desc, {});
            check_children(tmpl->children, desc);
        }
    }
}

bool SemanticAnalyzer::entity_carries(const SymbolId& entity, const SymbolId& trait) const {
    const auto* named = find_named_entity(entity);
    return named != nullptr && std::ranges::contains(named->traits, trait);
}

bool SemanticAnalyzer::proves_link(const ExprNode& value,
                                   const SymbolId& target,
                                   const TypeInfo& inferred,
                                   const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                   const PairScope* pair_scope) const {
    if (is_link_type(inferred) && *inferred.symbol_id == target) {
        return true;
    }
    const auto binding_requires = [&](const std::string& name) {
        if (pair_scope == nullptr) {
            return false;
        }
        const auto binding = pair_scope->find(name);
        return binding != pair_scope->end() &&
               std::ranges::contains(binding->second.trait_by_access_key | std::views::values, target);
    };
    if (std::holds_alternative<SelfExpr>(value.expr)) {
        return std::ranges::any_of(filter_bindings | std::views::values, [&](const ResolvedTrait* trait) {
            return trait != nullptr && trait->symbol_id == target;
        });
    }
    if (const auto* member = std::get_if<MemberExpr>(&value.expr)) {
        return member->resolved_entity_id.has_value() && entity_carries(*member->resolved_entity_id, target);
    }
    const auto* ident = std::get_if<IdentExpr>(&value.expr);
    if (ident == nullptr) {
        return false;
    }
    if (ident->resolved_entity_id.has_value()) {
        return entity_carries(*ident->resolved_entity_id, target);
    }
    if (binding_requires(ident->name)) {
        return true;
    }
    if (link_rule_ == nullptr || !link_rule_->reduce.has_value() || !link_rule_->pairs.has_value()) {
        return false;
    }
    const auto rule_binding_requires = [&](const std::string& name) {
        return std::ranges::any_of(link_rule_->pairs->bindings, [&](const PairBindingNode& binding) {
            return binding.name == name && std::ranges::any_of(binding.traits, [&](const FilterEntry& entry) {
                       return entry.resolved_trait_id == target;
                   });
        });
    };
    return std::ranges::any_of(link_rule_->reduce->reducers, [&](const ReducerDecl& reducer) {
        const auto* input = reducer.input == nullptr ? nullptr : std::get_if<IdentExpr>(&reducer.input->expr);
        return reducer.name == ident->name && reducer.kind == ReducerKind::Best && input != nullptr &&
               rule_binding_requires(input->name);
    });
}

void SemanticAnalyzer::validate_event_stmts(  // NOLINT(readability-function-cognitive-complexity) -- still 108 after
                                              // require_optional_entity_id_target/validate_trait_field_supply
                                              // extraction; not further in scope here
    const std::vector<std::unique_ptr<StmtNode>>& stmts,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& local_bindings,
    const ResolvedStruct* handler_event,
    const std::string& rule_name,
    const PairScope* pair_scope) {
    (void)rule_name;
    auto locals = local_bindings;
    std::unordered_set<std::string> declared_in_block;

    auto validate_emit = [this, &filter_bindings, &locals, handler_event, pair_scope](const EmitStmt& emit) {
        const auto event_symbol = emit.resolved_event_id.has_value() ? emit.resolved_event_id
                                                                     : try_resolve_event_ref_to_symbol(emit.event_name);
        if (!event_symbol.has_value()) {
            errors_.error(emit.location, "undeclared event '" + emit.event_name + "'");
            return;
        }
        if (is_external_event(*event_symbol)) {
            errors_.error(
                emit.location,
                "external event '" + make_canonical_id(*event_symbol) + "' can only be emitted by the runtime");
            return;
        }

        const auto* event = find_resolved_event(event_symbol->local_name);
        std::unordered_set<std::string> event_fields;
        if (event != nullptr) {
            for (const auto& field : event->fields) {
                event_fields.insert(field.name);
            }
        }

        for (const auto& field : emit.payload) {
            if (event != nullptr && !event_fields.contains(field.name)) {
                errors_.error(field.location,
                              "unknown event field '" + field.name + "' for event '" + emit.event_name + "'");
                continue;
            }
            if (event != nullptr) {
                (void)report_duration_mismatch(
                    find_field_type_in(event->fields, field.name),
                    infer_expr_type(*field.value, filter_bindings, locals, handler_event, pair_scope),
                    *field.value,
                    field.location);
            }
        }

        if (!emit.target.has_value()) {
            return;
        }

        auto target_type = infer_expr_type(**emit.target, filter_bindings, locals, handler_event, pair_scope);
        if (target_type.kind != TypeKind::EntityId && target_type.kind != TypeKind::Unknown) {
            errors_.error(emit.location, "emit target must be of type entity_id, got " + target_type.name);
        }
    };

    auto find_trait_or_report = [this](const std::optional<SymbolId>& resolved_trait_id,
                                       const std::string& trait_name,
                                       const SourceLocation& location) -> const ResolvedTrait* {
        const auto* trait = find_resolved_trait(resolved_trait_id, trait_name);
        if (trait != nullptr) {
            return trait;
        }
        const auto prev_errors = errors_.error_count();
        (void)resolve_trait_ref_to_canonical(trait_name, location);
        if (errors_.error_count() == prev_errors) {
            errors_.error(location, "undeclared trait '" + trait_name + "'");
        }
        return nullptr;
    };

    auto validate_add = [this, &find_trait_or_report, &filter_bindings, &locals, handler_event, pair_scope](
                            const AddTraitStmt& add) {
        const auto state_id = add.resolved_trait_id.has_value() ? std::nullopt : try_resolve_state_ref(add.trait_name);
        if (const auto* state = state_id.has_value() ? find_resolved_state(*state_id) : nullptr;
            state != nullptr && !state->variants.empty()) {
            errors_.error(add.location,
                          "`add` needs a variant of state '" + add.trait_name + "', such as '" + add.trait_name + "." +
                              state->variants.front().name + "'");
            return;
        }
        const auto* trait = find_trait_or_report(add.resolved_trait_id, add.trait_name, add.location);
        if (trait == nullptr) {
            return;
        }

        if (pair_scope != nullptr && !add.target_expr.has_value()) {
            errors_.error(add.location,
                          "pair handlers require an explicit target; use `add " + add.trait_name + " to <binding>`");
        }
        require_optional_entity_id_target(add.target_expr,
                                          add.location,
                                          "`to` target must be of type `entity_id`",
                                          filter_bindings,
                                          locals,
                                          handler_event,
                                          pair_scope);
        reject_cell_field_values(*trait, add.args);
        validate_trait_field_supply(trait->fields,
                                    add.args,
                                    "`add " + add.trait_name + "`",
                                    add.location,
                                    filter_bindings,
                                    locals,
                                    handler_event,
                                    pair_scope);
        if (trait->symbol_id.has_value() && is_hierarchy_trait(*trait->symbol_id) && adds_own_parent(add)) {
            errors_.error(add.location,
                          "`add " + add.trait_name +
                              "` names the same entity as target and parent; an entity can't be its own parent, "
                              "so this command never acts");
        }
    };

    auto validate_project =
        [this, &find_trait_or_report, &filter_bindings, &locals, handler_event, pair_scope](
            const ProjectTraitStmt& project) {
            const auto* trait = find_trait_or_report(project.resolved_trait_id, project.trait_name, project.location);
            if (trait == nullptr) {
            return;
        }
        if (trait->state.has_value()) {
            errors_.error(project.location, "state variant '" + project.trait_name + "' cannot be projected");
                return;
            }
            if (trait->is_single) {
                errors_.error(project.location, "single trait '" + project.trait_name + "' can't be projected");
                return;
            }
            if (trait->is_dimensioned()) {
                errors_.error(project.location,
                              "a dimensioned trait can't be projected: '" + project.trait_name + "' has cells");
                return;
            }

            for (const auto& field : trait->fields) {
                if (field.is_persist) {
                    errors_.error(project.location,
                                  "trait '" + project.trait_name + "' has persistent fields and cannot be projected");
                    break;
                }
            }

            if (pair_scope != nullptr && !project.target_expr.has_value()) {
                errors_.error(
                    project.location,
                    "pair handlers require an explicit target; use `project " + project.trait_name + " to <binding>`");
            }
            require_optional_entity_id_target(project.target_expr,
                                              project.location,
                                              "`project ... to` target must be of type `entity_id`",
                                              filter_bindings,
                                              locals,
                                              handler_event,
                                              pair_scope);
            validate_trait_field_supply(trait->fields,
                                        project.args,
                                        "`project " + project.trait_name + "`",
                                        project.location,
                                        filter_bindings,
                                        locals,
                                        handler_event,
                                        pair_scope);
        };

    auto validate_remove = [this, &find_trait_or_report, &filter_bindings, &locals, handler_event, pair_scope](
                               const RemoveTraitStmt& remove) {
        const auto* trait = find_trait_or_report(remove.resolved_trait_id, remove.trait_name, remove.location);
        if (trait != nullptr && trait->state.has_value() && !trait->is_state_slot()) {
            errors_.error(remove.location,
                          "a state variant cannot be removed; use `add` of another variant or `remove " +
                              remove.trait_name.substr(0, remove.trait_name.rfind('.')) + "`");
        }
        if (pair_scope != nullptr && !remove.target_expr.has_value()) {
            errors_.error(
                remove.location,
                "pair handlers require an explicit target; use `remove " + remove.trait_name + " from <binding>`");
        }
        require_optional_entity_id_target(remove.target_expr,
                                          remove.location,
                                          "`from` target must be of type `entity_id`",
                                          filter_bindings,
                                          locals,
                                          handler_event,
                                          pair_scope);
    };

    auto validate_set = [this, &find_trait_or_report, &filter_bindings, &locals, handler_event, pair_scope](
                            const SetTraitStmt& set) {
        if (set.target_expr != nullptr) {
            require_entity_id_target(*set.target_expr,
                                     set.location,
                                     "`set` target must be of type `entity_id`",
                                     filter_bindings,
                                     locals,
                                     handler_event,
                                     pair_scope);
        }
        const auto* trait = find_trait_or_report(set.resolved_trait_id, set.trait_name, set.location);
        if (trait == nullptr) {
            return;
        }
        if (trait->fields.empty()) {
            errors_.error(set.location, "`set` needs a trait with fields; '" + set.trait_name + "' is a marker trait");
            return;
        }
        reject_cell_field_values(*trait, set.args);
        validate_trait_field_values(
            trait->fields, set.args, "`set " + set.trait_name + "`", filter_bindings, locals, handler_event, pair_scope);
        for (const auto& arg : set.args) {
            if (const auto* field = find_field_in(trait->fields, arg.name); field != nullptr && field->is_let) {
                report_let_field_write(arg.location, *trait, arg.name);
            }
        }
    };

    auto validate_destroy = [this, &filter_bindings, &locals, handler_event, pair_scope](const DestroyStmt& destroy) {
        if (!destroy.target_expr.has_value() && pair_scope != nullptr) {
            errors_.error(destroy.location, "pair handlers require an explicit target; use `destroy <binding>`");
        }
        require_optional_entity_id_target(destroy.target_expr,
                                          destroy.location,
                                          "`destroy` target must be of type `entity_id`",
                                          filter_bindings,
                                          locals,
                                          handler_event,
                                          pair_scope);
    };

    const auto validate_row = [&](const auto& row, const std::vector<FieldAssignment>* fields) {
        validate_relation_command(RelationCommand{.relation_name = row.relation_name,
                                                  .relation      = row.resolved_relation_id,
                                                  .from          = row.from.get(),
                                                  .to            = row.to.get(),
                                                  .fields        = fields,
                                                  .location      = row.location},
                                  filter_bindings,
                                  locals,
                                  handler_event,
                                  pair_scope);
    };

    auto in_rule_handler = !rule_name.empty();

    for (const auto& stmt : stmts) {
        if (const auto* spawn = std::get_if<SpawnStmt>(&stmt->stmt)) {
            validate_template_arguments(spawn->template_name, spawn->arguments, spawn->location,
                                        filter_bindings, locals, handler_event, pair_scope);
            continue;
        }
        if (const auto* let_stmt = std::get_if<LetStmt>(&stmt->stmt)) {
            declare_local(*let_stmt,
                          infer_expr_type(*let_stmt->value, filter_bindings, locals, handler_event, pair_scope),
                          locals,
                          declared_in_block);
            if (const auto* spawn = std::get_if<SpawnExpr>(&let_stmt->value->expr)) {
                validate_spawn_expr(*spawn, let_stmt->location);
            }
            continue;
        }
        if (const auto* assign_stmt = std::get_if<VarAssign>(&stmt->stmt)) {
            bool target_rejected = false;
            TypeInfo target_type = make_unknown_type();
            if (const auto target = assign_trait_target(*assign_stmt); target.has_value()) {
                const auto& [access, fields] = *target;

                target_rejected = reject_trait_access_write(
                                      *assign_stmt, *access, filter_bindings, locals, handler_event, pair_scope) ||
                                  reject_let_field_write(*assign_stmt, filter_bindings, locals);
                if (!target_rejected) {
                    target_type = infer_trait_access_type(
                        *access, fields, assign_stmt->location, filter_bindings, locals, handler_event, pair_scope);
                }
            } else {
                // A bare or dotted target in a pair handler names no trait: the
                // pre-pass turned every binding trait path into a bracketed one.
                target_rejected = reject_entity_id_trait_write(
                    *assign_stmt, filter_bindings, locals, handler_event, pair_scope);
                const bool local_target = locals.contains(assign_stmt->name);
                if (!target_rejected && !local_target && pair_scope != nullptr) {
                    if (const auto* bound = find_pair_binding(pair_scope, assign_stmt->name); bound != nullptr) {
                        report_pair_read_only(*assign_stmt, bound);
                    } else {
                        errors_.error(assign_stmt->location,
                                      "pair handlers have no implicit current entity to assign into; use an "
                                      "explicit binding");
                    }
                    target_rejected = true;
                } else if (!target_rejected) {
                    target_rejected = (pair_scope != nullptr && reject_match_alias_write(*assign_stmt, locals)) ||
                                      reject_local_assignment(*assign_stmt, filter_bindings, locals) ||
                                      reject_let_field_write(*assign_stmt, filter_bindings, locals);
                }

                // Rebuild the target as a member chain (`hp.health` for `hp.health -= 1.0`)
                // and type it through the shared resolver, the same chain codegen
                // rebuilds, so an unknown alias or field gets a DSL-level diagnostic.
                if (!target_rejected) {
                    ExprNode chain(
                        ExprNode::Variant{IdentExpr{.name = assign_stmt->name, .location = assign_stmt->location}},
                        assign_stmt->location);
                    for (const auto& segment : assign_stmt->path) {
                        chain = ExprNode(
                            ExprNode::Variant{MemberExpr{.object = std::make_unique<ExprNode>(std::move(chain)),
                                                         .member = segment,
                                                         .resolved_enum_member = std::nullopt,
                                                         .location             = assign_stmt->location}},
                            assign_stmt->location);
                    }
                    target_type = infer_expr_type(chain, filter_bindings, locals, handler_event, pair_scope);
                }
            }

            auto value_type = infer_expr_type(*assign_stmt->value, filter_bindings, locals, handler_event, pair_scope);
            mark_operands(assign_stmt->operands, target_type, value_type);
            if (!target_rejected) {
                check_duration_assignment(*assign_stmt, target_type, value_type);
            }
            if (!target_rejected && assign_stmt->op == "=" && struct_types_mismatch(target_type, value_type)) {
                errors_.error(assign_stmt->location,
                              "type mismatch: cannot assign '" + type_display_name(value_type) + "' to '" +
                                  type_display_name(target_type) + "'");
            }
            if (!target_rejected && is_link_type(target_type) && value_type.kind != TypeKind::Unknown &&
                !proves_link(*assign_stmt->value, *target_type.symbol_id, value_type, filter_bindings, pair_scope)) {
                report_unproven_link(assign_stmt->path.empty() ? assign_stmt->name : assign_stmt->path.back(),
                                     *target_type.symbol_id,
                                     assign_stmt->location);
            }

            // Compound-assignment operator/type validation for vec2/vec3-typed targets,
            // reusing the same closed matrix BinaryExpr inference consults (dsl-vector-
            // expressions spec: legal exactly when a row exists with the target's type as
            // both left operand and result). Other target types keep their prior
            // (writability-only) behavior — this proposal does not add general "="/int/
            // float compound-assignment type-checking.
            if (!target_rejected && assign_stmt->op != "=" &&
                (target_type.kind == TypeKind::Vec2 || target_type.kind == TypeKind::Vec3) &&
                value_type.kind != TypeKind::Unknown) {
                const auto binary_op   = assign_stmt->op.substr(0, 1);
                auto result_kind       = lookup_vector_binary_op_result(target_type.kind, binary_op, value_type.kind);
                if (!result_kind.has_value() || *result_kind != target_type.kind) {
                    errors_.error(assign_stmt->location, "no compound assignment '" + assign_stmt->op +
                                                              "' for target type '" + target_type.name +
                                                              "' and source type '" + value_type.name + "'");
                }
            }
            continue;
        }
        if (const auto* expr_stmt = std::get_if<ExprStmt>(&stmt->stmt)) {
            if (const auto* spawn = std::get_if<SpawnExpr>(&expr_stmt->expr->expr)) {
                validate_spawn_expr(*spawn, expr_stmt->location);
            }
            (void)infer_expr_type(*expr_stmt->expr, filter_bindings, locals, handler_event, pair_scope);
            continue;
        }
        if (const auto* return_stmt = std::get_if<ReturnStmt>(&stmt->stmt)) {
            if (return_stmt->value.has_value()) {
                (void)infer_expr_type(**return_stmt->value, filter_bindings, locals, handler_event, pair_scope);
            }
            continue;
        }
        if (const auto* emit_stmt = std::get_if<EmitStmt>(&stmt->stmt)) {
            validate_emit(*emit_stmt);
            continue;
        }
        if (const auto* add_stmt = std::get_if<AddTraitStmt>(&stmt->stmt)) {
            validate_add(*add_stmt);
            continue;
        }
        if (const auto* project_stmt = std::get_if<ProjectTraitStmt>(&stmt->stmt)) {
            validate_project(*project_stmt);
            continue;
        }
        if (const auto* remove_stmt = std::get_if<RemoveTraitStmt>(&stmt->stmt)) {
            validate_remove(*remove_stmt);
            continue;
        }
        if (const auto* set_stmt = std::get_if<SetTraitStmt>(&stmt->stmt)) {
            validate_set(*set_stmt);
            continue;
        }
        if (const auto* add_row = std::get_if<AddRelationStmt>(&stmt->stmt)) {
            validate_row(*add_row, &add_row->args);
            continue;
        }
        if (const auto* remove_row = std::get_if<RemoveRelationStmt>(&stmt->stmt)) {
            validate_row(*remove_row, nullptr);
            continue;
        }
        if (const auto* destroy_stmt = std::get_if<DestroyStmt>(&stmt->stmt)) {
            validate_destroy(*destroy_stmt);
            continue;
        }
        if (const auto* match_stmt = std::get_if<MatchStmt>(&stmt->stmt)) {
            validate_match_stmt(
                *match_stmt, filter_bindings, locals, handler_event, rule_name, in_rule_handler, pair_scope);
            continue;
        }
        if (const auto* if_stmt = std::get_if<IfStmt>(&stmt->stmt)) {
            require_bool(infer_expr_type(*if_stmt->condition, filter_bindings, locals, handler_event, pair_scope),
                         if_stmt->condition->location,
                         "`if` condition");
            validate_event_stmts(if_stmt->then_body, filter_bindings, locals, handler_event, rule_name, pair_scope);
            for (const auto& branch : if_stmt->else_if_branches) {
                require_bool(infer_expr_type(*branch.condition, filter_bindings, locals, handler_event, pair_scope),
                             branch.condition->location,
                             "`else if` condition");
                validate_event_stmts(branch.body, filter_bindings, locals, handler_event, rule_name, pair_scope);
            }
            validate_event_stmts(if_stmt->else_body, filter_bindings, locals, handler_event, rule_name, pair_scope);
            continue;
        }
        if (const auto* foreach_stmt = std::get_if<ForeachStmt>(&stmt->stmt)) {
            if (validate_range_iterable(*foreach_stmt->iterable, filter_bindings, locals, handler_event, pair_scope)) {
                auto range_locals    = locals;
                TypeInfo element_type = make_int_type();
                element_type.is_let   = true;
                range_locals[foreach_stmt->var_name] = std::move(element_type);
                foreach_variables_.push_back(foreach_stmt->var_name);
                validate_event_stmts(
                    foreach_stmt->body, filter_bindings, range_locals, handler_event, rule_name, pair_scope);
                foreach_variables_.pop_back();
                continue;
            }

            auto iterable_type =
                infer_expr_type(*foreach_stmt->iterable, filter_bindings, locals, handler_event, pair_scope);
            if (iterable_type.kind != TypeKind::List && iterable_type.kind != TypeKind::Unknown) {
                errors_.error(foreach_stmt->location, "foreach requires a `list[T]` iterable");
                continue;
            }

            auto loop_locals      = locals;
            TypeInfo element_type = iterable_type.element != nullptr ? *iterable_type.element : make_unknown_type();
            element_type.is_let   = true;
            loop_locals[foreach_stmt->var_name] = std::move(element_type);
            foreach_variables_.push_back(foreach_stmt->var_name);
            validate_event_stmts(
                foreach_stmt->body, filter_bindings, loop_locals, handler_event, rule_name, pair_scope);
            foreach_variables_.pop_back();
        }
    }
}

void SemanticAnalyzer::declare_local(const LetStmt& stmt,
                                     TypeInfo inferred,
                                     std::unordered_map<std::string, TypeInfo>& locals,
                                     std::unordered_set<std::string>& declared_in_block) {
    if (!declared_in_block.insert(stmt.name).second) {
        errors_.error(stmt.location, "redeclaration of local '" + stmt.name + "' in the same scope");
    }
    if (stmt.type.has_value()) {
        auto declared = resolve_type_ref(*stmt.type);
        if (stmt.value != nullptr && report_duration_mismatch(declared, inferred, *stmt.value, stmt.location)) {
            inferred = std::move(declared);
        } else if (declared.kind != TypeKind::Unknown && inferred.kind != TypeKind::Unknown &&
                   !same_type(declared, inferred)) {
            errors_.error(stmt.location,
                          "local '" + stmt.name + "' is declared as '" + declared.name + "' but initialized with '" +
                              inferred.name + "'");
        }
        inferred = std::move(declared);
    }
    inferred.is_let   = !stmt.is_mutable;
    locals[stmt.name] = std::move(inferred);
}

bool SemanticAnalyzer::reject_local_assignment(
    const VarAssign& stmt,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& locals) {
    const auto local_it = locals.find(stmt.name);
    if (local_it == locals.end() && const_initializers_.contains(stmt.name) &&
        std::ranges::none_of(filter_bindings, [&stmt](const auto& binding) { return binding.first == stmt.name; })) {
        errors_.error(stmt.location, "constant '" + stmt.name + "' is immutable");
        return true;
    }
    if (local_it != locals.end()) {
        if (is_reference_type(local_it->second)) {
            errors_.error(stmt.location,
                          reference_kind_name(local_it->second) + " parameter '" + stmt.name + "' is read-only");
            return true;
        }
        if (!local_it->second.is_let) {
            return false;
        }
        if (std::ranges::contains(foreach_variables_, stmt.name)) {
            errors_.error(stmt.location, "foreach loop variable '" + stmt.name + "' is read-only");
            return true;
        }
        errors_.error(stmt.location, "cannot reassign immutable binding '" + stmt.name + "'");
        return true;
    }
    if (!stmt.path.empty()) {
        return false;
    }
    const bool is_filter_field = std::ranges::any_of(filter_bindings, [&stmt](const auto& binding) {
        return binding.second != nullptr && find_field_in(binding.second->fields, stmt.name) != nullptr;
    });
    if (is_filter_field) {
        return false;
    }
    errors_.error(stmt.location, "assignment to undeclared local '" + stmt.name + "'; declare it with `var`");
    return true;
}

bool SemanticAnalyzer::reject_match_alias_write(const VarAssign& stmt,
                                                const std::unordered_map<std::string, TypeInfo>& locals) {
    const auto& symbol = locals.at(stmt.name).symbol_id;
    if (!symbol.has_value() || symbol->kind != SymbolKind::Trait) {
        return false;
    }
    errors_.error(stmt.location,
                  "match alias '" + stmt.name +
                      "' is read-only in a pair handler; write through 'binding[Trait].field' on a writable binding, "
                      "a named entity, or 'set'");
    return true;
}

std::optional<SemanticAnalyzer::WrittenTraitField> SemanticAnalyzer::written_trait_field(
    const VarAssign& stmt,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& locals) const {
    const auto in = [](const ResolvedTrait* trait, const std::string& field) -> std::optional<WrittenTraitField> {
        const auto* found = trait == nullptr ? nullptr : find_field_in(trait->fields, field);
        if (found == nullptr) {
            return std::nullopt;
        }
        return WrittenTraitField{.trait = trait, .field = found};
    };
    if (const auto target = assign_trait_target(stmt); target.has_value()) {
        const auto& [access, fields] = *target;
        if (!access->resolved_trait_id.has_value() || fields.empty()) {
            return std::nullopt;
        }
        return in(find_resolved_trait(*access->resolved_trait_id), fields.front());
    }
    if (const auto local = locals.find(stmt.name); local != locals.end()) {
        const auto& symbol = local->second.symbol_id;
        if (stmt.path.empty() || !symbol.has_value() || symbol->kind != SymbolKind::Trait) {
            return std::nullopt;
        }
        return in(find_resolved_trait(*symbol), stmt.path.front());
    }
    if (!stmt.path.empty()) {
        const auto bound = filter_bindings.find(stmt.name);
        return bound == filter_bindings.end() ? std::nullopt : in(bound->second, stmt.path.front());
    }
    for (const auto* trait : bare_field_traits_) {
        if (auto written = in(trait, stmt.name); written.has_value()) {
            return written;
        }
    }
    return std::nullopt;
}

bool SemanticAnalyzer::reject_let_field_write(
    const VarAssign& stmt,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& locals) {
    const auto written = written_trait_field(stmt, filter_bindings, locals);
    if (!written.has_value() || !written->field->is_let) {
        return false;
    }
    report_let_field_write(stmt.location, *written->trait, written->field->name);
    return true;
}

void SemanticAnalyzer::report_let_field_write(const SourceLocation& location,
                                              const ResolvedTrait& trait,
                                              const std::string& field) {
    errors_.error(location,
                  "can't assign let field '" + trait.name + "." + field + "'; give it a value with 'add " +
                      trait.name + ":' or declare it 'var'");
}

namespace {

template <typename Arm>
std::vector<const ExprNode*> patterns_of(const std::vector<Arm>& arms) {
    std::vector<const ExprNode*> patterns;
    patterns.reserve(arms.size());
    for (const auto& arm : arms) {
        patterns.push_back(arm.pattern.get());
    }
    return patterns;
}

}  // namespace

void SemanticAnalyzer::validate_match_stmt(
    const MatchStmt& stmt,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& local_bindings,
    const ResolvedStruct* handler_event,
    const std::string& rule_name,
    bool in_rule_handler,
    const PairScope* pair_scope) {
    const auto subject_type =
        infer_match_subject_type(*stmt.subject, filter_bindings, local_bindings, handler_event, pair_scope);
    if (subject_type.kind == TypeKind::StateSlot) {
        stmt.kind = MatchKind::State;
        check_value_patterns(patterns_of(stmt.arms), subject_type, stmt.location);
        validate_state_match_arms(
            stmt, subject_type, filter_bindings, local_bindings, handler_event, rule_name, pair_scope);
        return;
    }
    if (is_value_match_subject(subject_type)) {
        stmt.kind = MatchKind::Value;
        for (const auto& arm : stmt.arms) {
            if (arm.alias.has_value()) {
                errors_.error(arm.location, "value match arms cannot declare an alias");
            }
        }
        check_value_patterns(patterns_of(stmt.arms), subject_type, stmt.location);
        for (const auto& arm : stmt.arms) {
            validate_event_stmts(arm.body, filter_bindings, local_bindings, handler_event, rule_name, pair_scope);
        }
        return;
    }

    stmt.kind = MatchKind::Trait;
    if (!in_rule_handler) {
        errors_.error(stmt.location, "statement-level `match entity_id` only allowed inside rule event handlers");
    }
    if (subject_type.kind != TypeKind::EntityId && subject_type.kind != TypeKind::Unknown) {
        errors_.error(stmt.location,
                      "statement-level `match` subject must be `entity_id`, an enum, `int`, `bool` or a state slot, "
                      "got `" +
                          type_display_name(subject_type) + "`");
    }
    validate_trait_match_arms(stmt, filter_bindings, local_bindings, handler_event, rule_name, pair_scope);
}

void SemanticAnalyzer::validate_trait_match_arms(
    const MatchStmt& stmt,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& local_bindings,
    const ResolvedStruct* handler_event,
    const std::string& rule_name,
    const PairScope* pair_scope) {
    std::unordered_set<std::string> in_scope_names;
    for (const auto& [name, _] : filter_bindings) {
        in_scope_names.insert(name);
    }
    for (const auto& [name, _] : local_bindings) {
        in_scope_names.insert(name);
    }

    for (std::size_t index = 0; index < stmt.arms.size(); ++index) {
        const auto& arm = stmt.arms[index];
        if (arm.is_wildcard()) {
            if (index + 1 != stmt.arms.size()) {
                errors_.error(arm.location, "`_` must be the last arm of a `match`");
            }
            validate_event_stmts(arm.body, filter_bindings, local_bindings, handler_event, rule_name, pair_scope);
            continue;
        }

        const auto trait_name = arm.trait_name();
        const auto* trait     = find_resolved_trait(arm.resolved_trait_id, trait_name);
        if (trait == nullptr) {
            const auto prev_errors = errors_.error_count();
            (void)resolve_trait_ref_to_canonical(trait_name, arm.location);
            if (errors_.error_count() == prev_errors) {
                errors_.error(arm.location, "undeclared trait '" + trait_name + "'");
            }
            continue;
        }

        if (trait->fields.empty() && arm.alias.has_value()) {
            errors_.error(arm.location,
                          "marker trait '" + trait_name + "' has no fields; alias 'as " + *arm.alias +
                              "' is not allowed");
        }

        auto arm_locals = local_bindings;
        if (arm.alias.has_value()) {
            bind_match_arm_alias(arm, *trait, in_scope_names.contains(*arm.alias), arm_locals);
        }

        validate_event_stmts(arm.body, filter_bindings, arm_locals, handler_event, rule_name, pair_scope);
    }
}

void SemanticAnalyzer::bind_match_arm_alias(const MatchStmtArm& arm,
                                            const ResolvedTrait& trait,
                                            bool alias_in_scope,
                                            std::unordered_map<std::string, TypeInfo>& arm_locals) {
    const auto& alias = *arm.alias;
    if (alias_in_scope) {
        errors_.error(arm.location, "match arm alias '" + alias + "' conflicts with filter alias '" + alias + "'");
        return;
    }
    const auto symbol = resolved_decl_symbol(trait, SymbolKind::Trait, current_module_name_, trait.name);
    arm_locals[alias] = make_resolved_user_type(TypeKind::Struct, symbol, trait.name);
}

bool SemanticAnalyzer::is_value_match_subject(const TypeInfo& type) {
    return type.kind == TypeKind::Enum || type.kind == TypeKind::Int || type.kind == TypeKind::Bool;
}

TypeInfo SemanticAnalyzer::infer_match_subject_type(
    const ExprNode& subject,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& local_bindings,
    const ResolvedStruct* handler_event,
    const PairScope* pair_scope) const {
    if (const auto* ident = std::get_if<IdentExpr>(&subject.expr);
        ident != nullptr && !local_bindings.contains(ident->name)) {
        const auto bound = filter_bindings.find(ident->name);
        if (bound != filter_bindings.end() && bound->second != nullptr && bound->second->is_state_slot()) {
            return make_state_slot_type(*bound->second->state);
        }
    }
    return infer_expr_type(subject, filter_bindings, local_bindings, handler_event, pair_scope);
}

std::optional<std::size_t> SemanticAnalyzer::state_variant_of_pattern(const ExprNode& pattern,
                                                                      const SymbolId& state) const {
    const auto variant = try_resolve_trait_ref_to_symbol(dotted_name_of(pattern));
    if (!variant.has_value()) {
        return std::nullopt;
    }
    const auto* declaration = find_resolved_trait(*variant);
    const auto* owner       = find_resolved_state(state);
    if (declaration == nullptr || declaration->state != state || declaration->is_state_slot() || owner == nullptr) {
        return std::nullopt;
    }
    return owner->variant_index(variant_name_of_trait(*variant));
}

void SemanticAnalyzer::validate_state_match_arms(
    const MatchStmt& stmt,
    const TypeInfo& subject_type,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& local_bindings,
    const ResolvedStruct* handler_event,
    const std::string& rule_name,
    const PairScope* pair_scope) {
    for (const auto& arm : stmt.arms) {
        auto arm_locals = local_bindings;
        if (!arm.is_wildcard()) {
            arm.state_variant = state_variant_of_pattern(*arm.pattern, *subject_type.symbol_id);
        }
        const auto* variant = arm.state_variant.has_value() ? find_resolved_trait(arm.resolved_trait_id, "") : nullptr;
        if (arm.alias.has_value() && variant != nullptr) {
            if (variant->fields.empty()) {
                errors_.error(arm.location, "marker variant '" + arm.trait_name() + "' cannot declare an alias");
            } else {
                const bool in_scope = filter_bindings.contains(*arm.alias) || local_bindings.contains(*arm.alias);
                bind_match_arm_alias(arm, *variant, in_scope, arm_locals);
            }
        }
        validate_event_stmts(arm.body, filter_bindings, arm_locals, handler_event, rule_name, pair_scope);
    }
}

std::optional<SemanticAnalyzer::PatternValue> SemanticAnalyzer::match_pattern_value(const ExprNode& pattern) const {
    if (const auto variant = try_resolve_trait_ref_to_symbol(dotted_name_of(pattern)); variant.has_value()) {
        const auto* declaration = find_resolved_trait(*variant);
        if (declaration != nullptr && declaration->state.has_value() && !declaration->is_state_slot()) {
            return PatternValue{.type = make_state_slot_type(*declaration->state), .key = variant->local_name};
        }
    }
    if (const auto* literal = std::get_if<LiteralExpr>(&pattern.expr)) {
        if (literal->kind == LiteralExpr::Kind::Bool) {
            return PatternValue{.type = make_bool_type(), .key = literal->value};
        }
        if (literal->kind == LiteralExpr::Kind::Int) {
            return PatternValue{.type = make_int_type(), .key = literal->value};
        }
        return std::nullopt;
    }
    if (const auto* member = std::get_if<MemberExpr>(&pattern.expr); member != nullptr && member->resolved_enum_member) {
        return PatternValue{.type = make_resolved_user_type(TypeKind::Enum, member->resolved_enum_member->enum_id),
                            .key  = member->resolved_enum_member->member};
    }
    std::optional<SymbolId> const_id;
    if (const auto* ident = std::get_if<IdentExpr>(&pattern.expr)) {
        const_id = ident->resolved_const_id;
    } else if (const auto* member = std::get_if<MemberExpr>(&pattern.expr)) {
        const_id = member->resolved_const_id;
    }
    if (!const_id.has_value()) {
        return std::nullopt;
    }
    PatternValue value{.type = find_const_type(*const_id), .key = make_canonical_id(*const_id)};
    const auto initializer = const_initializers_.find(const_id->local_name);
    if (const_id->module.name != current_module_name_ || initializer == const_initializers_.end() ||
        initializer->second == nullptr) {
        return value;
    }
    if (value.type.kind == TypeKind::Int) {
        std::unordered_set<std::string> evaluating;
        if (const auto folded = evaluate_numeric_constant(*initializer->second, const_initializers_, evaluating)) {
            value.key = std::to_string(static_cast<long long>(folded->value));
        }
        return value;
    }
    if (const auto inner = match_pattern_value(*initializer->second); inner.has_value()) {
        value.key = inner->key;
    }
    return value;
}

bool SemanticAnalyzer::check_match_pattern_type(const std::optional<PatternValue>& value,
                                                const TypeInfo& subject_type,
                                                const ExprNode& pattern) const {
    const auto spelling = pattern_spelling(pattern);
    if (subject_type.kind == TypeKind::StateSlot && (!value.has_value() || !same_type(value->type, subject_type))) {
        errors_.error(pattern.location,
                      "`" + spelling + "` is not a variant of `" + type_display_name(subject_type) + "`");
        return false;
    }
    if (!value.has_value()) {
        errors_.error(pattern.location,
                      "pattern `" + spelling + "` is not an enum variant, an `int` or `bool` literal, or a constant");
        return false;
    }
    if (value->type.kind != TypeKind::Unknown && !same_type(value->type, subject_type)) {
        errors_.error(pattern.location,
                      "pattern `" + spelling + "` is " + (value->type.kind == TypeKind::Int ? "an" : "a") + " `" +
                          type_display_name(value->type) + "` but the subject is `" + type_display_name(subject_type) +
                          "`");
        return false;
    }
    return true;
}

void SemanticAnalyzer::check_value_patterns(const std::vector<const ExprNode*>& patterns,
                                            const TypeInfo& subject_type,
                                            const SourceLocation& match_location) const {
    bool has_wildcard = false;
    std::unordered_set<std::string> seen;
    for (std::size_t index = 0; index < patterns.size(); ++index) {
        const auto& pattern = *patterns[index];
        if (is_wildcard_pattern(pattern)) {
            has_wildcard = true;
            if (index + 1 != patterns.size()) {
                errors_.error(pattern.location, "`_` must be the last arm of a `match`");
            }
            continue;
        }
        const auto value = match_pattern_value(pattern);
        if (!check_match_pattern_type(value, subject_type, pattern) || !value.has_value()) {
            continue;
        }
        const auto spelling = pattern_spelling(pattern);
        if (!seen.insert(value->key).second) {
            errors_.error(pattern.location, "duplicate pattern `" + spelling + "`");
        }
    }
    if (has_wildcard) {
        return;
    }

    if (subject_type.kind == TypeKind::Int) {
        errors_.error(match_location, "a `match` on `int` needs a `_` arm");
        return;
    }
    std::vector<std::string> missing;
    std::ranges::copy_if(match_domain(subject_type), std::back_inserter(missing), [&seen](const std::string& value) {
        return !seen.contains(value);
    });
    if (missing.empty()) {
        return;
    }
    std::string listed;
    for (const auto& name : missing) {
        listed += listed.empty() ? "`" : ", `";
        listed += name;
        listed += '`';
    }
    errors_.error(match_location, "`match` on `" + type_display_name(subject_type) + "` is missing " + listed);
}

std::vector<std::string> SemanticAnalyzer::match_domain(const TypeInfo& subject_type) const {
    if (subject_type.kind == TypeKind::Bool) {
        return {"true", "false"};
    }
    if (!subject_type.symbol_id.has_value()) {
        return {};
    }
    if (const auto* state = find_resolved_state(*subject_type.symbol_id)) {
        std::vector<std::string> variants;
        variants.reserve(state->variants.size());
        for (const auto& variant : state->variants) {
            variants.push_back(state->name + "." + variant.name);
        }
        return variants;
    }
    const auto* enum_decl = find_resolved_enum(*subject_type.symbol_id);
    return enum_decl == nullptr ? std::vector<std::string>{} : enum_decl->variants;
}

std::string SemanticAnalyzer::pattern_spelling(const ExprNode& pattern) {
    if (const auto* literal = std::get_if<LiteralExpr>(&pattern.expr)) {
        return literal->value;
    }
    return dotted_name_of(pattern);
}

TypeInfo SemanticAnalyzer::infer_if_expr_type(const IfExpr& if_expr,
                                              const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                              const std::unordered_map<std::string, TypeInfo>& local_bindings,
                                              const ResolvedStruct* handler_event,
                                              const PairScope* pair_scope) const {
    const auto infer = [&](const ExprNode& expr) {
        return infer_expr_type(expr, filter_bindings, local_bindings, handler_event, pair_scope);
    };
    TypeInfo result = make_unknown_type();
    bool reported   = false;
    const auto merge = [&](const ExprNode& branch) {
        auto type = infer(branch);
        if (!reported) {
            reported = !unify_branch_type(result, std::move(type), branch.location, "`if` expression branches");
        }
    };

    const IfExpr* part   = &if_expr;
    const char* keyword = "`if` condition";
    while (part != nullptr) {
        require_bool(infer(*part->condition), part->condition->location, keyword);
        merge(*part->then_expr);
        const auto* next = std::get_if<IfExpr>(&part->else_expr->expr);
        if (next == nullptr) {
            merge(*part->else_expr);
        }
        part    = next;
        keyword = "`else if` condition";
    }
    return result;
}

TypeInfo SemanticAnalyzer::infer_match_expr_type(
    const MatchExpr& match_expr,
    const SourceLocation& location,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& local_bindings,
    const ResolvedStruct* handler_event,
    const PairScope* pair_scope) const {
    const auto subject_type =
        infer_match_subject_type(*match_expr.subject, filter_bindings, local_bindings, handler_event, pair_scope);
    if (subject_type.kind == TypeKind::StateSlot) {
        match_expr.on_state_slot = true;
        for (const auto& arm : match_expr.arms) {
            if (!is_wildcard_pattern(*arm.pattern)) {
                arm.state_variant = state_variant_of_pattern(*arm.pattern, *subject_type.symbol_id);
            }
        }
    }
    if (is_value_match_subject(subject_type) || subject_type.kind == TypeKind::StateSlot) {
        check_value_patterns(patterns_of(match_expr.arms), subject_type, location);
    } else if (subject_type.kind != TypeKind::Unknown) {
        errors_.error(location,
                      "`match` subject must be an enum, `int`, `bool` or a state slot, got `" +
                          type_display_name(subject_type) + "`");
    }

    TypeInfo result = make_unknown_type();
    for (const auto& arm : match_expr.arms) {
        if (!unify_branch_type(result,
                               infer_expr_type(*arm.body, filter_bindings, local_bindings, handler_event, pair_scope),
                               arm.body->location,
                               "`match` arms")) {
            break;
        }
    }
    return result;
}

void SemanticAnalyzer::require_bool(const TypeInfo& type,
                                    const SourceLocation& location,
                                    const std::string& what) const {
    if (type.kind != TypeKind::Bool && type.kind != TypeKind::Unknown) {
        errors_.error(location, what + " must be `bool`, got `" + type_display_name(type) + "`");
    }
}

bool SemanticAnalyzer::unify_branch_type(TypeInfo& result,
                                         TypeInfo type,
                                         const SourceLocation& location,
                                         const std::string& branches) const {
    if (type.kind == TypeKind::Unknown) {
        return true;
    }
    if (result.kind == TypeKind::Unknown) {
        result = std::move(type);
        return true;
    }
    if (same_type(result, type)) {
        return true;
    }
    errors_.error(location,
                  branches + " have different types: `" + type_display_name(result) + "` and `" +
                      type_display_name(type) + "`");
    return false;
}

// ── Phase 4: Dependency Graph ───────────────────────────────────────────────

void SemanticAnalyzer::collect_phase_plan(const PhaseNode& phase, std::size_t declaration_index) {
    const auto resolved = result_.phases.find(phase.name);
    if (resolved != result_.phases.end() && resolved->second.symbol_id.has_value()) {
        PhasePlan plan;
        plan.phase               = *resolved->second.symbol_id;
        plan.source_dependencies = resolved->second.from_sources;
        plan.completion_dependencies.reserve(resolved->second.after_phases.size());
        for (const auto& dependency : resolved->second.after_phases) {
            plan.completion_dependencies.push_back(dependency.symbol);
        }
        plan.fields                              = resolved->second.fields;
        plan.runtime_root                        = resolved->second.runtime_root;
        plan.every_seconds                       = resolved->second.every_seconds;
        plan.every_units                         = resolved->second.every_units;
        plan.max_repetitions                     = resolved->second.max_repetitions;
        plan.rate                                = resolved->second.rate;
        plan.declaration_order.declaration_index = declaration_index;
        result_.execution_graph.phases.push_back(std::move(plan));
    }
}

namespace {

// What a clause expression reads per pass: a pair binding, or anything else
// that changes from row to row (the unary entity, an aggregate, an unknown name).
struct StageRoots {
    bool left  = false;
    bool right = false;
    bool row   = false;
};

void mark_stage_name(const std::string& name, const PairScope* pair_scope, StageRoots& roots) {
    if (pair_scope == nullptr) {
        roots.row = true;
        return;
    }
    auto binding = pair_scope->find(name);
    if (binding == pair_scope->end()) {
        if (const auto alias = find_pair_alias(*pair_scope, name); alias.has_value()) {
            binding = pair_scope->find(alias->first);
        }
    }
    if (binding == pair_scope->end()) {
        roots.row = true;
        return;
    }
    (binding->second.index == 0 ? roots.left : roots.right) = true;
}

// Named entity fields, constants and enum members are fixed for the pass, so
// they never root an expression; a callee is a function, not a value.
void collect_stage_roots(const ExprNode& expr, const PairScope* pair_scope, StageRoots& roots) {
    const auto visit = [&](const auto& child) { collect_stage_roots(*child, pair_scope, roots); };
    const auto fields = [&](const auto& assignments) {
        for (const auto& assignment : assignments) {
            visit(assignment.value);
        }
    };
    std::visit(
        [&](const auto& node) {
            using E = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<E, IdentExpr>) {
                if (!node.resolved_entity_id.has_value() && !node.resolved_const_id.has_value()) {
                    mark_stage_name(node.name, pair_scope, roots);
                }
            } else if constexpr (std::is_same_v<E, SelfExpr>) {
                roots.row = true;
            } else if constexpr (std::is_same_v<E, TraitAccessExpr>) {
                if (node.pair_binding_index.has_value()) {
                    (*node.pair_binding_index == 0 ? roots.left : roots.right) = true;
                } else if (!node.resolved_entity_id.has_value()) {
                    visit(node.object);
                }
                for_each_cell_key(node, [&](const ExprNode& key) { collect_stage_roots(key, pair_scope, roots); });
            } else if constexpr (std::is_same_v<E, MemberExpr>) {
                if (!node.resolved_entity_id.has_value() && !node.resolved_const_id.has_value() &&
                    !node.resolved_enum_member.has_value() && !node.resolved_phase_dt.has_value()) {
                    visit(node.object);
                }
            } else if constexpr (std::is_same_v<E, CallExpr>) {
                std::ranges::for_each(node.args, visit);
            } else {
                expr_children::fixed(node, visit);
                expr_children::lists(node, visit, fields);
                expr_children::compounds(node, visit, fields);
            }
        },
        expr.expr);
}

const BinaryExpr* binary_at(const ExprNode& root, const ExprPath& path, std::string_view op) {
    const auto* binary = std::get_if<BinaryExpr>(&resolve_expr_path(root, path)->expr);
    return binary != nullptr && binary->op == op ? binary : nullptr;
}

ClauseStage classify_stage(const ExprNode& expr, const PairScope* pair_scope) {
    StageRoots roots;
    collect_stage_roots(expr, pair_scope, roots);
    if (roots.row || (roots.left && roots.right)) {
        return ClauseStage::Row;
    }
    if (roots.left) {
        return ClauseStage::BindingLeft;
    }
    return roots.right ? ClauseStage::BindingRight : ClauseStage::Activation;
}

// A lifted expression whose fields the pass writes is read live, at row stage.
ClauseStage legal_stage(ClauseStage stage,
                        const ExprNode& expr,
                        const InferredHandlerContract& contract,
                        const std::unordered_map<SymbolId, FieldAccess>& written) {
    if (stage == ClauseStage::Row) {
        return stage;
    }
    const auto reads = contract.clause_reads.find(&expr);
    return reads != contract.clause_reads.end() && clause_reads_written(reads->second, written) ? ClauseStage::Row
                                                                                                : stage;
}

}  // namespace

// The latest stage among a reducer's input and key; a count never evaluates its input.
static ClauseStage reducer_stage(const ReducerDecl& reducer, const PairScope* scope) {
    auto stage = ClauseStage::Activation;
    if (reducer.kind == ReducerKind::Count) {
        return stage;
    }
    for (const auto* input : {reducer.input.get(), reducer.key.get()}) {
        if (input == nullptr) {
            continue;
        }
        const auto input_stage = classify_stage(*input, scope);
        stage = stage == ClauseStage::Activation || stage == input_stage ? input_stage : ClauseStage::Row;
    }
    return stage;
}

// The name of the row key `expr` reads directly: `self`, or a field of the domain.
static std::optional<std::string> row_key(const ExprNode& expr) {
    if (std::holds_alternative<SelfExpr>(expr.expr)) {
        return "self";
    }
    if (const auto* member = std::get_if<MemberExpr>(&expr.expr)) {
        return member->member;
    }
    const auto* ident = std::get_if<IdentExpr>(&expr.expr);
    return ident == nullptr ? std::nullopt : std::optional{ident->name};
}

static void record_key_lookups(const RuleNode& rule, InferredHandlerContract& contract) {
    if (contract.domain_kind != HandlerDomainKind::Unary || !rule.where_clause.has_value()) {
        return;
    }
    const auto record = [&](const ExprNode& row, const ExprNode& value, const SourceLocation& location) {
        const auto key = row_key(row);
        if (key.has_value() && classify_stage(row, nullptr) == ClauseStage::Row &&
            classify_stage(value, nullptr) == ClauseStage::Activation) {
            contract.key_lookups.push_back(KeyLookup{.key = *key, .location = location});
        }
    };
    for (const auto& predicate : rule.where_clause->predicates) {
        for (const auto& conjunct : chain_paths(*predicate, {}, "and")) {
            if (const auto* equality = binary_at(*predicate, conjunct, "==")) {
                record(*equality->left, *equality->right, equality->location);
                record(*equality->right, *equality->left, equality->location);
            }
        }
    }
}

// Only an unlimited, unreduced rule checks `where:` between invocations, so
// only its predicates have clause reads to demote; every other clause
// expression is evaluated before the pass's first invocation. Reduced sort
// keys read aggregate rows, so they are only ever row stage or constant.
static void stage_rule_clauses(const RuleNode& rule, const PairScope& pair_scope, InferredHandlerContract& contract) {
    const auto* scope = rule.pairs.has_value() ? &pair_scope : nullptr;
    std::unordered_map<SymbolId, FieldAccess> written;
    for (const auto& trait : contract.writes) {
        written.emplace(trait, field_access(contract.write_fields, trait));
    }
    for (const auto& projection : contract.projections) {
        merge_field_access(written[projection.trait], projection.fields);
    }
    const auto stage = [scope](const ExprNode& expr) { return classify_stage(expr, scope); };
    auto& staging    = contract.staging;
    if (rule.where_clause.has_value()) {
        for (const auto& predicate : rule.where_clause->predicates) {
            staging.where.push_back(legal_stage(stage(*predicate), *predicate, contract, written));
        }
    }
    for (const auto& key : rule.order_by) {
        const auto key_stage = stage(*key.expression);
        staging.order_by.push_back(rule.reduce.has_value() && key_stage != ClauseStage::Activation ? ClauseStage::Row
                                                                                                    : key_stage);
    }
    if (rule.reduce.has_value()) {
        for (const auto& reducer : rule.reduce->reducers) {
            staging.reducers.push_back(reducer_stage(reducer, scope));
        }
    }
    contract.clause_reads.clear();
}

static std::optional<ReductionPlan> reduction_plan(const RuleNode& rule, const PairScope& pair_scope) {
    if (!rule.reduce.has_value()) {
        return std::nullopt;
    }
    ReductionPlan plan;
    if (rule.reduce->per_binding.has_value()) {
        if (const auto binding = pair_scope.find(*rule.reduce->per_binding); binding != pair_scope.end()) {
            plan.group_binding = binding->second.index;
        }
    }
    for (const auto& reducer : rule.reduce->reducers) {
        plan.reducers.push_back(reducer.kind);
    }
    return plan;
}

// The keep clause adds, patches and removes `T` at the commit.
void SemanticAnalyzer::add_keep_effects(const RuleNode& rule, InferredHandlerContract& contract) {
    if (!rule.keep.has_value() || !rule.keep->resolved_target.has_value()) {
        return;
    }
    const auto& kept = *rule.keep->resolved_target;
    // One kept row is added or removed, never both.
    begin_feed(contract, FeedKind::Alt);
    if (kept.kind == SymbolKind::Relation) {
        const auto* relation = find_resolved_relation(kept);
        const auto fields    = declared_fields(relation);
        const auto sure      = [&](std::size_t argument, const ResolvedRelationEnd& end) {
            const auto& key = rule.keep->arguments[argument];
            return binding_carries(contract, key.spelling, key.from_endpoint, end.trait);
        };
        const bool named = relation != nullptr && rule.keep->arguments.size() == 2;
        add_row_command(contract,
                        kept,
                        fields,
                        named ? SureEnds{.from = sure(0, relation->from), .to = sure(1, relation->to)} : SureEnds{});
        add_contract_command(contract, HandlerCommandKind::Remove, kept, std::nullopt, fields);
    } else {
        const auto entity = rule.keep->binding.has_value() ? pair_binding_target(contract, *rule.keep->binding)
                                                           : EntityTarget{.kind = EntityTargetKind::Self};
        for (const auto kind : {HandlerCommandKind::Add, HandlerCommandKind::Set, HandlerCommandKind::Remove}) {
            add_contract_command(contract, kind, kept, entity, declared_fields(find_resolved_trait(kept)));
        }
    }
    end_feed(contract);
}

void SemanticAnalyzer::collect_drawing_rule_dependency(const RuleNode& rule, std::size_t declaration_index) {
    RuleDependency dep;
    dep.rule_name = rule.name;
    dep.rule_id   = rule.resolved_rule_id;
    const auto* vertex   = find_stage_handler(rule, true);
    const auto* fragment = find_stage_handler(rule, false);
    if (vertex == nullptr || fragment == nullptr || !rule.resolved_rule_id.has_value()) {
        result_.dependency_graph.push_back(std::move(dep));
        return;
    }
    collect_rule_deps(vertex->body, dep);
    collect_rule_deps(fragment->body, dep);
    result_.dependency_graph.push_back(std::move(dep));
    auto inferred    = infer_regular_handler_contract(rule, *vertex, fragment);
    inferred.trigger = drawing_rule_trigger();
    fold_when_clause_named_reads(rule, inferred);
    expand_derived_reads(inferred);
    finalize_write_kinds(inferred);
    finalize_own_row_traits(inferred);
    inferred.effects.insert("graphics");
    inferred.effect_acts.insert("graphics");
    inferred.iteration_order = derive_iteration_order(inferred, false);
    stage_rule_clauses(rule, rule_scope(rule).value_or(PairScope{}), inferred);
    record_key_lookups(rule, inferred);
    vertex->untracked_accesses = std::exchange(inferred.untracked_accesses, {});
    result_.handler_contracts.push_back(inferred);

    HandlerNode node;
    node.identity          = HandlerIdentity{.rule = *rule.resolved_rule_id, .trigger = drawing_rule_trigger()};
    node.implementation    = HandlerImplementationKind::Cactus;
    node.contract          = static_cast<const HandlerContract&>(inferred);
    node.declaration_order = DeclarationOrder{.module_index = 0, .declaration_index = declaration_index, .handler_index = 0};
    node.location          = vertex->location;
    result_.execution_graph.handlers.push_back(std::move(node));
}

// A `product` of ints wraps, so only the others depend on the order of their rows.
static bool rounds_each_step(const ReduceClause& reduce) {
    return std::ranges::any_of(reduce.reducers, [](const ReducerDecl& reducer) {
        return reducer.kind == ReducerKind::Product && reducer.result_type.kind != TypeKind::Int;
    });
}

// The iteration order of an `each:` rule whose handler runs once, over the folds of all its rows.
static IterationOrder global_fold_order(const ReduceClause& reduce) {
    const bool ties = std::ranges::contains(reduce.reducers, ReducerKind::FirstHit, &ReducerDecl::kind);
    return ties || rounds_each_step(reduce) ? IterationOrder::Creation : IterationOrder::Free;
}

void SemanticAnalyzer::collect_rule_dependency(const RuleNode& rule, std::size_t declaration_index) {
    RuleDependency dep;
    dep.rule_name = rule.name;  // simple name (task 5.4 will migrate to canonical)
    dep.rule_id   = rule.resolved_rule_id;

    std::vector<ResolvedHandlerTrigger> declared_triggers;
    const auto pair_scope = rule_scope(rule).value_or(PairScope{});
    reject_limited_filter_own_writes(rule, pair_scope);
    // Rule-level, not per-handler: every handler on this rule shares the same
    // `pairs:`/`where:` domain, so eligibility is identical for each of them.
    const auto equality_join = rule.pairs.has_value() ? recognize_equality_join(rule, pair_scope) : std::nullopt;
    bool distance_warned     = false;
    const auto spatial_join =
        rule.pairs.has_value() ? recognize_spatial_join(rule, pair_scope, errors_, distance_warned) : std::nullopt;
    for (std::size_t handler_index = 0; handler_index < rule.handlers.size(); ++handler_index) {
        const auto& handler = rule.handlers[handler_index];
        collect_rule_deps(handler.body, dep);
        if (handler.resolved_trigger.has_value() && rule.resolved_rule_id.has_value()) {
            if (std::ranges::find(declared_triggers, *handler.resolved_trigger) != declared_triggers.end()) {
                errors_.error(handler.trigger_location,
                              "duplicate handler trigger '" + handler.resolved_trigger->debug_string() + "' in rule '" +
                                  make_canonical_id(*rule.resolved_rule_id) + "'");
                continue;
            }
            declared_triggers.push_back(*handler.resolved_trigger);

            auto inferred = rule.pairs.has_value() || rule.rows.has_value()
                                ? infer_pair_handler_contract(rule, handler, pair_scope)
                                : infer_regular_handler_contract(rule, handler);
            inferred.spatial_join  = spatial_join;
            inferred.equality_join = spatial_join.has_value() ? std::nullopt : equality_join;
            inferred.reduction    = reduction_plan(rule, pair_scope);
            fold_when_clause_named_reads(rule, inferred);
            expand_derived_reads(inferred);
            add_keep_effects(rule, inferred);
            reject_repeating_effects(rule, handler, inferred);
            finalize_write_kinds(inferred);
            finalize_own_row_traits(inferred);
            const bool one_run = rule.reduce.has_value() && !rule.reduce->per_binding.has_value() &&
                                 inferred.domain_kind == HandlerDomainKind::Unary;
            inferred.iteration_order =
                one_run ? global_fold_order(*rule.reduce)
                        : derive_iteration_order(inferred, rule.limit.has_value() && rule.order_by.empty());
            inferred.binding_order = derive_binding_order(rule, pair_scope, inferred);
            stage_rule_clauses(rule, pair_scope, inferred);
            record_key_lookups(rule, inferred);
            if (rule.pairs.has_value()) {
                inferred.pair_plan        = plan_pair_pass(rule, pair_scope, inferred);
                inferred.pair_plan.warned = distance_warned;
                inferred.prefix_fold      = derive_prefix_fold(rule, handler, inferred);
                inferred.tree_access      = derive_tree_access(rule, handler, inferred);
            }
            handler.untracked_accesses = std::exchange(inferred.untracked_accesses, {});
            result_.handler_contracts.push_back(inferred);

            HandlerNode node;
            node.identity       = HandlerIdentity{.rule = *rule.resolved_rule_id, .trigger = *handler.resolved_trigger};
            node.implementation = HandlerImplementationKind::Cactus;
            node.contract       = static_cast<const HandlerContract&>(inferred);
            node.declaration_order = DeclarationOrder{
                .module_index = 0, .declaration_index = declaration_index, .handler_index = handler_index};
            node.location = handler.location;
            if (rule.keep.has_value()) {
                node.kept = rule.keep->resolved_target;
            }
            result_.execution_graph.handlers.push_back(std::move(node));
        }
    }

    result_.dependency_graph.push_back(std::move(dep));
}

// 31 after extraction from build_dependency_graph (task 6.11); builds the
// filter-alias map plus a per-handler HandlerContract from resolved
// reads/writes/emits/commands/effects, an inherently multi-field assembly.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void SemanticAnalyzer::collect_extern_rule_dependency(const ExternRuleNode& rule, std::size_t declaration_index) {
    RuleDependency dep;
    dep.rule_name = rule.name;
    dep.rule_id   = rule.resolved_rule_id;

    std::unordered_map<std::string, SymbolId> filter_aliases;
    for (const auto& entry : rule.filter.entries) {
        if (!entry.resolved_trait_id.has_value()) {
            continue;
        }
        filter_aliases[entry.qualified_name]                = *entry.resolved_trait_id;
        filter_aliases[entry.resolved_trait_id->local_name] = *entry.resolved_trait_id;
        if (entry.alias.has_value()) {
            filter_aliases[*entry.alias] = *entry.resolved_trait_id;
        }
    }
    for (std::size_t index = 0; index < rule.filter.trait_names.size() && index < rule.filter.resolved_trait_ids.size();
         ++index) {
        filter_aliases[rule.filter.trait_names[index]] = rule.filter.resolved_trait_ids[index];
    }

    std::vector<ResolvedHandlerTrigger> declared_triggers;
    for (std::size_t handler_index = 0; handler_index < rule.handlers.size(); ++handler_index) {
        const auto& handler = rule.handlers[handler_index];
        if (!handler.resolved_trigger.has_value() || !rule.resolved_rule_id.has_value()) {
            if (!handler.resolved_trigger.has_value()) {
                diagnose_unresolved_handler_trigger(
                    "extern rule '" + rule.name + "'", handler.trigger_name, handler.trigger_location);
            }
            continue;
        }
        if (handler.resolved_trigger->kind == HandlerTriggerKind::RenderStage) {
            errors_.error(handler.trigger_location,
                          "stage triggers are not valid on 'extern rule' declarations; a drawing rule is an ordinary "
                          "'rule'");
            continue;
        }
        if (std::ranges::find(declared_triggers, *handler.resolved_trigger) != declared_triggers.end()) {
            errors_.error(handler.trigger_location,
                          "duplicate handler trigger '" + handler.resolved_trigger->debug_string() +
                              "' in extern rule '" + make_canonical_id(*rule.resolved_rule_id) + "'");
            continue;
        }
        declared_triggers.push_back(*handler.resolved_trigger);

        HandlerContract contract;
        contract.selection   = rule.filter.resolved_trait_ids;
        contract.exclusion   = rule.exclude.resolved_trait_ids;
        contract.domain_kind = contract.selection.empty() && contract.exclusion.empty()
                                   ? HandlerDomainKind::Selectionless
                                   : HandlerDomainKind::Unary;
        for (const auto& read : handler.resolved_reads) {
            if (read.kind == SymbolKind::Relation) {
                record_relation_read(contract, read, std::nullopt);
            } else {
                record_read(contract, read, std::nullopt, nullptr);
            }
        }
        expand_derived_reads(contract);
        for (const auto& write : handler.resolved_writes) {
            record_write(contract, write, std::nullopt, nullptr, FieldWriteKind{});
        }
        contract.projects.insert(handler.resolved_projects.begin(), handler.resolved_projects.end());
        for (const auto& projected : handler.resolved_projects) {
            add_projection(contract, projected, EntityTarget{.kind = EntityTargetKind::Self}, all_fields());
        }
        // An extern rule declares its body reads explicitly, so the only
        // inference left is over its order by: keys — walked with the shared
        // expression walker so a computed key folds every filter-alias read it
        // touches, not just the one its outermost chain happens to be rooted at.
        auto resolve_order_by_read = [&](const ExprNode& expr, const LocalNames&) -> bool {
            const auto* root = std::get_if<IdentExpr>(&expr.expr);
            if (root == nullptr) {
                const auto* member = std::get_if<MemberExpr>(&expr.expr);
                root = member == nullptr ? nullptr : std::get_if<IdentExpr>(&member->object->expr);
            }
            if (root == nullptr) {
                return false;
            }
            const auto found = filter_aliases.find(root->name);
            if (found == filter_aliases.end()) {
                return false;
            }
            const auto* member = std::get_if<MemberExpr>(&expr.expr);
            record_read(contract,
                        found->second,
                        member == nullptr ? std::nullopt : std::optional<std::string>(member->member),
                        find_resolved_trait(found->second));
            return true;
        };
        for (const auto& sort_key : rule.order_by) {
            walk_expression_reads(*sort_key.expression, LocalNames{}, contract, resolve_order_by_read);
        }
        contract.emits.insert(handler.resolved_emits.begin(), handler.resolved_emits.end());
        for (const auto& command : handler.commands) {
            const auto* declaration = command.kind == HandlerCommandKind::Add && command.resolved_target_id.has_value()
                                          ? find_resolved_trait(*command.resolved_target_id)
                                          : nullptr;
            add_contract_command(contract,
                                 command.kind,
                                 command.resolved_target_id,
                                 command.kind == HandlerCommandKind::Spawn
                                     ? std::nullopt
                                     : std::optional(EntityTarget{.kind = EntityTargetKind::Unknown}),
                                 declared_fields(declaration));
            if (command.kind == HandlerCommandKind::Add && command.resolved_target_id.has_value()) {
                record_transition_sources(
                    contract,
                    *command.resolved_target_id,
                    transition_sources(*command.resolved_target_id, {}, {}, nullptr, command.location));
            }
        }
        contract.effects.insert(handler.resolved_effects.begin(), handler.resolved_effects.end());
        contract.effect_acts.insert(handler.resolved_effects.begin(), handler.resolved_effects.end());
        finalize_write_kinds(contract);
        finalize_own_row_traits(contract);

        HandlerNode node;
        node.identity       = HandlerIdentity{.rule = *rule.resolved_rule_id, .trigger = *handler.resolved_trigger};
        node.implementation = HandlerImplementationKind::External;
        node.contract       = std::move(contract);
        node.declaration_order =
            DeclarationOrder{.module_index = 0, .declaration_index = declaration_index, .handler_index = handler_index};
        node.location = handler.location;
        result_.execution_graph.handlers.push_back(std::move(node));
    }
    result_.dependency_graph.push_back(std::move(dep));
}

void SemanticAnalyzer::build_dependency_graph(ProgramNode& program) {
    for (std::size_t declaration_index = 0; declaration_index < program.declarations.size(); ++declaration_index) {
        auto& decl = program.declarations[declaration_index];
        if (const auto* phase = std::get_if<PhaseNode>(&decl)) {
            collect_phase_plan(*phase, declaration_index);
        }
        if (const auto* rule = std::get_if<RuleNode>(&decl); rule != nullptr && is_drawing_rule(*rule)) {
            collect_drawing_rule_dependency(*rule, declaration_index);
        } else if (rule != nullptr) {
            collect_rule_dependency(*rule, declaration_index);
        }
        if (const auto* rule = std::get_if<ExternRuleNode>(&decl)) {
            collect_extern_rule_dependency(*rule, declaration_index);
        }
    }
    // Phase-barrier and event-flow edges are computed later, inside
    // compute_handler_schedule (called from validate_after_clauses) — nothing
    // between here and there reads execution_graph.phase_barriers/event_flows.
}

// ── Shared AST walk for handler-contract inference (regular + pair rules) ──

namespace {

void add_field_access(FieldAccess& access, const std::optional<std::string>& field, const ResolvedTrait* declaration) {
    if (access.all) {
        return;
    }
    const bool declared = field.has_value() && declaration != nullptr &&
                          std::ranges::any_of(declaration->fields, [&field](const ResolvedField& candidate) {
                              return candidate.name == *field;
                          });
    if (!declared) {
        access.all = true;
        access.fields.clear();
        return;
    }
    access.fields.insert(*field);
}

std::optional<std::string> segment_at(const std::vector<std::string>& path, std::size_t index) {
    return index < path.size() ? std::optional<std::string>(path[index]) : std::nullopt;
}

// The same binding, named entity or dotted path.
bool same_root(const ExprNode& left, const ExprNode& right) {
    const auto* lhs_ident = std::get_if<IdentExpr>(&left.expr);
    const auto* rhs_ident = std::get_if<IdentExpr>(&right.expr);
    if (lhs_ident != nullptr && rhs_ident != nullptr) {
        return lhs_ident->name == rhs_ident->name && lhs_ident->resolved_entity_id == rhs_ident->resolved_entity_id;
    }
    const auto lhs = callee_chain_segments(left);
    return lhs.has_value() && lhs == callee_chain_segments(right);
}

// Whether `expr` names the place the assignment writes.
bool is_assign_target(const VarAssign& assign, const ExprNode& expr) {
    if (assign.target == nullptr) {
        std::vector<std::string> place{assign.name};
        place.insert(place.end(), assign.path.begin(), assign.path.end());
        return callee_chain_segments(expr) == place;
    }
    const auto lhs = trait_field_path(std::as_const(*assign.target));
    const auto rhs = trait_field_path(expr);
    return lhs.has_value() && rhs.has_value() && lhs->second == rhs->second &&
           lhs->first->resolved_trait_id == rhs->first->resolved_trait_id &&
           same_root(*lhs->first->object, *rhs->first->object);
}

std::optional<JoinOp> join_callee(const CallExpr& call) {
    const auto& callee = call.resolved_callee_id;
    if (call.args.size() != 2 || !callee.has_value() || callee->module.name != "std.math") {
        return std::nullopt;
    }
    if (callee->local_name == "max") {
        return JoinOp::Max;
    }
    if (callee->local_name == "min") {
        return JoinOp::Min;
    }
    return std::nullopt;
}

// An assignment's write kind and the expression whose reads it makes: a Join
// leaves out its own read of the target.
struct AssignmentForm {
    FieldWriteKind kind;
    const ExprNode* walked = nullptr;
};

AssignmentForm join_form(const VarAssign& assign, JoinOp op, const ExprNode& left, const ExprNode& right) {
    const FieldWriteKind kind{.kind = WriteKind::Join, .op = op};
    if (is_assign_target(assign, left)) {
        return AssignmentForm{.kind = kind, .walked = &right};
    }
    if (is_assign_target(assign, right)) {
        return AssignmentForm{.kind = kind, .walked = &left};
    }
    return AssignmentForm{.kind = FieldWriteKind{.kind = WriteKind::Assign}, .walked = assign.value.get()};
}

AssignmentForm classify_assignment(const VarAssign& assign) {
    const auto& value = *assign.value;
    if (assign.op == "+=" || assign.op == "-=") {
        return AssignmentForm{.kind = FieldWriteKind{.kind = WriteKind::Accum}, .walked = &value};
    }
    if (assign.op != "=") {
        return AssignmentForm{.kind = FieldWriteKind{}, .walked = &value};
    }
    const auto* literal = std::get_if<LiteralExpr>(&value.expr);
    if (literal != nullptr && literal->kind == LiteralExpr::Kind::Bool) {
        const auto op = literal->value == "true" ? JoinOp::Or : JoinOp::And;
        return AssignmentForm{.kind = FieldWriteKind{.kind = WriteKind::Join, .op = op}, .walked = &value};
    }
    const auto* binary = std::get_if<BinaryExpr>(&value.expr);
    if (binary != nullptr && (binary->op == "or" || binary->op == "and")) {
        return join_form(assign, binary->op == "or" ? JoinOp::Or : JoinOp::And, *binary->left, *binary->right);
    }
    const auto* call = std::get_if<CallExpr>(&value.expr);
    if (const auto op = call == nullptr ? std::nullopt : join_callee(*call)) {
        return join_form(assign, *op, *call->args[0], *call->args[1]);
    }
    return AssignmentForm{.kind = FieldWriteKind{.kind = WriteKind::Assign}, .walked = &value};
}

void add_bound_read(HandlerContract& contract, std::size_t binding_index, const SymbolId& trait) {
    BoundTraitAccess access{.binding_index = binding_index, .trait = trait};
    if (!std::ranges::contains(contract.bound_reads, access)) {
        contract.bound_reads.push_back(std::move(access));
    }
}

}  // namespace

std::optional<std::size_t> matched_binding(const HandlerContract& contract, const MatchStmt& match) {
    const auto* ident = match.kind == MatchKind::Trait ? std::get_if<IdentExpr>(&match.subject->expr) : nullptr;
    if (ident == nullptr || ident->resolved_entity_id.has_value()) {
        return std::nullopt;
    }
    const auto found = std::ranges::find(contract.pair_bindings, ident->name, &RelationBinding::name);
    return found == contract.pair_bindings.end()
               ? std::nullopt
               : std::optional{static_cast<std::size_t>(found - contract.pair_bindings.begin())};
}

const FieldAccess& all_fields() {
    static const FieldAccess value{.all = true, .fields = {}};
    return value;
}

FieldAccess declared_fields(const ResolvedTrait* declaration) {
    if (declaration == nullptr) {
        return all_fields();
    }
    FieldAccess access;
    for (const auto& field : declaration->fields) {
        access.fields.insert(field.name);
    }
    return access;
}

const FieldAccess& field_access(const std::unordered_map<SymbolId, FieldAccess>& table, const SymbolId& trait) {
    const auto found = table.find(trait);
    return found == table.end() ? all_fields() : found->second;
}

std::optional<FieldAccess> overlapping_fields(const FieldAccess& left, const FieldAccess& right) {
    if (left.all) {
        return right.all || !right.fields.empty() ? std::optional(right) : std::nullopt;
    }
    if (right.all) {
        return left.fields.empty() ? std::nullopt : std::optional(left);
    }
    FieldAccess shared;
    std::ranges::set_intersection(left.fields, right.fields, std::inserter(shared.fields, shared.fields.end()));
    return shared.fields.empty() ? std::nullopt : std::optional(shared);
}

bool clause_reads_written(const std::unordered_map<SymbolId, FieldAccess>& reads,
                          const std::unordered_map<SymbolId, FieldAccess>& writes) {
    return std::ranges::any_of(reads, [&writes](const auto& read) {
        const auto write = writes.find(read.first);
        return write != writes.end() && overlapping_fields(read.second, write->second).has_value();
    });
}

void merge_field_access(FieldAccess& into, const FieldAccess& from) {
    if (into.all || from.all) {
        into = all_fields();
        return;
    }
    into.fields.insert(from.fields.begin(), from.fields.end());
}

// Rows write traits, never input state, so input read by one row is the same for every other row.
static bool effects_show_row_order(const HandlerContract& contract) {
    return !contract.effect_acts.empty() ||
           std::ranges::any_of(contract.effects, [](const std::string& domain) { return domain != "input"; });
}

// Whether the rows of a pass leave their order in events, effects or named entities.
static bool rows_show_order(const HandlerContract& contract) {
    // The named entity may itself be a row, so reading a field the pass writes sees earlier rows' writes.
    const auto reads_own_write = std::ranges::any_of(contract.named_reads, [&](const auto& entity_entry) {
        return std::ranges::any_of(entity_entry.second, [&](const auto& trait_entry) {
            return contract.writes.contains(trait_entry.first) &&
                   overlapping_fields(trait_entry.second, field_access(contract.write_fields, trait_entry.first))
                       .has_value();
        });
    });
    return !contract.emits.empty() || effects_show_row_order(contract) || !contract.named_writes.empty() ||
           reads_own_write || contract.observes_own_projection();
}

IterationOrder derive_iteration_order(const HandlerContract& contract, bool unordered_limit) {
    if (contract.domain_kind != HandlerDomainKind::Unary) {
        return IterationOrder::Free;
    }
    if (unordered_limit || rows_show_order(contract)) {
        return IterationOrder::Creation;
    }
    if (contract.commands.empty()) {
        return IterationOrder::Free;
    }
    return std::ranges::all_of(contract.commands, changes_own_row_trait) ? IterationOrder::SelfCommands
                                                                         : IterationOrder::Creation;
}

bool own_row_command(const InferredHandlerCommand& command) {
    return !command.entities.empty() && std::ranges::all_of(command.entities, [](const EntityTarget& entity) {
        return entity.kind == EntityTargetKind::Self;
    });
}

static bool changes_trait(const InferredHandlerCommand& command) {
    return (command.kind == HandlerCommandKind::Add || command.kind == HandlerCommandKind::Remove) &&
           command.target.has_value() &&
           (command.target->kind == SymbolKind::Trait || command.target->kind == SymbolKind::State);
}

bool changes_own_row_trait(const InferredHandlerCommand& command) {
    return changes_trait(command) && own_row_command(command);
}

namespace {

void record_unobserved_read(HandlerContract& contract,
                            const SymbolId& trait,
                            const std::optional<std::string>& field,
                            const ResolvedTrait* declaration) {
    contract.reads.insert(trait);
    add_field_access(contract.read_fields[trait], field, declaration);
}

void record_named_requirement(HandlerContract& contract,
                              const NamedTraitRef& ref,
                              const std::optional<std::string>& field,
                              const ResolvedTrait* declaration) {
    const NamedRequirement requirement{.entity = ref.entity, .trait = ref.trait};
    if (!std::ranges::contains(contract.named_requirements, requirement)) {
        contract.named_requirements.push_back(requirement);
    }
    add_field_access(contract.named_reads[ref.entity][ref.trait], field, declaration);
}

bool accumulates(const ResolvedTrait* declaration, const std::string& field) {
    const auto* found = declaration == nullptr ? nullptr : find_field_in(declaration->fields, field);
    if (found == nullptr) {
        return false;
    }
    const auto kind = found->type.kind;
    return kind == TypeKind::Int || kind == TypeKind::Float || kind == TypeKind::Duration || kind == TypeKind::Vec2 ||
           kind == TypeKind::Vec3;
}

}  // namespace

std::string write_kind_name(const FieldWriteKind& kind) {
    switch (kind.kind) {
        case WriteKind::Assign:
            return "Assign";
        case WriteKind::Accum:
            return "Accum";
        case WriteKind::General:
            return "General";
        case WriteKind::Join:
            break;
    }
    switch (kind.op) {
        case JoinOp::Max:
            return "Join max";
        case JoinOp::Min:
            return "Join min";
        case JoinOp::Or:
            return "Join or";
        case JoinOp::And:
            return "Join and";
    }
    std::unreachable();
}

FieldWriteKind assignment_write_kind(const VarAssign& assign) {
    return classify_assignment(assign).kind;
}

bool writes_commute(const FieldWriteKind& left, const FieldWriteKind& right) {
    return left == right && (left.kind == WriteKind::Accum || left.kind == WriteKind::Join);
}

static void record_row_access(HandlerContract& contract, const SymbolId& trait, bool own_row) {
    (own_row ? contract.own_row_traits : contract.other_row_traits).insert(trait);
}

void record_read(HandlerContract& contract,
                 const SymbolId& trait,
                 const std::optional<std::string>& field,
                 const ResolvedTrait* declaration,
                 const ExprNode* site,
                 bool own_row) {
    record_unobserved_read(contract, trait, field, declaration);
    record_row_access(contract, trait, own_row);
    add_field_access(contract.observed_reads[trait], field, declaration);
    if (site != nullptr && field.has_value()) {
        site->field_read = TraitFieldRef{.trait = trait, .field = field};
    } else {
        contract.untracked_accesses.push_back(TraitFieldRef{.trait = trait, .field = field});
    }
}

void record_write(HandlerContract& contract,
                  const SymbolId& trait,
                  const std::optional<std::string>& field,
                  const ResolvedTrait* declaration,
                  FieldWriteKind kind,
                  bool own_row) {
    record_unobserved_read(contract, trait, field, declaration);
    record_row_access(contract, trait, own_row);
    if (!field.has_value()) {
        contract.untracked_accesses.push_back(TraitFieldRef{.trait = trait, .field = std::nullopt});
    }
    contract.writes.insert(trait);
    auto& access = contract.write_fields[trait];
    add_field_access(access, field, declaration);
    if (access.all) {
        contract.write_kinds.erase(trait);
        return;
    }
    if (kind.kind == WriteKind::Accum && !accumulates(declaration, *field)) {
        kind = FieldWriteKind{};
    }
    const auto [entry, inserted] = contract.write_kinds[trait].try_emplace(*field, kind);
    if (!inserted && entry->second != kind) {
        entry->second = FieldWriteKind{};
    }
}

void record_named_read(HandlerContract& contract,
                       const NamedTraitRef& ref,
                       const std::optional<std::string>& field,
                       const ResolvedTrait* declaration,
                       const ExprNode* site) {
    record_named_requirement(contract, ref, field, declaration);
    record_read(contract, ref.trait, field, declaration, site);
}

void record_named_write(HandlerContract& contract,
                        const NamedTraitRef& ref,
                        const std::optional<std::string>& field,
                        const ResolvedTrait* declaration,
                        FieldWriteKind kind) {
    record_named_requirement(contract, ref, field, declaration);
    add_field_access(contract.named_writes[ref.entity][ref.trait], field, declaration);
    record_write(contract, ref.trait, field, declaration, kind);
}

void record_assignment(HandlerContract& contract,
                       const VarAssign& assign,
                       const SymbolId& trait,
                       const std::optional<std::string>& field,
                       bool own_row) {
    if (field.has_value()) {
        contract.assignment_sites.emplace_back(
            &assign, AccumulationTarget{.trait = trait, .field = *field, .own_row = own_row});
    }
}

namespace {

// A write whose value reads no old value of its field: a plain assignment, or a bool literal, which
// is a join step and an overwrite at once.
bool overwrites(const VarAssign& assign) {
    const auto form = classify_assignment(assign);
    return form.walked == assign.value.get() &&
           (form.kind.kind == WriteKind::Assign || form.kind.kind == WriteKind::Join);
}

// Overwrites of one field that differ in kind are still overwrites.
void merge_overwrites(HandlerContract& contract) {
    std::map<FieldWriteKind*, bool> all_overwrite;
    for (const auto& [assign, target] : contract.assignment_sites) {
        const auto fields = contract.write_kinds.find(target.trait);
        if (fields == contract.write_kinds.end()) {
            continue;
        }
        const auto kind = fields->second.find(target.field);
        if (kind == fields->second.end() || kind->second.kind != WriteKind::General) {
            continue;
        }
        auto& overwriting = all_overwrite.try_emplace(&kind->second, true).first->second;
        overwriting       = overwriting && overwrites(*assign);
    }
    for (const auto& [kind, overwriting] : all_overwrite) {
        if (overwriting) {
            *kind = FieldWriteKind{.kind = WriteKind::Assign};
        }
    }
}

}  // namespace

void finalize_write_kinds(HandlerContract& contract) {
    merge_overwrites(contract);
    for (auto& [trait, fields] : contract.write_kinds) {
        const auto observed = contract.observed_reads.find(trait);
        if (observed == contract.observed_reads.end()) {
            continue;
        }
        for (auto& [field, kind] : fields) {
            if (observed->second.covers(field)) {
                kind = FieldWriteKind{};
            }
        }
    }
    contract.observed_reads.clear();
    for (auto& [assign, target] : contract.assignment_sites) {
        if (write_kind(contract, target.trait, target.field).kind == WriteKind::Accum) {
            assign->accumulation = std::move(target);
            assign->field_write.reset();
        } else {
            assign->field_write = TraitFieldRef{.trait = target.trait, .field = target.field};
            assign->accumulation.reset();
        }
    }
    contract.assignment_sites.clear();
}

void finalize_own_row_traits(HandlerContract& contract) {
    std::erase_if(contract.own_row_traits, [&](const SymbolId& trait) {
        return contract.other_row_traits.contains(trait);
    });
    contract.other_row_traits.clear();
}

FieldWriteKind write_kind(const HandlerContract& contract, const SymbolId& trait, const std::string& field) {
    const auto fields = contract.write_kinds.find(trait);
    if (fields == contract.write_kinds.end()) {
        return FieldWriteKind{};
    }
    const auto found = fields->second.find(field);
    return found == fields->second.end() ? FieldWriteKind{} : found->second;
}

namespace {

auto entity_target_key(const EntityTarget& target) {
    return std::tuple(target.kind,
                      target.binding_index,
                      target.symbol.has_value() ? make_canonical_id(*target.symbol) : std::string{});
}

FeedNode& innermost_feed(HandlerContract& contract) {
    auto* open = &contract.feed;
    for (std::size_t depth = 0; depth < contract.open_feed_depth; ++depth) {
        open = &open->children.back();
    }
    return *open;
}

}  // namespace

void add_feed_site(HandlerContract& contract, FeedNode site) {
    auto& open = innermost_feed(contract);
    // Adding or removing a trait a second time in one sequence delivers nothing new.
    const bool idempotent = site.kind == FeedKind::Command &&
                            (site.command == HandlerCommandKind::Add || site.command == HandlerCommandKind::Remove);
    if (idempotent && open.kind != FeedKind::Alt && std::ranges::contains(open.children, site)) {
        return;
    }
    open.children.push_back(std::move(site));
}

void begin_feed(HandlerContract& contract, FeedKind kind) {
    auto& open = innermost_feed(contract);
    open.children.push_back(FeedNode{.kind = kind});
    ++contract.open_feed_depth;
}

void end_feed(HandlerContract& contract, bool returns) {
    --contract.open_feed_depth;
    auto& parent   = innermost_feed(contract);
    auto& closed   = parent.children.back();
    closed.returns = returns;
    // An empty branch still marks a path through its Alt; an Alt with only empty branches feeds nothing.
    const bool empty = std::ranges::all_of(closed.children, [](const FeedNode& child) {
        return child.kind == FeedKind::Seq && child.children.empty();
    });
    if (empty && parent.kind != FeedKind::Alt) {
        parent.children.pop_back();
    }
}

void add_projection(HandlerContract& contract, const SymbolId& trait, EntityTarget entity, const FieldAccess& fields) {
    auto& projections = contract.projections;
    auto existing     = std::ranges::find(projections, trait, &InferredProjection::trait);
    if (existing == projections.end()) {
        projections.push_back(InferredProjection{.trait = trait});
        existing = std::prev(projections.end());
    }
    insert_entity_target(existing->entities, std::move(entity));
    merge_field_access(existing->fields, fields);
}

void insert_entity_target(std::vector<EntityTarget>& targets, EntityTarget target) {
    const auto position = std::ranges::lower_bound(targets, entity_target_key(target), {}, entity_target_key);
    if (position == targets.end() || *position != target) {
        targets.insert(position, std::move(target));
    }
}

bool SemanticAnalyzer::names_parent_link(const std::vector<ArchetypeTraitEntry>& entries) const {
    const auto core = make_symbol_id(SymbolKind::Trait, "std.core", "Parent");
    return std::ranges::any_of(entries, [&](const ArchetypeTraitEntry& entry) {
        const auto& trait = entry.resolved_trait_id;
        return trait.has_value() && is_hierarchy_trait(*trait) &&
               (*trait == core || find_resolved_trait(core) == nullptr);
    });
}

bool SemanticAnalyzer::names_parent_link(const std::vector<ChildOverrideNode>& children) const {
    return std::ranges::any_of(children, [&](const ChildOverrideNode& child) {
        return names_parent_link(child.traits) || names_parent_link(child.children);
    });
}

template <typename Spawn>
void SemanticAnalyzer::add_spawn_command(HandlerContract& contract, const Spawn& spawn) const {
    auto& command = add_contract_command(contract, HandlerCommandKind::Spawn, spawn.resolved_template_id, std::nullopt);
    if (!std::ranges::contains(command.sites, spawn.location)) {
        command.sites.push_back(spawn.location);
    }
    command.attaches = command.attaches || names_parent_link(spawn.overrides) || names_parent_link(spawn.child_overrides);
}

InferredHandlerCommand& SemanticAnalyzer::add_contract_command(HandlerContract& contract,
                                                               HandlerCommandKind kind,
                                                               std::optional<SymbolId> target,
                                                               std::optional<EntityTarget> entity,
                                                               const FieldAccess& patched) {
    auto existing      = std::ranges::find_if(contract.commands, [&](const InferredHandlerCommand& command) {
        return command.kind == kind && command.target == target;
    });
    const bool assigns = kind == HandlerCommandKind::Add || kind == HandlerCommandKind::Set;
    if (existing == contract.commands.end()) {
        contract.commands.push_back(InferredHandlerCommand{
            .kind = kind, .target = std::move(target), .patched = assigns ? std::optional(patched) : std::nullopt});
        existing = std::prev(contract.commands.end());
    } else if (assigns) {
        merge_field_access(*existing->patched, patched);
    }
    if (entity.has_value()) {
        insert_entity_target(existing->entities, std::move(*entity));
    }
    if (kind == HandlerCommandKind::Spawn || kind == HandlerCommandKind::Add || kind == HandlerCommandKind::Remove) {
        add_feed_site(contract, FeedNode{.kind = FeedKind::Command, .symbol = existing->target, .command = kind});
    }
    return *existing;
}

static void record_world_scan(HandlerContract& contract,
                              const std::optional<SymbolId>& callee,
                              const std::vector<QueryFilterPredicate>& filters,
                              const SourceLocation& location) {
    if (!callee.has_value() || native_is_world_scan(make_canonical_id(*callee)) != true) {
        return;
    }
    WorldScan scan{.callee = *callee, .location = location};
    for (const auto& filter : filters) {
        if (filter.resolved_trait_id.has_value() && !filter.negated) {
            scan.filter.push_back(*filter.resolved_trait_id);
        }
    }
    contract.world_scans.push_back(std::move(scan));
}

static void record_ordered_query(HandlerContract& contract,
                                 const std::optional<SymbolId>& callee,
                                 const std::vector<QueryFilterPredicate>& filters) {
    if (!callee.has_value() || !native_sees_creation_order(make_canonical_id(*callee))) {
        return;
    }
    OrderedQuery query{.callee = *callee};
    for (const auto& filter : filters) {
        if (filter.resolved_trait_id.has_value()) {
            (filter.negated ? query.excluded : query.required).push_back(*filter.resolved_trait_id);
        }
    }
    if (!std::ranges::contains(contract.ordered_queries, query)) {
        contract.ordered_queries.push_back(std::move(query));
    }
}

bool SemanticAnalyzer::binding_carries(const HandlerContract& contract,
                                       const std::string& name,
                                       std::optional<bool> from_endpoint,
                                       const SymbolId& trait) const {
    const auto binding = std::ranges::find(contract.pair_bindings, name, &RelationBinding::name);
    if (binding == contract.pair_bindings.end()) {
        return false;
    }
    if (!from_endpoint.has_value()) {
        return std::ranges::contains(binding->required_traits, trait);
    }
    const auto* relation = binding->relation.has_value() ? find_resolved_relation(*binding->relation) : nullptr;
    return relation != nullptr && (*from_endpoint ? relation->from : relation->to).trait == trait;
}

bool SemanticAnalyzer::surely_carries(const HandlerContract& contract,
                                      const ExprNode& entity,
                                      const LocalNames& locals,
                                      const SymbolId& trait) const {
    if (std::holds_alternative<SelfExpr>(entity.expr)) {
        return contract.domain_kind == HandlerDomainKind::Unary && std::ranges::contains(contract.selection, trait);
    }
    const auto* member = std::get_if<MemberExpr>(&entity.expr);
    const auto* ident  = std::get_if<IdentExpr>(member == nullptr ? &entity.expr : &member->object->expr);
    // The binding names themselves are in `locals`.
    if (ident == nullptr || locals.contains(local_shadow_key(ident->name))) {
        return false;
    }
    const auto endpoint = row_endpoint(entity, ident->name);
    return (member == nullptr || endpoint.has_value()) && binding_carries(contract, ident->name, endpoint, trait);
}

// An end is sure only when every row command of the handler names a sure entity there.
void SemanticAnalyzer::add_row_command(HandlerContract& contract,
                                       const SymbolId& relation,
                                       const FieldAccess& fields,
                                       const SureEnds& sure) {
    const bool first = std::ranges::none_of(contract.commands, [&](const InferredHandlerCommand& command) {
        return command.kind == HandlerCommandKind::Add && command.target == relation;
    });
    auto& command     = add_contract_command(contract, HandlerCommandKind::Add, relation, std::nullopt, fields);
    command.sure_ends = SureEnds{.from = sure.from && (first || command.sure_ends.from),
                                 .to   = sure.to && (first || command.sure_ends.to)};
}

void SemanticAnalyzer::add_contract_call_effects(HandlerContract& contract,
                                                 const std::optional<SymbolId>& callee) const {
    if (!callee.has_value()) {
        return;
    }
    const auto callee_id = make_canonical_id(*callee);
    if (native_creation(callee_id) != nullptr) {
        auto& spawns         = contract.native_spawns;
        const auto canonical = [](const SymbolId& symbol) { return make_canonical_id(symbol); };
        const auto position  = std::ranges::lower_bound(spawns, callee_id, {}, canonical);
        if (position == spawns.end() || *position != *callee) {
            spawns.insert(position, *callee);
        }
        add_feed_site(contract, FeedNode{.kind = FeedKind::NativeSpawn, .symbol = callee});
    }
    const auto* function = find_resolved_func(*callee);
    if (function == nullptr || !function->is_extern) {
        return;
    }
    const auto effects = extern_call_effects(*callee, *function);
    contract.effects.insert(effects.observes.begin(), effects.observes.end());
    contract.effect_acts.insert(effects.acts.begin(), effects.acts.end());
    if (!function->effect_summary.has_value()) {
        return;
    }
    if (const auto* reads = native_field_reads(callee_id); reads != nullptr) {
        for (const auto& read : *reads) {
            const auto trait = make_symbol_id(SymbolKind::Trait, std::string(read.module), std::string(read.trait));
            record_read(contract, trait, std::string(read.field), find_resolved_trait(trait), nullptr);
        }
    }
}

void SemanticAnalyzer::walk_expression_reads(  // NOLINT(readability-function-cognitive-complexity) -- exhaustive
                                               // per-ExprNode-kind dispatch, the same shape as the already-NOLINT'd
                                               // resolve_expr
    const ExprNode& expr,
    const LocalNames& locals,
    HandlerContract& contract,
    const std::function<bool(const ExprNode&, const LocalNames&)>& resolve_read) const {
    if (const auto path = trait_field_path(expr);
        path.has_value() && record_trait_access_read(contract, *path->first, path->second, expr)) {
        if (path->first->link_target.has_value()) {
            walk_expression_reads(*path->first->object, locals, contract, resolve_read);
        }
        for (const auto& key : path->first->cell_keys) {
            walk_expression_reads(*key, locals, contract, resolve_read);
        }
        return;
    }
    if (const auto* access = std::get_if<TraitAccessExpr>(&expr.expr)) {
        walk_expression_reads(*access->object, locals, contract, resolve_read);
        return;
    }
    if (resolve_read(expr, locals)) {
        return;
    }
    auto visit = [&](const ExprNode& child, const LocalNames& child_locals) {
        walk_expression_reads(child, child_locals, contract, resolve_read);
    };
    std::function<void(const std::vector<ChildOverrideNode>&, const LocalNames&)> visit_child_overrides;
    visit_child_overrides = [&](const std::vector<ChildOverrideNode>& overrides, const LocalNames& child_locals) {
        for (const auto& child : overrides) {
            for (const auto& trait : child.traits) {
                for (const auto& field : trait.assignments) {
                    visit(*field.value, child_locals);
                }
            }
            visit_child_overrides(child.children, child_locals);
        }
    };
    std::visit(
        [&](const auto& node) {  // NOLINT(readability-function-cognitive-complexity) -- exhaustive per-ExprNode-kind dispatch
            using E = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<E, IdentExpr>) {
                // handled (or intentionally ignored) by resolve_read above
            } else if constexpr (std::is_same_v<E, BinaryExpr>) {
                visit(*node.left, locals);
                visit(*node.right, locals);
            } else if constexpr (std::is_same_v<E, UnaryExpr>) {
                visit(*node.operand, locals);
            } else if constexpr (std::is_same_v<E, CallExpr>) {
                add_contract_call_effects(contract, node.resolved_callee_id);
                if (is_older_call(node)) {
                    contract.older_calls.push_back(node.location);
                }
                record_world_scan(contract, node.resolved_callee_id, {}, node.location);
                record_ordered_query(contract, node.resolved_callee_id, {});
                const auto* function =
                    node.resolved_callee_id.has_value() ? find_resolved_func(*node.resolved_callee_id) : nullptr;
                const auto params = function == nullptr ? std::span<const ResolvedParam>{} : function->params;
                for (std::size_t index = 0; index < node.args.size(); ++index) {
                    if (index < params.size() && params[index].type.kind == TypeKind::TraitRef) {
                        walk_reference_argument(*node.args[index], params[index], locals, contract, resolve_read);
                    } else {
                        visit(*node.args[index], locals);
                    }
                }
            } else if constexpr (std::is_same_v<E, MemberExpr>) {
                // Not resolved directly by resolve_read above; walk the object.
                visit(*node.object, locals);
            } else if constexpr (std::is_same_v<E, MatchExpr>) {
                visit(*node.subject, locals);
                for (const auto& arm : node.arms) {
                    visit(*arm.pattern, locals);
                    visit(*arm.body, locals);
                }
            } else if constexpr (std::is_same_v<E, IfExpr>) {
                visit(*node.condition, locals);
                visit(*node.then_expr, locals);
                visit(*node.else_expr, locals);
            } else if constexpr (std::is_same_v<E, ListExpr>) {
                for (const auto& element : node.elements) {
                    visit(*element, locals);
                }
            } else if constexpr (std::is_same_v<E, SpawnExpr>) {
                add_spawn_command(contract, node);
                for (const auto& argument : node.arguments.values) {
                    visit(*argument.value, locals);
                }
                for (const auto& override_entry : node.overrides) {
                    for (const auto& field : override_entry.assignments) {
                        visit(*field.value, locals);
                    }
                }
                visit_child_overrides(node.child_overrides, locals);
            } else if constexpr (std::is_same_v<E, QueryCallExpr>) {
                add_contract_call_effects(contract, node.resolved_callee_id);
                record_world_scan(contract, node.resolved_callee_id, node.filters, node.location);
                record_ordered_query(contract, node.resolved_callee_id, node.filters);
                for (const auto& filter : node.filters) {
                    if (filter.resolved_trait_id.has_value()) {
                        contract.observed_membership.insert(*filter.resolved_trait_id);
                    }
                }
                for (const auto& arg : node.named_args) {
                    visit(*arg.value, locals);
                }
            } else if constexpr (std::is_same_v<E, RelationTestExpr>) {
                record_relation_read(contract, node.relation, std::nullopt);
                for_each_relation_end(node, [&](const ExprNode& end) { visit(end, locals); });
            }
        },
        expr.expr);
}

// A trait argument reads, through its own access path, the fields its parameter reads in the callee.
void SemanticAnalyzer::walk_reference_argument(
    const ExprNode& arg,
    const ResolvedParam& param,
    const LocalNames& locals,
    HandlerContract& contract,
    const std::function<bool(const ExprNode&, const LocalNames&)>& resolve_read) const {
    const auto* trait = find_resolved_trait(*param.type.symbol_id);
    if (trait == nullptr || trait->fields.empty() || reference_field_read(arg, trait->fields.front().name) == nullptr) {
        walk_expression_reads(arg, locals, contract, resolve_read);
        return;
    }
    std::vector<std::string> fields(param.reads.fields.begin(), param.reads.fields.end());
    if (param.reads.all) {
        fields.clear();
        std::ranges::transform(trait->fields, std::back_inserter(fields), &ResolvedField::name);
    }
    // An argument the callee never reads still gets the checks an inline read would.
    HandlerContract unread;
    auto& target = fields.empty() ? unread : contract;
    if (fields.empty()) {
        fields.push_back(trait->fields.front().name);
    }
    for (const auto& field : fields) {
        const auto read = reference_field_read(arg, field);
        walk_expression_reads(*read, locals, target, resolve_read);
        // The callee reads storage directly, with no settle call at a site.
        if (read->field_read.has_value()) {
            target.untracked_accesses.push_back(*read->field_read);
        }
    }
}

// Each trait parameter's reads: its own `p.field` reads plus those of every func it is passed to.
void SemanticAnalyzer::derive_parameter_reads(const ProgramNode& program) {
    std::unordered_map<std::string, const FuncNode*> bodies;
    for (const auto& decl : program.declarations) {
        if (const auto* func = std::get_if<FuncNode>(&decl); func != nullptr && !func->is_extern) {
            bodies.emplace(func->name, func);
        }
    }
    std::unordered_set<std::string> derived;
    std::function<void(const std::string&)> derive = [&](const std::string& name) {
        const auto body = bodies.find(name);
        if (body == bodies.end() || !derived.insert(name).second) {
            return;
        }
        auto& params      = result_.funcs.at(name).params;
        const auto record = [&](const ExprNode& expr, const LocalNames& locals) {
            if (const auto* call = std::get_if<CallExpr>(&expr.expr);
                call != nullptr && call->resolved_callee_id.has_value() &&
                call->resolved_callee_id->module == current_module_id_) {
                derive(call->resolved_callee_id->local_name);
            }
            const auto* member = std::get_if<MemberExpr>(&expr.expr);
            const auto* owner  = member == nullptr ? nullptr : std::get_if<IdentExpr>(&member->object->expr);
            const auto param   = owner == nullptr || locals.contains(owner->name)
                                     ? params.end()
                                     : std::ranges::find(params, owner->name, &ResolvedParam::name);
            if (param == params.end() || param->type.kind != TypeKind::TraitRef) {
                return false;
            }
            param->reads.fields.insert(member->member);
            return true;
        };
        InferredHandlerContract scratch;
        walk_handler_body(
            body->second->body, {}, scratch, record, [](const VarAssign&, const LocalNames&) {}, [](const SymbolId&, const EntityTarget&) {});
    };
    for (const auto& name : bodies | std::views::keys) {
        derive(name);
    }
}

bool SemanticAnalyzer::record_trait_access_read(HandlerContract& contract,
                                                const TraitAccessExpr& access,
                                                const std::vector<std::string>& fields,
                                                const ExprNode& site) const {
    if (access.link_target.has_value()) {
        record_read(contract, *access.link_target, segment_at(fields, 0), find_resolved_trait(*access.link_target), &site);
        contract.observed_membership.insert(*access.link_target);
        return true;
    }
    if (!access.resolved_trait_id.has_value()) {
        return false;
    }
    const auto* declaration = find_resolved_trait(*access.resolved_trait_id);
    if (access.carrier_self || access.short_form) {
        record_read(contract, *access.resolved_trait_id, segment_at(fields, 0), declaration, &site, access.carrier_self);
        return true;
    }
    if (const auto named = access.named_ref(); named.has_value()) {
        record_named_read(contract, *named, segment_at(fields, 0), declaration, &site);
        return true;
    }
    if (!access.pair_binding_index.has_value()) {
        return false;
    }
    add_bound_read(contract, *access.pair_binding_index, *access.resolved_trait_id);
    record_read(contract, *access.resolved_trait_id, segment_at(fields, 0), declaration, &site);
    return true;
}

struct SemanticAnalyzer::HandlerBodyVisitor {
    const SemanticAnalyzer* analyzer = nullptr;
    LocalNames* locals;
    InferredHandlerContract* contract;
    std::reference_wrapper<const std::function<void(const ExprNode&, const LocalNames&)>> visit_expr;
    std::reference_wrapper<const std::function<void(const std::vector<ChildOverrideNode>&, const LocalNames&)>>
        visit_child_overrides;
    std::reference_wrapper<const std::function<void(const std::vector<std::unique_ptr<StmtNode>>&, LocalNames)>>
        visit_stmts;
    std::reference_wrapper<const std::function<bool(const ExprNode&, const LocalNames&)>> resolve_read;
    std::reference_wrapper<const std::function<void(const VarAssign&, const LocalNames&)>> handle_var_assign;
    std::reference_wrapper<const std::function<void(const SymbolId&, const EntityTarget&)>> on_project_trait;
    // Handler-wide: a name bound more than once maps to nullopt.
    std::unordered_map<std::string, std::optional<SymbolId>>* spawned_locals;
    // Handler-wide: an immutable local holding one scan's result, by scan index.
    std::unordered_map<std::string, std::size_t>* scan_locals;

    template <typename Node>
    void operator()(const Node& /*node*/) const {}

    // The world scan `expr` yields, when the walk of `expr` just recorded it at `first`.
    [[nodiscard]] std::optional<std::size_t> scan_result(const ExprNode& expr, std::size_t first) const {
        if (const auto* ident = std::get_if<IdentExpr>(&expr.expr)) {
            const auto local = scan_locals->find(ident->name);
            return local == scan_locals->end() ? std::nullopt : std::optional{local->second};
        }
        const auto* query = std::get_if<QueryCallExpr>(&expr.expr);
        const auto* call  = std::get_if<CallExpr>(&expr.expr);
        if ((query == nullptr && call == nullptr) || first == contract->world_scans.size()) {
            return std::nullopt;
        }
        const auto& location = query != nullptr ? query->location : call->location;
        return contract->world_scans[first].location == location ? std::optional{first} : std::nullopt;
    }

    void operator()(const LetStmt& node) const {
        const auto first_scan = contract->world_scans.size();
        visit_expr(*node.value, *locals);
        scan_locals->erase(node.name);
        if (const auto scan = scan_result(*node.value, first_scan); scan.has_value() && !node.is_mutable) {
            scan_locals->emplace(node.name, *scan);
        }
        locals->insert(node.name);
        locals->insert(local_shadow_key(node.name));
        const auto* spawn = std::get_if<SpawnExpr>(&node.value->expr);
        bind_local(node.name, spawn != nullptr && !node.is_mutable ? spawn->resolved_template_id : std::nullopt);
    }

    // A local names one spawned template only while it has a single immutable binding.
    void bind_local(const std::string& name, const std::optional<SymbolId>& spawned) const {
        const auto [entry, inserted] = spawned_locals->try_emplace(name, spawned);
        if (!inserted) {
            entry->second.reset();
        }
    }

    [[nodiscard]] static EntityTarget unknown_entity() {
        return EntityTarget{.kind = EntityTargetKind::Unknown};
    }

    [[nodiscard]] EntityTarget entity_of(const std::optional<std::unique_ptr<ExprNode>>& target) const {
        if (target.has_value()) {
            return entity_of(**target);
        }
        return contract->domain_kind == HandlerDomainKind::Unary ? EntityTarget{.kind = EntityTargetKind::Self}
                                                                  : unknown_entity();
    }

    [[nodiscard]] EntityTarget entity_of(const ExprNode& target) const {
        if (std::holds_alternative<SelfExpr>(target.expr)) {
            return entity_of(std::nullopt);
        }
        const auto* ident = std::get_if<IdentExpr>(&target.expr);
        if (ident == nullptr) {
            return unknown_entity();
        }
        if (ident->resolved_entity_id.has_value()) {
            return EntityTarget{.kind = EntityTargetKind::Named, .symbol = ident->resolved_entity_id};
        }
        if (const auto local = spawned_locals->find(ident->name); local != spawned_locals->end()) {
            return local->second.has_value() ? EntityTarget{.kind = EntityTargetKind::Spawned, .symbol = local->second}
                                             : unknown_entity();
        }
        return contract->domain_kind == HandlerDomainKind::Pair ? pair_binding_target(*contract, ident->name)
                                                                 : unknown_entity();
    }

    void operator()(const VarAssign& node) const {
        if (spawned_locals->contains(node.name)) {
            bind_local(node.name, std::nullopt);
        }
        const auto form = classify_assignment(node);
        visit_expr(*form.walked, *locals);
        const auto target = assign_trait_target(node);
        const auto named  = target.has_value() ? target->first->named_ref() : std::nullopt;
        if (target.has_value()) {
            for (const auto& key : target->first->cell_keys) {
                visit_expr(*key, *locals);
            }
        }
        if (target.has_value() && (target->first->carrier_self || target->first->short_form) &&
            target->first->resolved_trait_id.has_value()) {
            const auto& trait = *target->first->resolved_trait_id;
            const auto field  = segment_at(target->second, 0);
            const bool own    = target->first->carrier_self;
            record_write(*contract, trait, field, analyzer->find_resolved_trait(trait), form.kind, own);
            record_assignment(*contract, node, trait, field, own);
        } else if (named.has_value()) {
            const auto field = segment_at(target->second, 0);
            record_named_write(*contract, *named, field, analyzer->find_resolved_trait(named->trait), form.kind);
            record_assignment(*contract, node, named->trait, field, false);
        } else {
            handle_var_assign(node, *locals);
        }
    }

    void operator()(const EmitStmt& node) const {
        if (node.resolved_event_id.has_value()) {
            contract->emits.insert(*node.resolved_event_id);
            add_feed_site(*contract,
                          FeedNode{.kind     = FeedKind::Emit,
                                   .symbol   = node.resolved_event_id,
                                   .targeted = node.target.has_value()});
        }
        if (node.target.has_value()) {
            visit_expr(**node.target, *locals);
        }
        for (const auto& field : node.payload) {
            visit_expr(*field.value, *locals);
        }
    }

    void operator()(const SpawnStmt& node) const {
        analyzer->add_spawn_command(*contract, node);
        for (const auto& argument : node.arguments.values) {
            visit_expr(*argument.value, *locals);
        }
        for (const auto& override_entry : node.overrides) {
            for (const auto& field : override_entry.assignments) {
                visit_expr(*field.value, *locals);
            }
        }
        visit_child_overrides(node.child_overrides, *locals);
    }

    void operator()(const DestroyStmt& node) const {
        add_contract_command(*contract, HandlerCommandKind::Destroy, std::nullopt, entity_of(node.target_expr));
        if (node.target_expr.has_value()) {
            visit_expr(**node.target_expr, *locals);
        }
    }

    void operator()(const AddTraitStmt& node) const {
        const auto entity = entity_of(node.target_expr);
        add_contract_command(*contract,
                             HandlerCommandKind::Add,
                             node.resolved_trait_id,
                             entity,
                             declared_fields(node.resolved_trait_id.has_value()
                                                 ? analyzer->find_resolved_trait(*node.resolved_trait_id)
                                                 : nullptr));
        if (node.resolved_trait_id.has_value()) {
            analyzer->record_transition_sources(
                *contract, *node.resolved_trait_id, transition_sources(*node.resolved_trait_id, entity, node.location));
        }
        analyzer->record_state_writes(*contract, node.resolved_trait_id, entity.kind == EntityTargetKind::Self);
        for (const auto& field : node.args) {
            visit_expr(*field.value, *locals);
        }
        if (node.target_expr.has_value()) {
            visit_expr(**node.target_expr, *locals);
        }
    }

    // Only an `add` to the row's own entity or to a pair binding is narrowed by what the domain requires.
    [[nodiscard]] std::vector<TransitionSource> transition_sources(const SymbolId& variant,
                                                                   const EntityTarget& entity,
                                                                   const SourceLocation& location) const {
        if (entity.kind == EntityTargetKind::PairBinding) {
            const auto& binding = contract->pair_bindings.at(entity.binding_index);
            return analyzer->transition_sources(
                variant, binding.required_traits, binding.excluded_traits, nullptr, location);
        }
        if (entity.kind != EntityTargetKind::Self) {
            return analyzer->transition_sources(variant, {}, {}, nullptr, location);
        }
        const auto state = state_of_variant_trait(variant);
        const auto arm   = state.has_value() ? contract->arm_variants.find(*state) : contract->arm_variants.end();
        return analyzer->transition_sources(variant,
                                            contract->selection,
                                            contract->exclusion,
                                            arm == contract->arm_variants.end() ? nullptr : &arm->second,
                                            location);
    }

    void operator()(const RemoveTraitStmt& node) const {
        const auto entity = entity_of(node.target_expr);
        add_contract_command(*contract, HandlerCommandKind::Remove, node.resolved_trait_id, entity);
        analyzer->record_state_writes(*contract, node.resolved_trait_id, entity.kind == EntityTargetKind::Self);
        if (node.target_expr.has_value()) {
            visit_expr(**node.target_expr, *locals);
        }
    }

    void operator()(const SetTraitStmt& node) const {
        // The patch lands after the commit, so it is a command, not a write.
        const auto* declaration =
            node.resolved_trait_id.has_value() ? analyzer->find_resolved_trait(*node.resolved_trait_id) : nullptr;
        FieldAccess patched;
        for (const auto& field : node.args) {
            add_field_access(patched, field.name, declaration);
        }
        add_contract_command(*contract,
                             HandlerCommandKind::Set,
                             node.resolved_trait_id,
                             node.target_expr == nullptr ? unknown_entity() : entity_of(*node.target_expr),
                             patched);
        if (node.target_expr != nullptr) {
            visit_expr(*node.target_expr, *locals);
        }
        for (const auto& field : node.args) {
            visit_expr(*field.value, *locals);
        }
    }

    void operator()(const ProjectTraitStmt& node) const {
        if (node.resolved_trait_id.has_value()) {
            const auto target = entity_of(node.target_expr);
            FieldAccess named;
            for (const auto& field : node.args) {
                named.fields.insert(field.name);
            }
            on_project_trait(*node.resolved_trait_id, target);
            add_projection(*contract, *node.resolved_trait_id, target, named);
        }
        for (const auto& field : node.args) {
            visit_expr(*field.value, *locals);
        }
        if (node.target_expr.has_value()) {
            visit_expr(**node.target_expr, *locals);
        }
    }

    void operator()(const ReturnStmt& node) const {
        if (node.value.has_value()) {
            visit_expr(**node.value, *locals);
        }
    }

    void operator()(const ExprStmt& node) const {
        visit_expr(*node.expr, *locals);
    }

    void operator()(const IfStmt& node) const {
        visit_expr(*node.condition, *locals);
        begin_feed(*contract, FeedKind::Alt);
        visit_branch(node.then_body);
        for (const auto& branch : node.else_if_branches) {
            visit_expr(*branch.condition, *locals);
            visit_branch(branch.body);
        }
        visit_branch(node.else_body);
        end_feed(*contract);
    }

    void visit_branch(const std::vector<std::unique_ptr<StmtNode>>& body) const {
        begin_feed(*contract, FeedKind::Seq);
        visit_stmts(body, *locals);
        end_feed(*contract, block_always_returns(body));
    }

    void operator()(const ForeachStmt& node) const {
        const auto first_scan = contract->world_scans.size();
        visit_expr(*node.iterable, *locals);
        auto loop_locals = *locals;
        loop_locals.insert(node.var_name);
        loop_locals.insert(local_shadow_key(node.var_name));
        bind_local(node.var_name, std::nullopt);
        scan_locals->erase(node.var_name);
        const auto loop       = scan_result(*node.iterable, first_scan);
        const auto first_body = contract->world_scans.size();
        begin_feed(*contract, FeedKind::Many);
        visit_stmts(node.body, std::move(loop_locals));
        end_feed(*contract);
        for (auto& scan : contract->world_scans | std::views::drop(first_body)) {
            scan.enclosing = scan.enclosing.has_value() ? scan.enclosing : loop;
        }
    }

    // A relation row command lands at the commit: a command, not a read or write.
    void operator()(const AddRelationStmt& node) const {
        const auto* relation =
            node.resolved_relation_id.has_value() ? analyzer->find_resolved_relation(*node.resolved_relation_id) : nullptr;
        if (relation != nullptr) {
            const auto sure = [&](const ExprNode& entity, const ResolvedRelationEnd& end) {
                return analyzer->surely_carries(*contract, entity, *locals, end.trait);
            };
            analyzer->add_row_command(*contract,
                                      *node.resolved_relation_id,
                                      declared_fields(relation),
                                      SureEnds{.from = sure(*node.from, relation->from), .to = sure(*node.to, relation->to)});
        } else {
            add_contract_command(*contract, HandlerCommandKind::Add, node.resolved_relation_id, std::nullopt);
        }
        visit_row(node.from, node.to);
        for (const auto& field : node.args) {
            visit_expr(*field.value, *locals);
        }
    }

    void operator()(const RemoveRelationStmt& node) const {
        add_contract_command(*contract, HandlerCommandKind::Remove, node.resolved_relation_id, std::nullopt);
        visit_row(node.from, node.to);
    }

    void visit_row(const std::unique_ptr<ExprNode>& from, const std::unique_ptr<ExprNode>& to) const {
        for (const auto* end : {from.get(), to.get()}) {
            if (end != nullptr && !is_wildcard_pattern(*end)) {
                visit_expr(*end, *locals);
            }
        }
    }

    void operator()(const MatchStmt& node) const {
        visit_expr(*node.subject, *locals);
        begin_feed(*contract, FeedKind::Alt);
        const auto* state = matched_state(node);
        std::vector<std::string> named;
        for (const auto& arm : node.arms) {
            begin_feed(*contract, FeedKind::Seq);
            visit_narrowed_arm(node, arm, state, named);
            end_feed(*contract, block_always_returns(arm.body));
        }
        // No arm may match.
        begin_feed(*contract, FeedKind::Seq);
        end_feed(*contract);
        end_feed(*contract);
    }

    // The variants of `state` an arm leaves the row's entity in; `named` collects the arms seen so far.
    static std::vector<std::string> arm_variants_of(const ResolvedState& state,
                                                    const MatchStmtArm& arm,
                                                    std::vector<std::string>& named) {
        if (!arm.is_wildcard()) {
            named.push_back(variant_name_of_trait(*arm.resolved_trait_id));
            return {named.back()};
        }
        std::vector<std::string> allowed;
        for (const auto& variant : state.variants) {
            if (!std::ranges::contains(named, variant.name)) {
                allowed.push_back(variant.name);
            }
        }
        return allowed;
    }

    [[nodiscard]] const ResolvedState* matched_state(const MatchStmt& node) const {
        if (node.kind != MatchKind::State) {
            return nullptr;
        }
        const auto named_arm = std::ranges::find_if(node.arms, [](const MatchStmtArm& candidate) {
            return candidate.resolved_trait_id.has_value();
        });
        const auto* state =
            named_arm == node.arms.end() ? nullptr : analyzer->state_of_trait(named_arm->resolved_trait_id);
        return state != nullptr && state->symbol_id.has_value() ? state : nullptr;
    }

    // A state match subject is the row's own slot, so inside an arm its entity is in one of the arm's variants.
    void visit_narrowed_arm(const MatchStmt& node,
                            const MatchStmtArm& arm,
                            const ResolvedState* state,
                            std::vector<std::string>& named) const {
        if (state == nullptr || (!arm.is_wildcard() && !arm.resolved_trait_id.has_value())) {
            visit_arm(node, arm);
            return;
        }
        auto allowed    = arm_variants_of(*state, arm, named);
        auto& narrowing = contract->arm_variants;
        const auto& key = *state->symbol_id;
        auto outer      = narrowing.extract(key);
        if (!outer.empty()) {
            std::erase_if(allowed,
                          [&](const std::string& variant) { return !std::ranges::contains(outer.mapped(), variant); });
        }
        narrowing.emplace(key, std::move(allowed));
        visit_arm(node, arm);
        narrowing.erase(key);
        if (!outer.empty()) {
            narrowing.insert(std::move(outer));
        }
    }

    void visit_arm(const MatchStmt& node, const MatchStmtArm& arm) const {
        if (node.kind == MatchKind::Trait && arm.resolved_trait_id.has_value()) {
            record_read(*contract, *arm.resolved_trait_id, std::nullopt, nullptr);
            if (const auto binding = matched_binding(*contract, node); binding.has_value()) {
                add_bound_read(*contract, *binding, *arm.resolved_trait_id);
            }
        }
        if (node.kind == MatchKind::Value) {
            visit_expr(*arm.pattern, *locals);
        }
        if (analyzer->walk_aliased_arm(node, arm, *locals, *contract, resolve_read, handle_var_assign, on_project_trait)) {
            return;
        }
        auto arm_locals = *locals;
        if (arm.alias.has_value()) {
            arm_locals.insert(*arm.alias);
            arm_locals.insert(local_shadow_key(*arm.alias));
            bind_local(*arm.alias, std::nullopt);
        }
        visit_stmts(arm.body, std::move(arm_locals));
    }
};

void SemanticAnalyzer::walk_handler_body(  // NOLINT(readability-function-cognitive-complexity) -- the single
                                           // consolidated home for what used to be two independently-duplicated AST
                                           // walkers; see design.md task 3.1
    const std::vector<std::unique_ptr<StmtNode>>& body,
    LocalNames handler_locals,
    InferredHandlerContract& contract,
    const std::function<bool(const ExprNode&, const LocalNames&)>& resolve_read,
    const std::function<void(const VarAssign&, const LocalNames&)>& handle_var_assign,
    const std::function<void(const SymbolId&, const EntityTarget&)>& on_project_trait) const {
    std::function<void(const std::vector<ChildOverrideNode>&, const LocalNames&)> visit_child_overrides;
    std::function<void(const std::vector<std::unique_ptr<StmtNode>>&, LocalNames)> visit_stmts;
    const std::function<void(const ExprNode&, const LocalNames&)> visit_expr = [&](const ExprNode& expr,
                                                                                   const LocalNames& locals) {
        walk_expression_reads(expr, locals, contract, resolve_read);
    };
    visit_child_overrides = [&](const std::vector<ChildOverrideNode>& overrides, const LocalNames& locals) {
        for (const auto& child : overrides) {
            for (const auto& trait : child.traits) {
                for (const auto& field : trait.assignments) {
                    visit_expr(*field.value, locals);
                }
            }
            visit_child_overrides(child.children, locals);
        }
    };
    std::unordered_map<std::string, std::optional<SymbolId>> spawned_locals;
    std::unordered_map<std::string, std::size_t> scan_locals;
    visit_stmts = [&](const std::vector<std::unique_ptr<StmtNode>>& stmts, LocalNames locals) {
        for (const auto& stmt : stmts) {
            std::visit(HandlerBodyVisitor{.analyzer              = this,
                                          .locals                = &locals,
                                          .contract              = &contract,
                                          .visit_expr            = visit_expr,
                                          .visit_child_overrides = visit_child_overrides,
                                          .visit_stmts           = visit_stmts,
                                          .resolve_read          = resolve_read,
                                          .handle_var_assign     = handle_var_assign,
                                          .on_project_trait      = on_project_trait,
                                          .spawned_locals        = &spawned_locals,
                                          .scan_locals           = &scan_locals},
                       stmt->stmt);
        }
    };

    visit_stmts(body, std::move(handler_locals));
}

// A state or trait arm's alias names the matched trait, so reads and writes through it touch that
// trait. Returns false for any other arm, which the caller walks itself.
bool SemanticAnalyzer::walk_aliased_arm(const MatchStmt& match,
                                        const MatchStmtArm& arm,
                                        const LocalNames& locals,
                                        InferredHandlerContract& contract,
                                        const std::function<bool(const ExprNode&, const LocalNames&)>& resolve_read,
                                        const std::function<void(const VarAssign&, const LocalNames&)>& handle_var_assign,
                                        const std::function<void(const SymbolId&, const EntityTarget&)>& on_project_trait) const {
    const bool state = match.kind == MatchKind::State;
    if ((!state && match.kind != MatchKind::Trait) || !arm.alias.has_value() || !arm.resolved_trait_id.has_value()) {
        return false;
    }
    const auto& alias       = *arm.alias;
    const auto& variant     = *arm.resolved_trait_id;
    const auto* declaration = find_resolved_trait(variant);
    // A state subject is a filter alias: the row's own state in a unary handler, a pair binding's otherwise.
    // A trait subject is any entity.
    const bool own_row      = state && contract.domain_kind == HandlerDomainKind::Unary;
    const auto arm_read     = [&](const ExprNode& expr, const LocalNames& names) {
        if (names.contains(alias)) {
            return resolve_read(expr, names);
        }
        if (const auto* ident = std::get_if<IdentExpr>(&expr.expr); ident != nullptr && ident->name == alias) {
            record_read(contract, variant, std::nullopt, declaration, nullptr, own_row);
            return true;
        }
        const auto* member = std::get_if<MemberExpr>(&expr.expr);
        const auto* owner  = member == nullptr ? nullptr : std::get_if<IdentExpr>(&member->object->expr);
        if (owner != nullptr && owner->name == alias) {
            record_read(contract, variant, member->member, declaration, &expr, own_row);
            return true;
        }
        return resolve_read(expr, names);
    };
    const auto arm_assign = [&](const VarAssign& assign, const LocalNames& names) {
        if (assign.name == alias && !names.contains(alias)) {
            const auto kind  = classify_assignment(assign).kind;
            const auto field = segment_at(assign.path, 0);
            record_write(contract, variant, field, declaration, kind, own_row);
            record_assignment(contract, assign, variant, field, state);
            return;
        }
        handle_var_assign(assign, names);
    };
    auto arm_locals = locals;
    arm_locals.insert(local_shadow_key(alias));
    walk_handler_body(arm.body, std::move(arm_locals), contract, arm_read, arm_assign, on_project_trait);
    return true;
}

std::vector<TransitionSource> SemanticAnalyzer::transition_sources(const SymbolId& variant,
                                                                   std::span<const SymbolId> required,
                                                                   std::span<const SymbolId> excluded,
                                                                   const std::vector<std::string>* arm_variants,
                                                                   const SourceLocation& location) const {
    const auto state_id = state_of_variant_trait(variant);
    const auto* state   = state_of_trait(variant);
    if (!state_id.has_value() || state == nullptr || std::ranges::contains(excluded, state_slot_trait(*state_id))) {
        return {};
    }
    const auto in_state = [&](const SymbolId& trait) { return state_of_variant_trait(trait) == state_id; };
    const auto required_variant = std::ranges::find_if(required, in_state);
    const auto target           = variant_name_of_trait(variant);
    std::vector<TransitionSource> sources;
    for (const auto& candidate : state->variants) {
        const auto trait    = state_variant_trait(*state_id, candidate.name);
        const bool possible = !candidate.is_final && candidate.name != target &&
                              (required_variant == required.end() || *required_variant == trait) &&
                              !std::ranges::contains(excluded, trait) &&
                              (arm_variants == nullptr || std::ranges::contains(*arm_variants, candidate.name));
        if (possible) {
            sources.push_back(TransitionSource{.variant = candidate.name, .location = location});
        }
    }
    return sources;
}

void SemanticAnalyzer::record_transition_sources(HandlerContract& contract,
                                                 const SymbolId& variant,
                                                 const std::vector<TransitionSource>& sources) const {
    const auto command = std::ranges::find_if(contract.commands, [&](const InferredHandlerCommand& candidate) {
        return candidate.kind == HandlerCommandKind::Add && candidate.target == variant;
    });
    const auto* state = state_of_trait(variant);
    if (sources.empty() || command == contract.commands.end() || state == nullptr) {
        return;
    }
    for (const auto& source : sources) {
        if (!std::ranges::contains(command->sources, source.variant, &TransitionSource::variant)) {
            command->sources.push_back(source);
        }
    }
    std::ranges::sort(command->sources, {}, [&](const TransitionSource& source) {
        return state->variant_index(source.variant);
    });
}

void SemanticAnalyzer::record_state_writes(HandlerContract& contract,
                                           const std::optional<SymbolId>& trait,
                                           bool own_row) const {
    const auto* state = state_of_trait(trait);
    if (state == nullptr || !state->symbol_id.has_value()) {
        return;
    }
    const auto record = [&](const SymbolId& written) {
        record_write(contract, written, std::nullopt, find_resolved_trait(written), FieldWriteKind{}, own_row);
        contract.storage_writes.insert(written);
    };
    record(state_slot_trait(*state->symbol_id));
    for (const auto& variant : state->variants) {
        record(state_variant_trait(*state->symbol_id, variant.name));
    }
}

// Clause expressions the handler body walk never sees but whose binding reads
// still belong in the contract.
static std::vector<const ExprNode*> rule_clause_read_roots(const RuleNode& rule) {
    std::vector<const ExprNode*> roots;
    roots.reserve(rule.order_by.size());
    for (const auto& key : rule.order_by) {
        roots.push_back(key.expression.get());
    }
    if (rule.reduce.has_value()) {
        for_each_reducer_expr(*rule.reduce, [&roots](const ExprNode& expr) { roots.push_back(&expr); });
    }
    std::ranges::copy(keep_clause_roots(rule), std::back_inserter(roots));
    if (rule.limit.has_value()) {
        for_each_limit_count(*rule.limit, [&roots](const ExprNode& count) { roots.push_back(&count); });
    }
    if (rule.where_clause.has_value()) {
        for (const auto& predicate : rule.where_clause->predicates) {
            roots.push_back(predicate.get());
        }
    }
    return roots;
}

void SemanticAnalyzer::exclude_lost_link_holders(ProgramNode& program) {
    for (auto& decl : program.declarations) {
        auto* rule = std::get_if<RuleNode>(&decl);
        if (rule == nullptr || rule->pairs.has_value() || rule->rows.has_value()) {
            continue;
        }
        std::vector<SymbolId> markers;
        const auto note = [&](const ExprNode& root) {
            visit_expression(root, [&](const ExprNode& node) {
                const auto* access = std::get_if<TraitAccessExpr>(&node.expr);
                if (access == nullptr || !access->link_holder.has_value() ||
                    !std::ranges::contains(rule->filter.resolved_trait_ids, *access->link_holder)) {
                    return;
                }
                auto marker = lost_marker_symbol(*access->link_holder, access->link_field);
                if (!std::ranges::contains(markers, marker)) {
                    markers.push_back(std::move(marker));
                }
            });
        };
        for (const auto* root : rule_clause_read_roots(*rule)) {
            note(*root);
        }
        for (const auto& handler : rule->handlers) {
            for_each_statement_expression(handler.body, note);
        }
        for (auto& marker : markers) {
            if (std::ranges::contains(rule->exclude.resolved_trait_ids, marker)) {
                continue;
            }
            rule->exclude.entries.push_back(FilterEntry{.qualified_name    = make_canonical_id(marker),
                                                        .resolved_trait_id = marker,
                                                        .alias             = std::nullopt,
                                                        .location          = rule->location});
            rule->exclude.resolved_trait_ids.push_back(std::move(marker));
        }
    }
}

void SemanticAnalyzer::walk_clause_reads(
    const RuleNode& rule,
    const LocalNames& locals,
    InferredHandlerContract& contract,
    const std::function<bool(const ExprNode&, const LocalNames&)>& resolve_read) const {
    for (const auto* root : rule_clause_read_roots(rule)) {
        walk_expression_reads(*root, locals, contract, resolve_read);
    }
    if (!rule.where_clause.has_value() || rule.limit.has_value() || rule.reduce.has_value()) {
        return;
    }
    for (const auto& predicate : rule.where_clause->predicates) {
        HandlerContract own;
        walk_expression_reads(*predicate, locals, own, resolve_read);
        auto& reads = contract.clause_reads[predicate.get()];
        for (const auto& trait : own.reads) {
            reads.emplace(trait, field_access(own.read_fields, trait));
        }
    }
}

InferredHandlerContract
SemanticAnalyzer::infer_regular_handler_contract(  // NOLINT(readability-function-cognitive-complexity) -- still 57
                                                   // after AST-walker extraction (aliases/trait_for_field
                                                   // read-resolution strategy); not further in scope here
    const RuleNode& rule,
    const EventHandlerNode& handler,
    const EventHandlerNode* second_stage) const {
    InferredHandlerContract contract;
    contract.rule        = *rule.resolved_rule_id;
    contract.trigger     = *handler.resolved_trigger;
    contract.selection   = rule.filter.resolved_trait_ids;
    contract.exclusion   = rule.exclude.resolved_trait_ids;
    const auto& trigger  = *handler.resolved_trigger;
    if (trigger.is_lifecycle()) {
        auto& implied = trigger.kind == HandlerTriggerKind::TraitAdded ? contract.selection : contract.exclusion;
        if (!std::ranges::contains(implied, trigger.symbol)) {
            implied.push_back(trigger.symbol);
        }
    }
    const auto lost = lost_link_of(handler);
    if (lost.has_value() && !std::ranges::contains(contract.selection, lost->holder)) {
        contract.selection.push_back(lost->holder);
    }
    contract.domain_kind = contract.selection.empty() && contract.exclusion.empty() ? HandlerDomainKind::Selectionless
                                                                                    : HandlerDomainKind::Unary;

    std::unordered_map<std::string, SymbolId> aliases;
    auto bind_clause = [this, &aliases](const FilterClause& clause) {
        for (const auto& entry : clause.entries) {
            auto symbol = entry.resolved_trait_id.has_value() ? entry.resolved_trait_id
                                                              : try_resolve_trait_ref_to_symbol(entry.qualified_name);
            if (!symbol.has_value()) {
                continue;
            }
            aliases[entry.qualified_name] = *symbol;
            aliases[symbol->local_name]   = *symbol;
            if (entry.alias.has_value()) {
                aliases[*entry.alias] = *symbol;
            }
        }
        for (const auto& name : clause.trait_names) {
            if (auto symbol = try_resolve_trait_ref_to_symbol(name); symbol.has_value()) {
                aliases[name] = *symbol;
            }
        }
    };
    bind_clause(rule.filter);
    const bool added_alias = handler.alias.has_value() && trigger.kind == HandlerTriggerKind::TraitAdded;
    if (added_alias) {
        aliases[*handler.alias] = lost.has_value() ? lost->holder : trigger.symbol;
    }

    auto trait_for_field = [this, &aliases](const std::string& field) -> std::optional<SymbolId> {
        std::optional<SymbolId> match;
        for (const auto& [_, symbol] : aliases) {
            const auto* trait = find_resolved_trait(make_canonical_id(symbol));
            if (trait == nullptr || !std::ranges::any_of(trait->fields, [&field](const auto& candidate) {
                    return candidate.name == field;
                })) {
                continue;
            }
            if (match.has_value() && *match != symbol) {
                return std::nullopt;
            }
            match = symbol;
        }
        return match;
    };
    // A filter alias or a bare field name names the row's own entity.
    auto add_read = [this, &contract](
                        const SymbolId& symbol, const std::optional<std::string>& field, const ExprNode& site) {
        record_read(contract, symbol, field, find_resolved_trait(symbol), &site, true);
    };
    auto add_write = [this, &contract](const SymbolId& symbol,
                                       const std::optional<std::string>& field,
                                       FieldWriteKind kind,
                                       bool own_row) {
        record_write(contract, symbol, field, find_resolved_trait(symbol), kind, own_row);
    };
    auto add_assignment = [&contract, &add_write](const VarAssign& node,
                                                  const SymbolId& symbol,
                                                  const std::optional<std::string>& field,
                                                  bool own_row) {
        const auto kind = classify_assignment(node).kind;
        add_write(symbol, field, kind, own_row);
        record_assignment(contract, node, symbol, field, true);
    };

    auto resolve_read = [&](const ExprNode& expr, const LocalNames& locals) -> bool {
        if (const auto* ident = std::get_if<IdentExpr>(&expr.expr)) {
            if (locals.contains(ident->name)) {
                return true;
            }
            if (auto alias = aliases.find(ident->name); alias != aliases.end()) {
                // A cell alias names a row, not a value: `adjacent(here, there)` reads no field.
                if (dimensioned_trait(alias->second) == nullptr) {
                    add_read(alias->second, std::nullopt, expr);
                }
            } else if (auto trait = trait_for_field(ident->name); trait.has_value()) {
                add_read(*trait, ident->name, expr);
            }
            return true;
        }
        if (const auto* member = std::get_if<MemberExpr>(&expr.expr)) {
            if (const auto* owner = std::get_if<IdentExpr>(&member->object->expr);
                owner != nullptr && aliases.contains(owner->name)) {
                const auto& trait = aliases.at(owner->name);
                if (!reads_cell_coordinate(trait, member->member)) {
                    add_read(trait, member->member, expr);
                }
                return true;
            }
        }
        return false;
    };
    auto handle_var_assign = [&](const VarAssign& node, const LocalNames& locals) {
        if (locals.contains(node.name) || node.target != nullptr) {
            return;
        }
        if (auto alias = aliases.find(node.name); alias != aliases.end()) {
            add_assignment(node, alias->second, segment_at(node.path, 0), true);
        } else if (!node.path.empty()) {
            // Dotted assignment whose base identifier isn't itself a bound
            // filter alias (e.g. a binding-relative trait path, per
            // VarAssign::path's contract in ast.hpp). Falling through to
            // trait_for_field(node.name) here would search for a *field*
            // literally named after the binding identifier, which is the
            // wrong lookup for a dotted target and — since no trait plausibly
            // has a field coincidentally matching a binding name — silently
            // drops the write from the contract, which
            // program_linker.cpp:254-283 relies on to detect RAW/WAW
            // scheduling conflicts between rules. Resolve through the path
            // instead: try the leading segment as a trait reference first
            // (the binding-relative-trait-path idiom), then fall back to
            // treating the trailing segment as a field name on one of the
            // rule's aliased traits.
            // The root is not a filter alias, so the row it writes is not proven to be its own.
            if (auto trait = try_resolve_trait_ref_to_symbol(node.path.front()); trait.has_value()) {
                add_assignment(node, *trait, segment_at(node.path, 1), false);
            } else if (auto field_trait = trait_for_field(node.path.back()); field_trait.has_value()) {
                // The trailing segment only guesses the trait, so the field is unproven.
                add_assignment(node, *field_trait, std::nullopt, false);
            }
        } else if (auto trait = trait_for_field(node.name); trait.has_value()) {
            add_assignment(node, *trait, node.name, true);
        }
    };
    auto on_project_trait = [&contract](const SymbolId& symbol, const EntityTarget& target) {
        contract.projects.insert(symbol);
        record_row_access(contract, symbol, target.kind == EntityTargetKind::Self);
    };

    const auto aggregates = reducer_names(rule);
    walk_clause_reads(rule, aggregates, contract, resolve_read);
    for (const auto* body_handler : {&handler, second_stage}) {
        if (body_handler == nullptr) {
            continue;
        }
        const auto& body_trigger  = *body_handler->resolved_trigger;
        LocalNames handler_locals = aggregates;
        if (!body_trigger.is_lifecycle()) {
            handler_locals.insert(body_handler->event_name);
        }
        if (body_handler->alias.has_value() && body_trigger.kind != HandlerTriggerKind::TraitAdded) {
            handler_locals.insert(*body_handler->alias);
        }
        walk_handler_body(
            body_handler->body, std::move(handler_locals), contract, resolve_read, handle_var_assign, on_project_trait);
    }
    return contract;
}

// when: has no bindings, so only its named reads can reach the contract.
void SemanticAnalyzer::fold_when_clause_named_reads(const RuleNode& rule, HandlerContract& contract) const {
    if (!rule.when_clause.has_value()) {
        return;
    }
    const auto no_other_reads = [](const ExprNode&, const LocalNames&) { return false; };
    for (const auto& predicate : rule.when_clause->predicates) {
        walk_expression_reads(*predicate, LocalNames{}, contract, no_other_reads);
    }
}

namespace {

// The pair binding an argument names directly, as in `physics.touching(a, b)`.
std::optional<std::size_t> direct_binding(const ExprNode& arg, const PairScope& pair_scope) {
    const auto* ident = std::get_if<IdentExpr>(&arg.expr);
    if (ident == nullptr || ident->resolved_entity_id.has_value()) {
        return std::nullopt;
    }
    const auto found = pair_scope.find(ident->name);
    return found == pair_scope.end() ? std::nullopt : std::optional<std::size_t>{found->second.index};
}

}  // namespace

void SemanticAnalyzer::record_pair_binding_write(const VarAssign& node,
                                                 const PairScope& pair_scope,
                                                 InferredHandlerContract& contract) const {
    const auto target = assign_trait_target(node);
    if (!target.has_value() || !target->first->pair_binding_index.has_value() ||
        !target->first->resolved_trait_id.has_value()) {
        return;
    }
    const auto binding = pair_scope.find(node.name);
    if (binding == pair_scope.end() || binding->second.writability != PairBindingWritability::Writable) {
        return;
    }
    const auto& trait = *target->first->resolved_trait_id;
    add_bound_read(contract, *target->first->pair_binding_index, trait);
    const auto kind  = classify_assignment(node).kind;
    const auto field = segment_at(target->second, 0);
    record_write(contract, trait, field, find_resolved_trait(trait), kind);
    record_assignment(contract, node, trait, field, true);
}

InferredHandlerContract SemanticAnalyzer::infer_pair_handler_contract(const RuleNode& rule,
                                                                      const EventHandlerNode& handler,
                                                                      const PairScope& pair_scope) const {
    assert(rule.pairs.has_value() || rule.rows.has_value());
    InferredHandlerContract contract;
    contract.rule        = *rule.resolved_rule_id;
    contract.trigger     = *handler.resolved_trigger;
    contract.domain_kind = rule.pairs.has_value() ? HandlerDomainKind::Pair : HandlerDomainKind::Rows;
    if (rule.rows.has_value()) {
        contract.pair_bindings.push_back(RelationBinding{.name = rule.rows->alias, .relation = rule.rows->relation});
        record_relation_read(contract, rule.rows->relation, std::nullopt);
    }

    const auto pair_bindings = rule.pairs.has_value() ? std::span(rule.pairs->bindings) : std::span<const PairBindingNode>{};
    for (const auto& binding : pair_bindings) {
        RelationBinding relation;
        relation.name     = binding.name;
        relation.relation = binding.resolved_relation_id;
        if (binding.resolved_relation_id.has_value()) {
            record_relation_read(contract, *binding.resolved_relation_id, std::nullopt);
        }
        for (const auto& entry : binding.traits) {
            if (entry.resolved_trait_id.has_value()) {
                relation.required_traits.push_back(*entry.resolved_trait_id);
            }
        }
        relation.excluded_traits = binding.exclude.resolved_trait_ids;
        contract.pair_bindings.push_back(std::move(relation));
    }

    auto resolve_read = [&](const ExprNode& expr, const LocalNames&) -> bool {
        if (const auto* call = std::get_if<CallExpr>(&expr.expr)) {
            record_collider_query_reads(*call, pair_scope, contract);
        }
        if (record_row_field_read(expr, pair_scope, contract)) {
            return true;
        }
        // Bare pair-binding references and locals carry no read on their own.
        return false;
    };
    // A write through a binding the rule's `limit:` proved singular is an
    // ordinary write (handler-contracts): it must reach `writes` — and, since
    // contract writes are read/write capabilities, `reads` too — so
    // scheduling sees the same conflict information a unary write produces.
    // Every other pair-binding assignment was rejected by validate_event_stmts
    // and records nothing; the value side is already visited for reads by
    // walk_handler_body before this runs.
    auto handle_var_assign = [&](const VarAssign& node, const LocalNames&) {
        // No `locals` gate: the pair bindings are deliberately seeded into the
        // walk's local set (so bare references carry no read), which would
        // filter out the very assignments this needs to see.
        record_pair_binding_write(node, pair_scope, contract);
    };
    auto on_project_trait = [&contract](const SymbolId& trait, const EntityTarget&) { contract.projects.insert(trait); };

    const auto aggregates = reducer_names(rule);
    walk_clause_reads(rule, aggregates, contract, resolve_read);

    LocalNames handler_locals = aggregates;
    handler_locals.insert(handler.event_name);
    if (handler.alias.has_value()) {
        handler_locals.insert(*handler.alias);
    }
    for (const auto& binding : contract.pair_bindings) {
        handler_locals.insert(binding.name);
    }
    walk_handler_body(
        handler.body, std::move(handler_locals), contract, resolve_read, handle_var_assign, on_project_trait);
    return contract;
}

std::optional<SemanticAnalyzer::SpatialJoinResolvedArg> SemanticAnalyzer::resolve_spatial_join_arg(
    const ExprNode& arg, const PairScope& pair_scope) {
    const auto path = trait_field_path(arg);
    if (!path.has_value() || path->second.empty()) {
        return std::nullopt;
    }
    const auto& [access, fields] = *path;
    const auto* binding          = std::get_if<IdentExpr>(&access->object->expr);
    if (binding == nullptr || !access->pair_binding_index.has_value() || !access->resolved_trait_id.has_value() ||
        !pair_scope.contains(binding->name)) {
        return std::nullopt;
    }
    std::vector<std::string> segments{make_canonical_id(*access->resolved_trait_id)};
    segments.insert(segments.end(), fields.begin(), fields.end());
    return SpatialJoinResolvedArg{
        .binding_name = binding->name, .segments = std::move(segments), .binding_index = *access->pair_binding_index};
}

namespace {

struct OverlapShapeSpec {
    SpatialShapeKind kind;
    std::vector<std::uint8_t> args;
};

struct OverlapPredicateSpec {
    std::string_view canonical;
    SpatialJoinDimension dimension;
    std::size_t arity;
    std::array<OverlapShapeSpec, 2> shapes;
};

const std::array<OverlapPredicateSpec, 5>& recognized_overlap_predicates() {
    static const std::array<OverlapPredicateSpec, 5> specs{{
        {.canonical = "std.collision.flat.circles_overlap",
         .dimension = SpatialJoinDimension::Flat2D,
         .arity     = 4,
         .shapes    = {{{.kind = SpatialShapeKind::Sphere, .args = {0, 1}},
                        {.kind = SpatialShapeKind::Sphere, .args = {2, 3}}}}},
        {.canonical = "std.collision.volume.spheres_overlap",
         .dimension = SpatialJoinDimension::Volume3D,
         .arity     = 4,
         .shapes    = {{{.kind = SpatialShapeKind::Sphere, .args = {0, 1}},
                        {.kind = SpatialShapeKind::Sphere, .args = {2, 3}}}}},
        {.canonical = "std.collision.volume.sphere_box_overlap",
         .dimension = SpatialJoinDimension::Volume3D,
         .arity     = 5,
         .shapes    = {{{.kind = SpatialShapeKind::Sphere, .args = {0, 1}},
                        {.kind = SpatialShapeKind::Box, .args = {2, 3, 4}}}}},
        {.canonical = "std.collision.volume.ray_hits_box",
         .dimension = SpatialJoinDimension::Volume3D,
         .arity     = 5,
         .shapes    = {{{.kind = SpatialShapeKind::RaySegment, .args = {0, 1, 2}},
                        {.kind = SpatialShapeKind::AlignedBox, .args = {3, 4}}}}},
        {.canonical = "std.collision.volume.boxes_overlap",
         .dimension = SpatialJoinDimension::Volume3D,
         .arity     = 4,
         .shapes    = {{{.kind = SpatialShapeKind::AlignedBox, .args = {0, 1}},
                        {.kind = SpatialShapeKind::AlignedBox, .args = {2, 3}}}}},
    }};
    return specs;
}

}  // namespace

std::optional<ColliderQueryKind> collider_query_kind(const CallExpr& call) {
    const auto& callee = call.resolved_callee_id;
    if (!callee.has_value() || callee->kind != SymbolKind::Func || callee->module.name != kPhysicsVolumeModule) {
        return std::nullopt;
    }
    if (callee->local_name == "sweep") {
        return ColliderQueryKind::Sweep;
    }
    if (callee->local_name == "touching") {
        return ColliderQueryKind::Touching;
    }
    if (callee->local_name == "push_out") {
        return ColliderQueryKind::PushOut;
    }
    return std::nullopt;
}

std::string_view collider_query_name(ColliderQueryKind kind) {
    switch (kind) {
        case ColliderQueryKind::Sweep:
            return "sweep";
        case ColliderQueryKind::Touching:
            return "touching";
        case ColliderQueryKind::PushOut:
            return "push_out";
    }
    std::unreachable();
}

std::array<std::size_t, 2> collider_query_entity_args(ColliderQueryKind kind) {
    return kind == ColliderQueryKind::Sweep ? std::array<std::size_t, 2>{0, 2} : std::array<std::size_t, 2>{0, 1};
}

bool is_sweep_hit_type(const TypeInfo& type) {
    return type.kind == TypeKind::Struct && type.symbol_id.has_value() &&
           make_canonical_id(*type.symbol_id) == kSweepHitCanonical;
}

std::vector<SymbolId> collider_shape_traits() {
    const ModuleId physics{.name = std::string(kPhysicsVolumeModule)};
    std::vector<SymbolId> shapes;
    shapes.reserve(kColliderShapeTraits.size());
    for (const auto shape : kColliderShapeTraits) {
        shapes.push_back(make_symbol_id(SymbolKind::Trait, physics, std::string(shape)));
    }
    return shapes;
}

std::optional<std::string_view> collider_shape_trait(const std::optional<SymbolId>& trait) {
    if (!trait.has_value() || trait->module.name != kPhysicsVolumeModule) {
        return std::nullopt;
    }
    const auto found = std::ranges::find(kColliderShapeTraits, std::string_view(trait->local_name));
    return found == kColliderShapeTraits.end() ? std::nullopt : std::optional{*found};
}

void SemanticAnalyzer::check_collider_shape_count(const std::vector<ArchetypeTraitEntry>& traits,
                                                  const std::string& owner,
                                                  const SourceLocation& location) {
    bool collider = false;
    std::vector<std::string_view> shapes;
    for (const auto& entry : traits) {
        const auto& trait = entry.resolved_trait_id;
        if (const auto shape = collider_shape_trait(trait); shape.has_value()) {
            shapes.push_back(*shape);
        }
        collider = collider || (trait.has_value() && trait->module.name == kPhysicsVolumeModule &&
                                trait->local_name == "Collider");
    }
    if (!collider || shapes.size() == 1) {
        return;
    }
    if (shapes.empty()) {
        errors_.error(location,
                      owner + " applies physics.Collider without a shape trait; add one of BoxCollider, "
                              "SphereCollider or CapsuleCollider");
        return;
    }
    std::string listed;
    for (const auto shape : shapes) {
        listed += listed.empty() ? "" : ", ";
        listed += shape;
    }
    errors_.error(location,
                  owner + " applies physics.Collider with more than one shape trait (" + listed + "); keep exactly one");
}

void SemanticAnalyzer::validate_collider_shapes(const ProgramNode& program) {
    std::function<void(const std::vector<ChildArchetypeNode>&, const std::string&)> check_children;
    check_children = [&](const std::vector<ChildArchetypeNode>& children, const std::string& parent) {
        for (const auto& child : children) {
            const auto owner = "child '" + child.role + "' of " + parent;
            check_collider_shape_count(child.traits, owner, child.location);
            check_children(child.children, owner);
        }
    };
    for (const auto& decl : program.declarations) {
        if (const auto* tmpl = std::get_if<TemplateNode>(&decl)) {
            const auto owner = "template '" + tmpl->name + "'";
            check_collider_shape_count(tmpl->traits, owner, tmpl->location);
            check_children(tmpl->children, owner);
        } else if (const auto* entity = std::get_if<EntityNode>(&decl)) {
            const auto owner = "entity '" + entity->name + "'";
            check_collider_shape_count(entity->traits, owner, entity->location);
            check_children(entity->children, owner);
        }
    }
}

void SemanticAnalyzer::check_collider_query_args(const CallExpr& call, const RuleNode* rule) {
    const auto kind = collider_query_kind(call);
    if (!kind.has_value()) {
        return;
    }
    const std::string usage =
        "physics." + std::string(collider_query_name(*kind)) + " takes bindings of the calling rule";
    for (const auto index : collider_query_entity_args(*kind)) {
        if (index >= call.args.size()) {
            continue;
        }
        const auto& arg    = *call.args[index];
        const auto* ident  = std::get_if<IdentExpr>(&arg.expr);
        const bool binding = rule != nullptr && rule->pairs.has_value() && ident != nullptr &&
                             !ident->resolved_entity_id.has_value() &&
                             std::ranges::contains(rule->pairs->bindings, ident->name, &PairBindingNode::name);
        if (binding) {
            continue;
        }
        if (ident != nullptr && rule != nullptr) {
            errors_.error(arg.location, "'" + ident->name + "' is not a binding of rule '" + rule->name + "'; " + usage);
        } else {
            errors_.error(arg.location, usage);
        }
    }
}

void SemanticAnalyzer::validate_collider_queries(const ProgramNode& program) {
    InferredHandlerContract scratch;
    for (const auto& decl : program.declarations) {
        const auto* rule = std::get_if<RuleNode>(&decl);
        const auto* func = std::get_if<FuncNode>(&decl);
        const auto check = [&](const ExprNode& expr, const LocalNames&) {
            if (const auto* call = std::get_if<CallExpr>(&expr.expr)) {
                check_collider_query_args(*call, rule);
            }
            return false;
        };
        const auto ignore_assign = [](const VarAssign&, const LocalNames&) {};
        const auto ignore_project = [](const SymbolId&, const EntityTarget&) {};
        if (func != nullptr) {
            walk_handler_body(func->body, {}, scratch, check, ignore_assign, ignore_project);
            continue;
        }
        if (rule == nullptr) {
            continue;
        }
        for (const auto* root : rule_clause_read_roots(*rule)) {
            walk_expression_reads(*root, {}, scratch, check);
        }
        for (const auto& handler : rule->handlers) {
            walk_handler_body(handler.body, {}, scratch, check, ignore_assign, ignore_project);
        }
    }
}

// Each collider argument reads its binding's transform, filter and shape;
// shape traits are read when present, so they don't join the selection.
void SemanticAnalyzer::record_collider_query_reads(const CallExpr& call,
                                                   const PairScope& pair_scope,
                                                   HandlerContract& contract) const {
    const auto kind = collider_query_kind(call);
    if (!kind.has_value()) {
        return;
    }
    const auto physics   = ModuleId{.name = std::string(kPhysicsVolumeModule)};
    const auto transform = make_symbol_id(SymbolKind::Trait, ModuleId{.name = std::string(kTransformVolumeModule)}, "WorldTransform");
    const auto collider  = make_symbol_id(SymbolKind::Trait, physics, "Collider");
    for (const auto index : collider_query_entity_args(*kind)) {
        const auto binding = index < call.args.size() ? direct_binding(*call.args[index], pair_scope) : std::nullopt;
        if (!binding.has_value()) {
            continue;
        }
        const auto read = [&](const SymbolId& trait, const std::optional<std::string>& field) {
            add_bound_read(contract, *binding, trait);
            record_read(contract, trait, field, find_resolved_trait(trait));
        };
        read(transform, "position");
        read(transform, "rotation");
        read(collider, "layer");
        read(collider, "mask");
        for (const auto shape : kColliderShapeTraits) {
            read(make_symbol_id(SymbolKind::Trait, physics, std::string(shape)), std::nullopt);
        }
        if (*kind == ColliderQueryKind::PushOut) {
            read(make_symbol_id(SymbolKind::Trait, physics, "CharacterBody"), std::nullopt);
        }
    }
}

const ExprNode* resolve_expr_path(const ExprNode& root, const ExprPath& path) {
    const ExprNode* node = &root;
    for (const auto step : path) {
        if (const auto* call = std::get_if<CallExpr>(&node->expr); call != nullptr && step < call->args.size()) {
            node = call->args[step].get();
        } else if (const auto* binary = std::get_if<BinaryExpr>(&node->expr); binary != nullptr && step <= 1) {
            node = (step == 0 ? binary->left : binary->right).get();
        } else {
            return nullptr;
        }
    }
    return node;
}

std::optional<SemanticAnalyzer::SpatialJoinMatch> SemanticAnalyzer::try_recognize_spatial_predicate(
    const CallExpr& call, const PairScope& pair_scope) {
    if (!call.resolved_callee_id.has_value()) {
        return std::nullopt;
    }
    const auto canonical = make_canonical_id(*call.resolved_callee_id);
    const auto& specs    = recognized_overlap_predicates();
    const auto spec      = std::ranges::find(specs, std::string_view(canonical), &OverlapPredicateSpec::canonical);
    if (spec == specs.end() || call.args.size() != spec->arity) {
        return std::nullopt;
    }

    std::array<SpatialShape, 2> shapes;
    for (std::size_t side = 0; side < shapes.size(); ++side) {
        unsigned read = 0;
        for (const auto arg : spec->shapes[side].args) {
            read |= pair_bindings_read(*call.args[arg], pair_scope);
            shapes[side].slots.push_back(ExprPath{arg});
        }
        if (std::popcount(read) != 1) {
            return std::nullopt;
        }
        shapes[side].binding_index = static_cast<std::size_t>(std::countr_zero(read));
        shapes[side].kind          = spec->shapes[side].kind;
    }
    if (shapes[0].binding_index == shapes[1].binding_index) {
        return std::nullopt;
    }
    return SpatialJoinMatch{.dimension = spec->dimension, .left = std::move(shapes[0]), .right = std::move(shapes[1])};
}

namespace {

// Structural equality over the forms a sweep delta takes; any other form
// compares unequal, which only gives up acceleration.
bool same_expression(const ExprNode& lhs, const ExprNode& rhs) {
    if (lhs.expr.index() != rhs.expr.index()) {
        return false;
    }
    const auto same = [](const std::unique_ptr<ExprNode>& a, const std::unique_ptr<ExprNode>& b) {
        return a != nullptr && b != nullptr && same_expression(*a, *b);
    };
    return std::visit(
        [&](const auto& left) -> bool {
            using E           = std::decay_t<decltype(left)>;
            const auto& right = std::get<E>(rhs.expr);
            if constexpr (std::is_same_v<E, LiteralExpr>) {
                return left.kind == right.kind && left.value == right.value;
            } else if constexpr (std::is_same_v<E, IdentExpr>) {
                return left.name == right.name;
            } else if constexpr (std::is_same_v<E, SelfExpr>) {
                return true;
            } else if constexpr (std::is_same_v<E, MemberExpr>) {
                return left.member == right.member && same(left.object, right.object);
            } else if constexpr (std::is_same_v<E, TraitAccessExpr>) {
                return left.resolved_trait_id.has_value() && left.resolved_trait_id == right.resolved_trait_id &&
                       same(left.object, right.object) && left.cell_keys.size() == right.cell_keys.size() &&
                       std::ranges::all_of(std::views::iota(std::size_t{0}, left.cell_keys.size()),
                                           [&](std::size_t index) {
                                               return same(left.cell_keys[index], right.cell_keys[index]);
                                           });
            } else if constexpr (std::is_same_v<E, UnaryExpr>) {
                return left.op == right.op && same(left.operand, right.operand);
            } else if constexpr (std::is_same_v<E, BinaryExpr>) {
                return left.op == right.op && same(left.left, right.left) && same(left.right, right.right);
            } else if constexpr (std::is_same_v<E, CallExpr>) {
                return left.arg_names == right.arg_names && same(left.callee, right.callee) &&
                       std::ranges::equal(left.args, right.args, same);
            } else {
                return false;
            }
        },
        lhs.expr);
}

}  // namespace

std::optional<SemanticAnalyzer::SpatialJoinMatch> SemanticAnalyzer::try_recognize_touching(const CallExpr& call,
                                                                                         const PairScope& pair_scope) {
    if (collider_query_kind(call) != ColliderQueryKind::Touching || call.args.size() != 2) {
        return std::nullopt;
    }
    const auto first  = direct_binding(*call.args[0], pair_scope);
    const auto second = direct_binding(*call.args[1], pair_scope);
    if (!first.has_value() || !second.has_value() || *first == *second) {
        return std::nullopt;
    }
    return SpatialJoinMatch{.dimension = SpatialJoinDimension::Volume3D,
                            .left      = {.binding_index = *first, .kind = SpatialShapeKind::Collider},
                            .right     = {.binding_index = *second, .kind = SpatialShapeKind::Collider}};
}

// Pruning a row can only drop a miss or a zero push, the identities of
// first_hit and sum, so every aggregate must fold the same collider query:
// any other reducer counts or sums rows. A sweep delta may read only the subject.
std::optional<SpatialJoinPlan> SemanticAnalyzer::recognize_collider_reduce(const RuleNode& rule,
                                                                           const PairScope& pair_scope) {
    if (!rule.reduce.has_value() || rule.reduce->reducers.empty()) {
        return std::nullopt;
    }
    const auto& reducers = rule.reduce->reducers;
    const auto& front    = reducers.front();
    const auto* call     = front.input == nullptr ? nullptr : std::get_if<CallExpr>(&front.input->expr);
    const auto kind      = call == nullptr ? std::nullopt : collider_query_kind(*call);
    const bool sweep     = kind == ColliderQueryKind::Sweep && front.kind == ReducerKind::FirstHit && call->args.size() == 3;
    const bool push      = kind == ColliderQueryKind::PushOut && front.kind == ReducerKind::Sum && call->args.size() == 2;
    const auto same_fold = [&](const ReducerDecl& reducer) {
        return reducer.kind == front.kind && reducer.input != nullptr && same_expression(*reducer.input, *front.input);
    };
    if ((!sweep && !push) || !std::ranges::all_of(reducers, same_fold)) {
        return std::nullopt;
    }
    const auto [subject_arg, target_arg] = collider_query_entity_args(*kind);
    const auto subject = direct_binding(*call->args[subject_arg], pair_scope);
    const auto target  = direct_binding(*call->args[target_arg], pair_scope);
    if (!subject.has_value() || !target.has_value() || *subject == *target) {
        return std::nullopt;
    }
    SpatialShape left{.binding_index = *subject, .kind = SpatialShapeKind::Collider};
    if (sweep) {
        if ((pair_bindings_read(*call->args[1], pair_scope) & ~(1U << *subject)) != 0) {
            return std::nullopt;
        }
        left.kind  = SpatialShapeKind::SweptCollider;
        left.slots = {ExprPath{1}};
    }
    return SpatialJoinPlan{.dimension               = SpatialJoinDimension::Volume3D,
                           .left                    = std::move(left),
                           .right                   = {.binding_index = *target, .kind = SpatialShapeKind::Collider},
                           .matched_predicate_index = 0,
                           .source                  = SpatialJoinSource::Reduce};
}

bool SemanticAnalyzer::spatial_join_resolved_args_equal(const SpatialJoinResolvedArg& lhs,
                                                        const SpatialJoinResolvedArg& rhs) {
    return lhs.binding_name == rhs.binding_name && lhs.binding_index == rhs.binding_index &&
           lhs.segments == rhs.segments;
}

bool SemanticAnalyzer::spatial_join_operand_pairs_equal(const SpatialJoinOperandPair& lhs,
                                                        const SpatialJoinOperandPair& rhs) {
    return spatial_join_resolved_args_equal(lhs.first, rhs.first) && spatial_join_resolved_args_equal(lhs.second, rhs.second);
}

std::optional<SemanticAnalyzer::SpatialJoinOperandPair> SemanticAnalyzer::resolve_spatial_join_operand_pair(
    const ExprNode& expr, const std::string& op, const PairScope& pair_scope) {
    const auto* binary = std::get_if<BinaryExpr>(&expr.expr);
    if (binary == nullptr || binary->op != op) {
        return std::nullopt;
    }
    auto first  = resolve_spatial_join_arg(*binary->left, pair_scope);
    auto second = resolve_spatial_join_arg(*binary->right, pair_scope);
    if (!first.has_value() || !second.has_value()) {
        return std::nullopt;
    }
    return SpatialJoinOperandPair{.first = std::move(*first), .second = std::move(*second)};
}

std::optional<SemanticAnalyzer::SpatialJoinMatch> SemanticAnalyzer::try_recognize_manual_distance_predicate(
    const BinaryExpr& comparison, const PairScope& pair_scope) {
    if (comparison.op != "<" && comparison.op != "<=") {
        return std::nullopt;
    }
    const auto* dot_call = std::get_if<CallExpr>(&comparison.left->expr);
    if (dot_call == nullptr || !dot_call->resolved_callee_id.has_value() || dot_call->args.size() != 2) {
        return std::nullopt;
    }
    SpatialJoinDimension dimension{};
    const auto canonical = make_canonical_id(*dot_call->resolved_callee_id);
    if (canonical == "std.math.vec2.dot") {
        dimension = SpatialJoinDimension::Flat2D;
    } else if (canonical == "std.math.vec3.dot") {
        dimension = SpatialJoinDimension::Volume3D;
    } else {
        return std::nullopt;
    }

    // dot(delta, delta): both call arguments must resolve to the exact same
    // subtraction (same binding roots, same field paths, same operand order).
    const auto delta_a = resolve_spatial_join_operand_pair(*dot_call->args[0], "-", pair_scope);
    const auto delta_b = resolve_spatial_join_operand_pair(*dot_call->args[1], "-", pair_scope);
    if (!delta_a.has_value() || !delta_b.has_value() || !spatial_join_operand_pairs_equal(*delta_a, *delta_b)) {
        return std::nullopt;
    }

    // (radius_sum) * (radius_sum): the multiplication's two operands must be
    // the exact same binding-rooted radius sum.
    const auto* square = std::get_if<BinaryExpr>(&comparison.right->expr);
    if (square == nullptr || square->op != "*") {
        return std::nullopt;
    }
    const auto sum_left  = resolve_spatial_join_operand_pair(*square->left, "+", pair_scope);
    const auto sum_right = resolve_spatial_join_operand_pair(*square->right, "+", pair_scope);
    if (!sum_left.has_value() || !sum_right.has_value() || !spatial_join_operand_pairs_equal(*sum_left, *sum_right)) {
        return std::nullopt;
    }

    const auto& position_first  = delta_a->first;
    const auto& position_second = delta_a->second;
    if (position_first.binding_name == position_second.binding_name) {
        return std::nullopt;
    }

    // Positions and radii are matched by binding name, not by operand order:
    // the canonical delta ("b - a") and radius sum ("a + b") differ in order.
    // Paths: delta operands sit at {0, 0, i}, radius-sum operands at {1, 0, i}.
    const auto radius_operand = [&sum_left](const SpatialJoinResolvedArg& position) -> std::optional<std::uint8_t> {
        if (position.binding_name == sum_left->first.binding_name) {
            return std::uint8_t{0};
        }
        if (position.binding_name == sum_left->second.binding_name) {
            return std::uint8_t{1};
        }
        return std::nullopt;
    };
    const auto radius_for_first  = radius_operand(position_first);
    const auto radius_for_second = radius_operand(position_second);
    if (!radius_for_first.has_value() || !radius_for_second.has_value()) {
        return std::nullopt;
    }
    const auto sphere = [](const SpatialJoinResolvedArg& position, std::uint8_t delta_operand, std::uint8_t radius) {
        return SpatialShape{.binding_index = position.binding_index,
                            .kind          = SpatialShapeKind::Sphere,
                            .slots         = {ExprPath{0, 0, delta_operand}, ExprPath{1, 0, radius}}};
    };
    return SpatialJoinMatch{
        .dimension = dimension,
        .left      = sphere(position_first, 0, *radius_for_first),
        .right     = sphere(position_second, 1, *radius_for_second),
    };
}

bool SemanticAnalyzer::check_unaccelerated_distance_predicate(const ExprNode& predicate,
                                                               const PairScope& pair_scope,
                                                               ErrorReporter& errors) {
    static const std::unordered_set<std::string> COMPARISON_OPS = {"<", "<=", ">", ">="};
    const auto* comparison = std::get_if<BinaryExpr>(&predicate.expr);
    if (comparison == nullptr || !COMPARISON_OPS.contains(comparison->op)) {
        return false;
    }
    const auto* distance_call = std::get_if<CallExpr>(&comparison->left->expr);
    if (distance_call == nullptr || !distance_call->resolved_callee_id.has_value() || distance_call->args.size() != 2) {
        return false;
    }
    const char* recognized_alternative = nullptr;
    const auto canonical = make_canonical_id(*distance_call->resolved_callee_id);
    if (canonical == "std.math.vec2.distance") {
        recognized_alternative = "circles_overlap";
    } else if (canonical == "std.math.vec3.distance") {
        recognized_alternative = "spheres_overlap";
    } else {
        return false;
    }

    const auto position_a = resolve_spatial_join_arg(*distance_call->args[0], pair_scope);
    const auto position_b = resolve_spatial_join_arg(*distance_call->args[1], pair_scope);
    if (!position_a.has_value() || !position_b.has_value() || position_a->binding_name == position_b->binding_name) {
        return false;
    }

    const auto radius_sum = resolve_spatial_join_operand_pair(*comparison->right, "+", pair_scope);
    if (!radius_sum.has_value()) {
        return false;
    }
    const bool bindings_match = (radius_sum->first.binding_name == position_a->binding_name &&
                                 radius_sum->second.binding_name == position_b->binding_name) ||
                                (radius_sum->first.binding_name == position_b->binding_name &&
                                 radius_sum->second.binding_name == position_a->binding_name);
    if (!bindings_match) {
        return false;
    }

    errors.warning(predicate.location,
                   std::string("where: predicate compares an unaccelerated linear distance (") + canonical +
                       ") against a binding-rooted radius sum; use " + recognized_alternative +
                       "(...) or an equivalent squared-distance expression for broad-phase acceleration");
    return true;
}

namespace {

// Whether `expr` reads `binding`: by name, by bracket access or through one of
// its aliases.
bool reads_pair_binding(const ExprNode& expr, const PairScope& pair_scope, std::size_t binding) {
    bool read = false;
    visit_expression(expr, [&](const ExprNode& node) {
        if (const auto* access = std::get_if<TraitAccessExpr>(&node.expr); access != nullptr) {
            read = read || access->pair_binding_index == binding;
        }
        const auto* ident = std::get_if<IdentExpr>(&node.expr);
        if (ident == nullptr) {
            return;
        }
        if (const auto scope = pair_scope.find(ident->name); scope != pair_scope.end()) {
            read = read || scope->second.index == binding;
        }
        if (const auto alias = find_pair_alias(pair_scope, ident->name); alias.has_value()) {
            read = read || pair_scope.at(alias->first).index == binding;
        }
    });
    return read;
}

bool same_key_field(const EqualityJoinKey& left, const EqualityJoinKey& right) {
    return left.trait == right.trait && left.field == right.field;
}

// Drops branch keys on fields `shared` fixes and repeats within a branch, then
// orders each branch like the first; nullopt when branches key different fields.
std::optional<std::vector<std::vector<EqualityJoinKey>>> align_branches(std::vector<std::vector<EqualityJoinKey>> branches,
                                                                       const std::vector<EqualityJoinKey>& shared) {
    for (auto& branch : branches) {
        std::vector<EqualityJoinKey> kept;
        for (auto& key : branch) {
            const auto known = [&](const EqualityJoinKey& other) { return same_key_field(key, other); };
            if (!std::ranges::any_of(shared, known) && !std::ranges::any_of(kept, known)) {
                kept.push_back(std::move(key));
            }
        }
        branch = std::move(kept);
    }
    for (auto& branch : branches | std::views::drop(1)) {
        if (branch.size() != branches.front().size()) {
            return std::nullopt;
        }
        std::vector<EqualityJoinKey> ordered;
        for (const auto& first : branches.front()) {
            const auto found =
                std::ranges::find_if(branch, [&](const EqualityJoinKey& key) { return same_key_field(key, first); });
            if (found == branch.end()) {
                return std::nullopt;
            }
            ordered.push_back(std::move(*found));
        }
        branch = std::move(ordered);
    }
    if (branches.front().empty()) {
        branches.clear();
    }
    return branches;
}

// The branches of the first `or` that aligns; none when an identity key already
// names the one member.
std::vector<std::vector<EqualityJoinKey>> first_aligned_branches(
    std::vector<std::vector<std::vector<EqualityJoinKey>>> disjunctions,
    const std::vector<EqualityJoinKey>& shared) {
    if (std::ranges::any_of(shared, [](const EqualityJoinKey& key) { return !key.trait.has_value(); })) {
        return {};
    }
    for (auto& branches : disjunctions) {
        if (auto aligned = align_branches(std::move(branches), shared)) {
            return std::move(*aligned);
        }
    }
    return {};
}

}  // namespace

std::optional<std::pair<SymbolId, const ResolvedField*>> SemanticAnalyzer::member_key_field(
    const ExprNode& expr,
    std::size_t binding,
    const std::string& binding_name,
    const PairScope& pair_scope) const {
    const auto* member = std::get_if<MemberExpr>(&expr.expr);
    if (member == nullptr || member->object == nullptr) {
        return std::nullopt;
    }
    std::optional<SymbolId> trait;
    if (const auto* access = std::get_if<TraitAccessExpr>(&member->object->expr);
        access != nullptr && access->pair_binding_index == binding) {
        trait = access->resolved_trait_id;
    } else if (const auto* alias = std::get_if<IdentExpr>(&member->object->expr); alias != nullptr) {
        if (const auto found = find_pair_alias(pair_scope, alias->name);
            found.has_value() && found->first == binding_name) {
            const auto& scope = pair_scope.at(found->first);
            if (const auto key = scope.trait_by_access_key.find(found->second); key != scope.trait_by_access_key.end()) {
                trait = key->second;
            }
        }
    }
    const auto* declaration = trait.has_value() ? find_resolved_trait(*trait) : nullptr;
    if (declaration == nullptr) {
        return std::nullopt;
    }
    const auto field = std::ranges::find(declaration->fields, member->member, &ResolvedField::name);
    if (field == declaration->fields.end() || !field->is_let) {
        return std::nullopt;
    }
    const auto kind = field->type.kind;
    if (kind != TypeKind::Int && kind != TypeKind::Bool && kind != TypeKind::Enum && kind != TypeKind::EntityId) {
        return std::nullopt;
    }
    return std::pair{*trait, &*field};
}

namespace {

// Collects the container fields a range bound reads through; false when it
// reads the member's own fields, so the range differs per member.
// NOLINTNEXTLINE(misc-no-recursion) -- a bound is an expression tree
bool collect_bound_containers(const ExprNode& bound, std::vector<std::string>& containers) {
    return std::visit(
        [&](const auto& node) -> bool {
            using E = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<E, LiteralExpr>) {
                return true;
            } else if constexpr (std::is_same_v<E, IdentExpr>) {
                return node.resolved_const_id.has_value();
            } else if constexpr (std::is_same_v<E, MemberExpr>) {
                if (node.resolved_const_id.has_value() || node.resolved_enum_member.has_value()) {
                    return true;
                }
                const auto* access = std::get_if<TraitAccessExpr>(&node.object->expr);
                const auto* handle = access == nullptr ? nullptr : std::get_if<IdentExpr>(&access->object->expr);
                if (handle == nullptr) {
                    return false;
                }
                if (!std::ranges::contains(containers, handle->name)) {
                    containers.push_back(handle->name);
                }
                return true;
            } else if constexpr (std::is_same_v<E, UnaryExpr>) {
                return collect_bound_containers(*node.operand, containers);
            } else if constexpr (std::is_same_v<E, BinaryExpr>) {
                return collect_bound_containers(*node.left, containers) &&
                       collect_bound_containers(*node.right, containers);
            } else {
                return false;
            }
        },
        bound.expr);
}

// The values a key on `field` can take; sets `container` for an int ranged by one container.
KeyDomain key_domain(const ResolvedField& field, std::string& container) {
    switch (field.type.kind) {
        case TypeKind::Bool:
        case TypeKind::Enum:
            return KeyDomain::Finite;
        case TypeKind::EntityId:
            return KeyDomain::Entity;
        default:
            break;
    }
    std::vector<std::string> containers;
    if (!field.range.has_value() || !collect_bound_containers(*field.range->lo, containers) ||
        !collect_bound_containers(*field.range->hi, containers) || containers.size() > 1) {
        return KeyDomain::Unbounded;
    }
    if (containers.empty()) {
        return KeyDomain::Finite;
    }
    container = containers.front();
    return KeyDomain::RangedByContainer;
}

}  // namespace

std::optional<EqualityJoinKey> SemanticAnalyzer::equality_key(const BinaryExpr& equality,
                                                              const ExprPath& conjunct,
                                                              std::size_t predicate_index,
                                                              std::size_t indexed_binding,
                                                              const std::string& indexed_name,
                                                              const PairScope& pair_scope) const {
    // Several ints equal one float after rounding, so no key of the exact int finds them all.
    if (equality.operands == ArithmeticOperands::IntFloat || equality.operands == ArithmeticOperands::FloatInt) {
        return std::nullopt;
    }
    for (std::uint8_t side = 0; side < 2; ++side) {
        const auto& member = side == 0 ? *equality.left : *equality.right;
        const auto& query  = side == 0 ? *equality.right : *equality.left;
        const auto* ident  = std::get_if<IdentExpr>(&member.expr);
        const bool identity = ident != nullptr && ident->name == indexed_name;
        const auto field    = identity ? std::nullopt : member_key_field(member, indexed_binding, indexed_name, pair_scope);
        if ((!identity && !field.has_value()) || reads_pair_binding(query, pair_scope, indexed_binding)) {
            continue;
        }
        auto member_path = conjunct;
        auto query_path  = conjunct;
        member_path.push_back(side);
        query_path.push_back(static_cast<std::uint8_t>(1 - side));
        EqualityJoinKey key{.predicate_index = predicate_index,
                            .binding         = indexed_binding,
                            .member          = std::move(member_path),
                            .query           = std::move(query_path)};
        if (field.has_value()) {
            key.trait  = field->first;
            key.field  = field->second->name;
            key.domain = key_domain(*field->second, key.container);
        }
        return key;
    }
    return std::nullopt;
}

std::optional<EqualityJoinPlan> SemanticAnalyzer::recognize_equality_join(const RuleNode& rule,
                                                                          const PairScope& pair_scope) const {
    if (!rule.pairs.has_value() || rule.pairs->bindings.size() != 2 || !rule.where_clause.has_value() ||
        std::ranges::any_of(rule.pairs->bindings, &PairBindingNode::is_row)) {
        return std::nullopt;
    }
    const auto reduction = reduction_plan(rule, pair_scope);
    // Looking up this side keeps the pass's order: groups, else left rows, drive it.
    const auto indexed_binding =
        reduction.has_value() && reduction->group_binding.has_value() ? 1 - *reduction->group_binding : std::size_t{1};
    EqualityJoinPlan plan{.lookup_sides = {indexed_binding}, .keys = {}, .branches = {}};
    const auto& indexed_name = rule.pairs->bindings[indexed_binding].name;
    const auto& predicates   = rule.where_clause->predicates;
    std::vector<std::vector<std::vector<EqualityJoinKey>>> disjunctions;
    for (std::size_t index = 0; index < predicates.size(); ++index) {
        const auto& predicate = *predicates[index];
        for (const auto& conjunct : chain_paths(predicate, {}, "and")) {
            if (binary_at(predicate, conjunct, "or") != nullptr) {
                if (auto branches =
                        branch_keys(predicate, conjunct, index, indexed_binding, indexed_name, pair_scope)) {
                    disjunctions.push_back(std::move(*branches));
                }
                continue;
            }
            const auto* equality = binary_at(predicate, conjunct, "==");
            if (equality == nullptr) {
                continue;
            }
            if (auto key = equality_key(*equality, conjunct, index, indexed_binding, indexed_name, pair_scope)) {
                plan.keys.push_back(std::move(*key));
            }
        }
    }
    plan.branches = first_aligned_branches(std::move(disjunctions), plan.keys);
    if (plan.keys.empty() && plan.branches.empty()) {
        return std::nullopt;
    }
    return plan;
}

bool SemanticAnalyzer::fixed_by_partner(const RuleNode& rule, const PairScope& pair_scope, std::size_t binding) const {
    if (!rule.pairs.has_value() || !rule.where_clause.has_value()) {
        return false;
    }
    const auto& name       = rule.pairs->bindings[binding].name;
    const auto& predicates = rule.where_clause->predicates;
    for (std::size_t index = 0; index < predicates.size(); ++index) {
        for (const auto& conjunct : chain_paths(*predicates[index], {}, "and")) {
            const auto* equality = binary_at(*predicates[index], conjunct, "==");
            if (equality == nullptr) {
                continue;
            }
            const auto key = equality_key(*equality, conjunct, index, binding, name, pair_scope);
            if (key.has_value() && !key->trait.has_value()) {
                return true;
            }
        }
    }
    return false;
}

namespace {

using BindingFlags = std::array<bool, 2>;

void merge_flags(BindingFlags& into, const BindingFlags& flags) {
    into[0] = into[0] || flags[0];
    into[1] = into[1] || flags[1];
}

// Whether every trait change and projection of a pair handler gives one result per target in any row order.
bool changes_commute(const HandlerContract& contract, const BindingFlags& one_row_each) {
    const auto once = [&](const EntityTarget& entity) {
        return entity.kind == EntityTargetKind::PairBinding && one_row_each[entity.binding_index];
    };
    const auto bound     = [](const EntityTarget& entity) { return entity.kind == EntityTargetKind::PairBinding; };
    const auto no_fields = [](const FieldAccess& fields) { return !fields.all && fields.fields.empty(); };
    const bool marks_only =
        contract.commands.size() == 1 && no_fields(contract.commands.front().patched.value_or(FieldAccess{}));
    const bool projections_agree = std::ranges::all_of(contract.projections, [&](const InferredProjection& projection) {
        return no_fields(projection.fields) || std::ranges::all_of(projection.entities, once);
    });
    return projections_agree && std::ranges::all_of(contract.commands, [&](const InferredHandlerCommand& command) {
               return changes_trait(command) && !command.entities.empty() &&
                      std::ranges::all_of(command.entities, bound) &&
                      (marks_only || std::ranges::all_of(command.entities, once));
           });
}

}  // namespace

BindingOrder SemanticAnalyzer::derive_binding_order(const RuleNode& rule,
                                                    const PairScope& pair_scope,
                                                    const HandlerContract& contract) const {
    BindingOrder order;
    if (contract.pair_bindings.empty()) {
        return order;
    }
    const bool pair          = contract.pair_bindings.size() == 2;
    const BindingFlags fixed = {pair && fixed_by_partner(rule, pair_scope, 0),
                                pair && fixed_by_partner(rule, pair_scope, 1)};
    const auto& reduction    = contract.reduction;

    // The rows run left binding first, so only a right binding disappears from their order.
    BindingFlags rows         = {true, pair && !fixed[1]};
    BindingFlags one_row_each = {fixed[1], fixed[0]};
    if (reduction.has_value()) {
        const auto group = reduction->group_binding;
        rows             = {group == 0U, group == 1U};
        one_row_each     = rows;
        if (rounds_each_step(*rule.reduce)) {
            const bool right_groups = group == 1U;
            merge_flags(order.seen, {group != 0U && !(right_groups && fixed[0]), pair && !right_groups && !fixed[1]});
        }
    }
    if (rule.limit.has_value()) {
        const bool unordered = rule.order_by.empty();
        if (unordered && (rule.limit->count != nullptr || reduction.has_value())) {
            merge_flags(order.seen, rows);
        }
        for (const auto& part : rule.limit->parts) {
            const auto binding = part.resolved_key.has_value() ? part.resolved_key->binding_index : std::size_t{0};
            if (part.from_endpoint.has_value()) {
                merge_flags(order.seen, {unordered, unordered && pair});
                continue;
            }
            const auto other      = 1 - binding;
            order.seen[other]     = order.seen[other] || (unordered && pair && !reduction.has_value() && !fixed[other]);
            one_row_each[binding] = one_row_each[binding] || part.provably_one;
        }
    }
    if (rule.keep.has_value()) {
        const auto& kept = rule.keep->resolved_target;
        if (kept.has_value() && kept->kind == SymbolKind::Relation) {
            order.kept_rows = rows;
        }
        return order;
    }
    if (rows_show_order(contract) || !changes_commute(contract, one_row_each)) {
        merge_flags(order.seen, rows);
    } else if (!contract.commands.empty()) {
        order.by_commands = rows;
    }
    return order;
}

std::optional<std::vector<std::vector<EqualityJoinKey>>> SemanticAnalyzer::branch_keys(const ExprNode& predicate,
                                                                                      const ExprPath& path,
                                                                                      std::size_t predicate_index,
                                                                                      std::size_t indexed_binding,
                                                                                      const std::string& indexed_name,
                                                                                      const PairScope& pair_scope) const {
    std::vector<std::vector<EqualityJoinKey>> branches;
    for (const auto& disjunct : chain_paths(predicate, path, "or")) {
        auto& keys = branches.emplace_back();
        for (const auto& conjunct : chain_paths(predicate, disjunct, "and")) {
            if (binary_at(predicate, conjunct, "or") != nullptr) {
                return std::nullopt;
            }
            const auto* equality = binary_at(predicate, conjunct, "==");
            if (equality == nullptr) {
                continue;
            }
            if (auto key =
                    equality_key(*equality, conjunct, predicate_index, indexed_binding, indexed_name, pair_scope)) {
                keys.push_back(std::move(*key));
            }
        }
        if (keys.empty()) {
            return std::nullopt;
        }
    }
    return branches;
}

std::optional<SpatialJoinPlan> SemanticAnalyzer::recognize_spatial_join(const RuleNode& rule,
                                                                        const PairScope& pair_scope,
                                                                        ErrorReporter& errors,
                                                                        bool& distance_warned) {
    if (!rule.pairs.has_value() || rule.pairs->bindings.size() != 2) {
        return std::nullopt;
    }

    static const std::vector<std::unique_ptr<ExprNode>> NO_PREDICATES;
    const auto& predicates   = rule.where_clause.has_value() ? rule.where_clause->predicates : NO_PREDICATES;
    for (std::size_t predicate_index = 0; predicate_index < predicates.size(); ++predicate_index) {
        const ExprNode& predicate = *predicates[predicate_index];
        std::optional<SpatialJoinMatch> match;
        if (const auto* call = std::get_if<CallExpr>(&predicate.expr); call != nullptr) {
            match = try_recognize_spatial_predicate(*call, pair_scope);
            if (!match.has_value()) {
                match = try_recognize_touching(*call, pair_scope);
            }
        }
        if (!match.has_value()) {
            if (const auto* comparison = std::get_if<BinaryExpr>(&predicate.expr); comparison != nullptr) {
                match = try_recognize_manual_distance_predicate(*comparison, pair_scope);
            }
        }
        if (!match.has_value()) {
            distance_warned |= check_unaccelerated_distance_predicate(predicate, pair_scope, errors);
            continue;
        }
        return SpatialJoinPlan{.dimension               = match->dimension,
                               .left                     = std::move(match->left),
                               .right                    = std::move(match->right),
                               .matched_predicate_index = predicate_index};
    }
    return recognize_collider_reduce(rule, pair_scope);
}

namespace {

// NOLINTNEXTLINE(misc-no-recursion) -- an expression is a tree
bool same_expr(const ExprNode& left, const ExprNode& right) {
    if (left.expr.index() != right.expr.index()) {
        return false;
    }
    return std::visit(
        // NOLINTNEXTLINE(misc-no-recursion)
        [&](const auto& node) -> bool {
            using E           = std::decay_t<decltype(node)>;
            const auto& other = std::get<E>(right.expr);
            if constexpr (std::is_same_v<E, LiteralExpr>) {
                return node.kind == other.kind && node.value == other.value;
            } else if constexpr (std::is_same_v<E, IdentExpr>) {
                return node.name == other.name;
            } else if constexpr (std::is_same_v<E, MemberExpr>) {
                return node.member == other.member && same_expr(*node.object, *other.object);
            } else if constexpr (std::is_same_v<E, TraitAccessExpr>) {
                return node.trait_name == other.trait_name && same_expr(*node.object, *other.object) &&
                       node.cell_keys.size() == other.cell_keys.size() &&
                       std::ranges::all_of(std::views::iota(std::size_t{0}, node.cell_keys.size()),
                                           [&](std::size_t index) {
                                               return same_expr(*node.cell_keys[index], *other.cell_keys[index]);
                                           });
            } else if constexpr (std::is_same_v<E, UnaryExpr>) {
                return node.op == other.op && same_expr(*node.operand, *other.operand);
            } else if constexpr (std::is_same_v<E, BinaryExpr>) {
                return node.op == other.op && same_expr(*node.left, *other.left) && same_expr(*node.right, *other.right);
            } else if constexpr (std::is_same_v<E, CallExpr>) {
                return node.args.size() == other.args.size() && same_expr(*node.callee, *other.callee) &&
                       std::ranges::equal(node.args, other.args, [](const auto& a, const auto& b) { return same_expr(*a, *b); });
            } else {
                return false;
            }
        },
        left.expr);
}

// Replaces each name in `names` with a copy of its expression, leaving the copies alone.
// NOLINTNEXTLINE(misc-no-recursion) -- an expression is a tree
void substitute_names(ExprNode& node, const std::unordered_map<std::string, const ExprNode*>& names) {
    if (const auto* ident = std::get_if<IdentExpr>(&node.expr); ident != nullptr) {
        if (const auto found = names.find(ident->name); found != names.end()) {
            node = std::move(*clone_expr(*found->second));
        }
        return;
    }
    // NOLINTNEXTLINE(misc-no-recursion)
    const auto visit  = [&](auto& child) { substitute_names(*child, names); };
    const auto fields = [&](auto& assignments) {
        for (auto& assignment : assignments) {
            visit(assignment.value);
        }
    };
    std::visit(
        [&](auto& child) {
            expr_children::fixed(child, visit);
            expr_children::lists(child, visit, fields);
            expr_children::compounds(child, visit, fields);
        },
        node.expr);
}

// The terms of a `+`/`-` chain with their signs.
// NOLINTNEXTLINE(misc-no-recursion) -- an expression is a tree
void linear_terms(const ExprNode& expr, int sign, std::vector<std::pair<int, const ExprNode*>>& terms) {
    const auto* binary = std::get_if<BinaryExpr>(&expr.expr);
    if (binary != nullptr && (binary->op == "+" || binary->op == "-")) {
        linear_terms(*binary->left, sign, terms);
        linear_terms(*binary->right, binary->op == "+" ? sign : -sign, terms);
        return;
    }
    terms.emplace_back(sign, &expr);
}

std::unique_ptr<ExprNode> signed_sum(const std::vector<std::pair<int, const ExprNode*>>& terms) {
    std::unique_ptr<ExprNode> sum;
    for (const auto& [sign, term] : terms) {
        auto copy = clone_expr(*term);
        if (sum == nullptr) {
            if (sign < 0) {
                copy = std::make_unique<ExprNode>(ExprNode::Variant{UnaryExpr{.op       = "-",
                                                                              .operand  = std::move(copy),
                                                                              .location = term->location,
                                                                              .operands = ArithmeticOperands::Other}},
                                                  term->location);
            }
            sum = std::move(copy);
            continue;
        }
        sum = std::make_unique<ExprNode>(ExprNode::Variant{BinaryExpr{.op       = sign < 0 ? "-" : "+",
                                                                      .left     = std::move(sum),
                                                                      .right    = std::move(copy),
                                                                      .location = term->location,
                                                                      .operands = ArithmeticOperands::Other}},
                                         term->location);
    }
    return sum;
}

std::shared_ptr<const ExprNode> owned_copy(const ExprNode& expr) {
    return std::shared_ptr<const ExprNode>(clone_expr(expr));
}

}  // namespace

std::optional<RelationRowsPlan> SemanticAnalyzer::relation_rows_at(const RuleNode& rule,
                                                                   std::size_t predicate_index,
                                                                   const ExprPath& path) {
    const auto* node = resolve_expr_path(*rule.where_clause->predicates.at(predicate_index), path);
    const auto* test = node == nullptr ? nullptr : std::get_if<RelationTestExpr>(&node->expr);
    if (test == nullptr) {
        return std::nullopt;
    }
    const auto names = [](const std::unique_ptr<ExprNode>& end, const std::string& binding) {
        const auto* ident = end == nullptr ? nullptr : std::get_if<IdentExpr>(&end->expr);
        return ident != nullptr && ident->name == binding;
    };
    const auto& left  = rule.pairs->bindings[0].name;
    const auto& right = rule.pairs->bindings[1].name;
    if (names(test->from, left) && names(test->to, right)) {
        return RelationRowsPlan{.predicate_index = predicate_index, .test = path, .left_is_from = true};
    }
    if (names(test->from, right) && names(test->to, left)) {
        return RelationRowsPlan{.predicate_index = predicate_index, .test = path, .left_is_from = false};
    }
    return std::nullopt;
}

std::vector<UnionBranch> SemanticAnalyzer::recognize_union(const RuleNode& rule,
                                                           const PairScope& pair_scope,
                                                           const RuleStaging& staging) const {
    const auto& predicates   = rule.where_clause->predicates;
    const auto& indexed_name = rule.pairs->bindings[1].name;
    for (std::size_t index = 0; index < predicates.size(); ++index) {
        if (stage_at(staging.where, index) != ClauseStage::Row) {
            continue;
        }
        const auto& predicate = *predicates[index];
        for (const auto& conjunct : chain_paths(predicate, {}, "and")) {
            if (binary_at(predicate, conjunct, "or") == nullptr) {
                continue;
            }
            std::vector<UnionBranch> branches;
            for (const auto& disjunct : chain_paths(predicate, conjunct, "or")) {
                UnionBranch branch;
                for (const auto& atom : chain_paths(predicate, disjunct, "and")) {
                    if (!branch.rows.has_value()) {
                        branch.rows = relation_rows_at(rule, index, atom);
                    }
                    const auto* equality = binary_at(predicate, atom, "==");
                    if (branch.identity.has_value() || equality == nullptr) {
                        continue;
                    }
                    auto key = equality_key(*equality, atom, index, 1, indexed_name, pair_scope);
                    if (key.has_value() && !key->trait.has_value()) {
                        branch.identity = std::move(key);
                    }
                }
                if (!branch.rows.has_value() && !branch.identity.has_value()) {
                    branches.clear();
                    break;
                }
                if (branch.rows.has_value()) {
                    branch.identity.reset();
                }
                branches.push_back(std::move(branch));
            }
            if (!branches.empty()) {
                return branches;
            }
        }
    }
    return {};
}

std::unique_ptr<ExprNode> SemanticAnalyzer::inline_pure_call(const CallExpr& call) const {
    const auto* callee = std::get_if<IdentExpr>(&call.callee->expr);
    const auto found   = callee == nullptr ? func_nodes_.end() : func_nodes_.find(callee->name);
    if (found == func_nodes_.end() || found->second->is_extern || call.has_named_args() ||
        found->second->params.size() != call.args.size()) {
        return nullptr;
    }
    const auto& func = *found->second;
    std::unordered_map<std::string, const ExprNode*> names;
    for (std::size_t index = 0; index < func.params.size(); ++index) {
        names[func.params[index].name] = call.args[index].get();
    }
    std::vector<std::unique_ptr<ExprNode>> locals;
    for (const auto& statement : func.body) {
        if (const auto* let = std::get_if<LetStmt>(&statement->stmt); let != nullptr && !let->is_mutable) {
            auto value = clone_expr(*let->value);
            substitute_names(*value, names);
            names[let->name] = value.get();
            locals.push_back(std::move(value));
            continue;
        }
        const auto* ret = std::get_if<ReturnStmt>(&statement->stmt);
        if (ret == nullptr || !ret->value.has_value() || statement != func.body.back()) {
            return nullptr;
        }
        auto result = clone_expr(**ret->value);
        substitute_names(*result, names);
        return result;
    }
    return nullptr;
}

std::vector<std::shared_ptr<const ExprNode>> SemanticAnalyzer::region_conjuncts(const RuleNode& rule,
                                                                                const RuleStaging& staging) const {
    std::vector<std::shared_ptr<const ExprNode>> conjuncts;
    const auto& predicates = rule.where_clause->predicates;
    for (std::size_t index = 0; index < predicates.size(); ++index) {
        if (stage_at(staging.where, index) != ClauseStage::Row) {
            continue;
        }
        for (const auto& path : chain_paths(*predicates[index], {}, "and")) {
            const auto* node = resolve_expr_path(*predicates[index], path);
            const auto* call = std::get_if<CallExpr>(&node->expr);
            std::shared_ptr<const ExprNode> inlined =
                call == nullptr ? nullptr : std::shared_ptr<const ExprNode>(inline_pure_call(*call));
            if (inlined == nullptr) {
                conjuncts.push_back(owned_copy(*node));
                continue;
            }
            for (const auto& part : chain_paths(*inlined, {}, "and")) {
                conjuncts.emplace_back(inlined, resolve_expr_path(*inlined, part));
            }
        }
    }
    return conjuncts;
}

std::optional<GridRegionPlan> SemanticAnalyzer::grid_region_on(
    const RuleNode& rule,
    const PairScope& pair_scope,
    std::size_t region,
    const std::vector<std::shared_ptr<const ExprNode>>& conjuncts) const {
    const auto& region_name = rule.pairs->bindings[region].name;
    std::optional<SymbolId> trait;
    std::map<std::string, GridRegionAxis> bounds;
    std::shared_ptr<const ExprNode> radius_sq;
    const auto ranged = [&](const ExprNode& expr) -> const ResolvedField* {
        const auto field = member_key_field(expr, region, region_name, pair_scope);
        if (!field.has_value() || !field->second->range.has_value() || field->second->type.kind != TypeKind::Int ||
            (trait.has_value() && *trait != field->first)) {
            return nullptr;
        }
        trait = field->first;
        return field->second;
    };
    const auto free_of_region = [&](const ExprNode& expr) { return !reads_pair_binding(expr, pair_scope, region); };
    using Centers           = std::vector<std::pair<std::string, std::shared_ptr<const ExprNode>>>;
    const auto disk_centers = [&](const ExprNode& sum) {
        Centers centers;
        std::vector<std::pair<int, const ExprNode*>> squares;
        linear_terms(sum, 1, squares);
        for (const auto& [sign, square] : squares) {
            const auto* product = std::get_if<BinaryExpr>(&square->expr);
            if (sign < 0 || product == nullptr || product->op != "*" || !same_expr(*product->left, *product->right)) {
                return Centers{};
            }
            std::vector<std::pair<int, const ExprNode*>> terms;
            linear_terms(*product->left, 1, terms);
            const auto field_term =
                std::ranges::find_if(terms, [&](const auto& term) { return ranged(*term.second) != nullptr; });
            if (field_term == terms.end()) {
                return Centers{};
            }
            const auto* field   = ranged(*field_term->second);
            const int direction = field_term->first;
            terms.erase(field_term);
            if (terms.empty() ||
                !std::ranges::all_of(terms, [&](const auto& term) { return free_of_region(*term.second); })) {
                return Centers{};
            }
            for (auto& term : terms) {
                term.first *= -direction;
            }
            centers.emplace_back(field->name, std::shared_ptr<const ExprNode>(signed_sum(terms)));
        }
        return centers;
    };
    for (const auto& conjunct : conjuncts) {
        const auto* comparison = std::get_if<BinaryExpr>(&conjunct->expr);
        if (comparison == nullptr) {
            continue;
        }
        const bool above = comparison->op == ">=" || comparison->op == ">";
        const bool below = comparison->op == "<=" || comparison->op == "<";
        if (!above && !below) {
            continue;
        }
        for (std::uint8_t side = 0; side < 2; ++side) {
            const auto& member = side == 0 ? *comparison->left : *comparison->right;
            const auto& bound  = side == 0 ? *comparison->right : *comparison->left;
            const auto* field  = free_of_region(bound) ? ranged(member) : nullptr;
            if (field == nullptr) {
                continue;
            }
            auto& axis = bounds[field->name];
            auto& slot = (side == 0) == above ? axis.lo : axis.hi;
            if (slot == nullptr) {
                slot = owned_copy(bound);
            }
            break;
        }
        if (!below || !free_of_region(*comparison->right)) {
            continue;
        }
        const auto centers = disk_centers(*comparison->left);
        for (const auto& [field, center] : centers) {
            bounds[field].center = center;
        }
        if (!centers.empty()) {
            radius_sq = owned_copy(*comparison->right);
        }
    }
    const auto* declaration = trait.has_value() ? find_resolved_trait(*trait) : nullptr;
    if (declaration == nullptr || bounds.empty()) {
        return std::nullopt;
    }
    GridRegionPlan plan{.region_binding = region, .trait = *trait, .axes = {}, .radius_sq = std::move(radius_sq)};
    std::string shared_container;
    for (const auto& field : declaration->fields) {
        if (!field.is_let || !field.range.has_value() || field.type.kind != TypeKind::Int) {
            continue;
        }
        std::string container;
        const auto domain = key_domain(field, container);
        if (domain == KeyDomain::Unbounded ||
            (!container.empty() && !shared_container.empty() && container != shared_container)) {
            return std::nullopt;
        }
        shared_container = container.empty() ? shared_container : container;
        auto axis        = bounds.contains(field.name) ? bounds.at(field.name) : GridRegionAxis{};
        axis.field       = field.name;
        axis.domain      = domain;
        plan.axes.push_back(std::move(axis));
    }
    plan.container = shared_container;
    return plan;
}

std::optional<GridRegionPlan> SemanticAnalyzer::recognize_grid_region(const RuleNode& rule,
                                                                      const PairScope& pair_scope,
                                                                      const RuleStaging& staging) const {
    return grid_region_on(rule, pair_scope, 1, region_conjuncts(rule, staging));
}

PairPlan SemanticAnalyzer::plan_pair_pass(const RuleNode& rule,
                                          const PairScope& pair_scope,
                                          const HandlerContract& contract) const {
    PairPlan plan{.location = rule.pairs->location};
    if (contract.spatial_join.has_value()) {
        plan.kind = PairPlanKind::Spatial;
        return plan;
    }
    if (contract.equality_join.has_value()) {
        plan.kind = PairPlanKind::Equality;
        return plan;
    }
    if (row_binding_name(rule) != nullptr) {
        plan.kind = find_row_end_join(rule).has_value() ? PairPlanKind::RelationRows : PairPlanKind::Product;
        return plan;
    }
    if (rule.pairs->bindings.size() != 2 || !rule.where_clause.has_value()) {
        return plan;
    }
    const auto& predicates = rule.where_clause->predicates;
    for (std::size_t index = 0; index < predicates.size(); ++index) {
        if (stage_at(contract.staging.where, index) != ClauseStage::Row) {
            continue;
        }
        for (const auto& path : chain_paths(*predicates[index], {}, "and")) {
            if (auto rows = relation_rows_at(rule, index, path)) {
                plan.kind = PairPlanKind::RelationRows;
                plan.rows = std::move(rows);
                return plan;
            }
        }
    }
    if (auto branches = recognize_union(rule, pair_scope, contract.staging); !branches.empty()) {
        plan.kind           = PairPlanKind::Union;
        plan.union_branches = std::move(branches);
        return plan;
    }
    if (auto grid = recognize_grid_region(rule, pair_scope, contract.staging)) {
        plan.kind = PairPlanKind::GridRegion;
        plan.grid = std::move(grid);
    }
    return plan;
}

template <typename S>
void SemanticAnalyzer::collect_statement_deps(const S& s, RuleDependency& dep) {
    if constexpr (std::is_same_v<S, LetStmt> || std::is_same_v<S, VarAssign>) {
        if constexpr (std::is_same_v<S, VarAssign>) {
            dep.writes.insert(s.name);
        }
    } else if constexpr (std::is_same_v<S, EmitStmt>) {
        dep.emits.insert(s.event_name);
    } else if constexpr (std::is_same_v<S, ProjectTraitStmt>) {
        dep.writes.insert(s.trait_name);
    } else if constexpr (std::is_same_v<S, ForeachStmt>) {
        collect_rule_deps(s.body, dep);
    } else if constexpr (std::is_same_v<S, IfStmt>) {
        collect_rule_deps(s.then_body, dep);
        for (const auto& branch : s.else_if_branches) {
            collect_rule_deps(branch.body, dep);
        }
        collect_rule_deps(s.else_body, dep);
    } else if constexpr (std::is_same_v<S, MatchStmt>) {
        for (const auto& arm : s.arms) {
            if (s.kind == MatchKind::Trait && !arm.is_wildcard()) {
                dep.reads.insert(arm.trait_name());
            }
            collect_rule_deps(arm.body, dep);
        }
    }
}

void SemanticAnalyzer::collect_rule_deps(const std::vector<std::unique_ptr<StmtNode>>& stmts, RuleDependency& dep) {
    for (const auto& stmt : stmts) {
        std::visit([this, &dep](auto& s) { collect_statement_deps(s, dep); }, stmt->stmt);
    }
}

// ── Dynamic ECS: Helpers ────────────────────────────────────────────────────

bool SemanticAnalyzer::is_trait_declared(const std::string& name) const {
    return try_resolve_ref_of_kind(name, {SymbolKind::Trait}).has_value();
}

bool SemanticAnalyzer::imported_symbols_contain_non_template(const ImportedSymbols& symbols, const std::string& name) {
    return symbols.traits.contains(name) || symbols.structs.contains(name) || symbols.enums.contains(name) ||
           symbols.funcs.contains(name) || symbols.events.contains(name);
}

bool SemanticAnalyzer::local_non_template_symbol_exists(const std::string& name) const {
    return trait_names_.contains(name) || entity_names_.contains(name) || struct_names_.contains(name) ||
           enum_names_.contains(name) || event_names_.contains(name) || func_names_.contains(name) ||
           rule_names_.contains(name) || const_initializers_.contains(name) || asset_decl_types_.contains(name) ||
           result_.inputs.contains(name) || use_names_.contains(name);
}

bool SemanticAnalyzer::imported_non_template_symbol_exists(const std::string& name) const {
    if (imports_.trait_providers.contains(name) || imports_.struct_providers.contains(name) ||
        imports_.enum_providers.contains(name) || imports_.func_providers.contains(name)) {
        return true;
    }
    return std::ranges::any_of(imports_.modules,
                               [&name](const auto& entry) { return entry.second.events.contains(name); });
}

bool SemanticAnalyzer::resolve_archetype_template_use(const ArchetypeTemplateUseEntry& use,
                                                      const std::string& archetype_kind,
                                                      const std::string& archetype_name) {
    auto report_non_template = [this, &use, &archetype_kind, &archetype_name](const std::string& referenced) {
        errors_.error(use.location,
                      "archetype-body use '" + use.template_name + "' in " + archetype_kind + " '" + archetype_name +
                          "' must reference a template; '" + referenced + "' is not a template");
    };

    const auto dot = use.template_name.rfind('.');
    if (dot != std::string::npos) {
        const auto qualifier     = use.template_name.substr(0, dot);
        const auto template_name = use.template_name.substr(dot + 1);

        auto module_it = imports_.modules.find(qualifier);
        if (module_it == imports_.modules.end()) {
            errors_.error(use.location, "unknown module qualifier '" + qualifier + "' in archetype-body template use");
            return false;
        }

        if (module_it->second.templates.contains(template_name)) {
            return true;
        }

        auto non_pub_it = imports_.non_pub_template_names.find(qualifier);
        if (non_pub_it != imports_.non_pub_template_names.end() && non_pub_it->second.contains(template_name)) {
            errors_.error(use.location,
                          "template '" + template_name + "' is not public in module '" + qualifier +
                              "'; did you mean to mark it as 'pub'?");
            return false;
        }

        if (imported_symbols_contain_non_template(module_it->second, template_name)) {
            report_non_template(template_name);
            return false;
        }

        errors_.error(use.location, "unknown template '" + template_name + "' in module '" + qualifier + "'");
        return false;
    }

    if (template_names_.contains(use.template_name)) {
        return true;
    }

    if (local_non_template_symbol_exists(use.template_name)) {
        report_non_template(use.template_name);
        return false;
    }

    if (!imports_.empty()) {
        auto provider_it = imports_.template_providers.find(use.template_name);
        if (provider_it != imports_.template_providers.end()) {
            if (find_std_core_provider(imports_, provider_it->second).has_value()) {
                return true;
            }
            errors_.error(use.location,
                          imported_reference_diagnostic(imports_, "template", use.template_name, provider_it->second));
            return false;
        }

        for (const auto& [qualifier, names] : imports_.non_pub_template_names) {
            if (names.contains(use.template_name)) {
                errors_.error(use.location,
                              "template '" + use.template_name + "' is not public in module '" + qualifier +
                                  "'; did you mean to mark it as 'pub'?");
                return false;
            }
        }

        if (imported_non_template_symbol_exists(use.template_name)) {
            report_non_template(use.template_name);
            return false;
        }
    }

    errors_.error(use.location, "undefined template '" + use.template_name + "' in archetype-body use");
    return false;
}

const ResolvedTrait* SemanticAnalyzer::find_qualified_trait(const std::string& name, std::size_t dot) const {
    auto qualifier  = name.substr(0, dot);
    auto local_name = name.substr(dot + 1);

    // Local canonical ID: strip the current module prefix.
    if (qualifier == current_module_name_) {
        auto lit = result_.traits.find(local_name);
        if (lit != result_.traits.end()) {
            return &lit->second;
        }
    }

    // Qualifier matches an alias/module in imports.
    auto mod_it = imports_.modules.find(qualifier);
    if (mod_it != imports_.modules.end()) {
        auto tit = mod_it->second.traits.find(local_name);
        if (tit != mod_it->second.traits.end()) {
            return &tit->second;
        }
    }

    // Full canonical ID scan: find the trait whose canonical_id matches.
    for (const auto& [q, syms] : imports_.modules) {
        for (const auto& [local, trait] : syms.traits) {
            if (trait.canonical_id == name) {
                return &trait;
            }
        }
    }
    for (const auto& [local, trait] : result_.traits) {
        if (trait.canonical_id == name) {
            return &trait;
        }
    }
    return nullptr;
}

const ResolvedTrait* SemanticAnalyzer::find_resolved_trait(const std::string& name) const {
    auto it = result_.traits.find(name);
    if (it != result_.traits.end()) {
        return &it->second;
    }
    // Handle canonical IDs and qualified references (dotted names).
    auto dot = name.rfind('.');
    if (dot != std::string::npos) {
        return find_qualified_trait(name, dot);
    }
    const auto provider = imports_.trait_providers.find(name);
    if (provider == imports_.trait_providers.end()) {
        return nullptr;
    }
    const auto prelude = find_std_core_provider(imports_, provider->second);
    if (!prelude.has_value()) {
        return nullptr;
    }
    const auto module = imports_.modules.find(*prelude);
    if (module == imports_.modules.end()) {
        return nullptr;
    }
    const auto trait = module->second.traits.find(name);
    return trait == module->second.traits.end() ? nullptr : &trait->second;
}

const ResolvedTrait* SemanticAnalyzer::find_resolved_trait(const SymbolId& symbol) const {
    if (symbol.kind != SymbolKind::Trait) {
        return nullptr;
    }

    if (symbol.module.name == current_module_name_) {
        if (auto it = result_.traits.find(symbol.local_name); it != result_.traits.end()) {
            return &it->second;
        }
    }

    const auto canonical = make_canonical_id(symbol);
    for (const auto& [_, syms] : imports_.modules) {
        if (syms.module_name != symbol.module.name) {
            continue;
        }
        if (auto it = syms.traits.find(symbol.local_name); it != syms.traits.end()) {
            return &it->second;
        }
        for (const auto& [trait_name, trait] : syms.traits) {
            if ((trait.symbol_id.has_value() && *trait.symbol_id == symbol) || trait.canonical_id == canonical) {
                return &trait;
            }
        }
    }

    for (const auto& [_, trait] : result_.traits) {
        if ((trait.symbol_id.has_value() && *trait.symbol_id == symbol) || trait.canonical_id == canonical) {
            return &trait;
        }
    }

    return nullptr;
}

const ResolvedTrait* SemanticAnalyzer::find_resolved_trait(const std::optional<SymbolId>& symbol,
                                                           const std::string& fallback_name) const {
    if (symbol.has_value()) {
        if (const auto* trait = find_resolved_trait(*symbol); trait != nullptr) {
            return trait;
        }
    }
    return find_resolved_trait(fallback_name);
}

const ResolvedFunc* SemanticAnalyzer::find_resolved_func(const SymbolId& symbol) const {
    if (symbol.kind != SymbolKind::Func) {
        return nullptr;
    }
    if (symbol.module == current_module_id_) {
        const auto found = result_.funcs.find(symbol.local_name);
        return found == result_.funcs.end() ? nullptr : &found->second;
    }
    for (const auto& [_, imported] : imports_.modules) {
        if (imported.module_name != symbol.module.name) {
            continue;
        }
        const auto found = imported.funcs.find(symbol.local_name);
        if (found != imported.funcs.end()) {
            return &found->second;
        }
    }
    return nullptr;
}

const ResolvedStruct* SemanticAnalyzer::find_imported_struct(const std::string& module, const std::string& name) const {
    for (const auto& [_, imported] : imports_.modules) {
        if (imported.module_name != module) {
            continue;
        }
        if (const auto found = imported.structs.find(name); found != imported.structs.end()) {
            return &found->second;
        }
    }
    return nullptr;
}

const ResolvedStruct* SemanticAnalyzer::find_resolved_struct(const SymbolId& symbol) const {
    if (symbol.kind != SymbolKind::Struct) {
        return nullptr;
    }
    if (symbol.module == current_module_id_) {
        const auto found = result_.structs.find(symbol.local_name);
        return found == result_.structs.end() ? nullptr : &found->second;
    }
    return find_imported_struct(symbol.module.name, symbol.local_name);
}

std::optional<SymbolId> SemanticAnalyzer::resolve_struct_callee(const ExprNode& callee) const {
    auto segments = callee_chain_segments(callee);
    if (!segments.has_value()) {
        return std::nullopt;
    }
    auto resolved = resolve_name(*segments);
    if (!resolved.has_value() || !resolved->member_segments.empty() || resolved->symbol.kind != SymbolKind::Struct) {
        return std::nullopt;
    }
    return resolved->symbol;
}

// `input.pressed(...)` calls `std.input.pressed` whatever alias the module gives `std.input`.
static bool is_built_in_input_call(const std::vector<std::string>& segments) {
    return segments.size() == 2 && segments.front() == "input";
}

// `alias.name(...)` where the imported module declares nothing named `name`.
void SemanticAnalyzer::check_module_member_call(const CallExpr& call) {
    if (call.resolved_callee_id.has_value() || call.resolved_struct_id.has_value() ||
        is_std_text_format_callee(*call.callee)) {
        return;
    }
    const auto segments = callee_chain_segments(*call.callee);
    if (!segments.has_value() || segments->size() != 2) {
        return;
    }
    if (is_built_in_input_call(*segments)) {
        errors_.error(call.location,
                      find_imported_module("std.input") == nullptr
                          ? "`input." + segments->back() + "` needs `use std.input`"
                          : "unknown function '" + segments->back() + "' in module 'std.input'");
        return;
    }
    const auto module = imports_.modules.find(segments->front());
    if (module == imports_.modules.end() || resolve_name(*segments).has_value()) {
        return;
    }
    errors_.error(call.location,
                  "unknown function '" + segments->back() + "' in module '" + module->second.module_name + "'");
}

// `alias.Struct(field = ...)` parses as a named-argument query call; once the
// callee is known to be a struct it becomes an ordinary construction call.
void SemanticAnalyzer::lower_struct_query_call(ExprNode& expr) const {
    auto* query = std::get_if<QueryCallExpr>(&expr.expr);
    if (query == nullptr || !query->filters.empty()) {
        return;
    }
    auto symbol = resolve_struct_callee(*query->callee);
    if (!symbol.has_value()) {
        return;
    }
    CallExpr call;
    call.callee             = std::move(query->callee);
    call.resolved_struct_id = std::move(symbol);
    call.location           = query->location;
    for (auto& argument : query->named_args) {
        call.args.push_back(std::move(argument.value));
        call.arg_names.push_back(std::move(argument.name));
    }
    expr.expr = std::move(call);
}

TypeInfo SemanticAnalyzer::infer_struct_construction_type(
    const CallExpr& call,
    const SourceLocation& location,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& local_bindings,
    const ResolvedStruct* handler_event,
    const PairScope* pair_scope) const {
    const auto& symbol    = *call.resolved_struct_id;
    const auto& name      = symbol.local_name;
    const auto* structure = find_resolved_struct(symbol);
    const auto type       = make_resolved_user_type(TypeKind::Struct, symbol, name);
    if (structure == nullptr) {
        return type;
    }
    std::unordered_set<std::string> given;
    for (std::size_t index = 0; index < call.args.size(); ++index) {
        const auto& value      = *call.args[index];
        const auto& field_name = index < call.arg_names.size() ? call.arg_names[index] : std::string{};
        const auto actual      = infer_expr_type(value, filter_bindings, local_bindings, handler_event, pair_scope);
        if (field_name.empty()) {
            errors_.error(value.location, "struct '" + name + "' fields must be named: write `field = value`");
            continue;
        }
        if (!given.insert(field_name).second) {
            errors_.error(value.location, std::format("struct '{}' field '{}' is given more than once", name, field_name));
            continue;
        }
        const auto* field = find_field_in(structure->fields, field_name);
        if (field == nullptr) {
            errors_.error(value.location, std::format("struct '{}' has no field '{}'", name, field_name));
            continue;
        }
        const bool kinds_differ = actual.kind != TypeKind::Unknown && field->type.kind != TypeKind::Unknown &&
                                  actual.kind != field->type.kind;
        if (kinds_differ || struct_types_mismatch(field->type, actual)) {
            errors_.error(value.location,
                          std::format("'{}' does not match field '{}' of type '{}' in struct '{}'",
                                      type_display_name(actual), field_name, type_display_name(field->type), name));
        }
    }
    for (const auto& field : structure->fields) {
        if (!given.contains(field.name)) {
            errors_.error(location, "struct '" + name + "' is missing field '" + field.name + "'");
        }
    }
    return type;
}

const ResolvedStruct* SemanticAnalyzer::find_resolved_event(const std::string& name) const {
    auto it = event_structs_.find(name);
    if (it != event_structs_.end()) {
        return &it->second;
    }
    return nullptr;
}

// ── Task 3.1: Canonical trait ID resolution ────────────────────────────────────

std::string SemanticAnalyzer::resolve_trait_ref_to_canonical(const std::string& ref, const SourceLocation& loc) {
    // Unified lookup; the string-splitting below only produces diagnostics.
    if (auto resolved = try_resolve_ref_of_kind(ref, {SymbolKind::Trait})) {
        return make_canonical_id(*resolved);
    }

    auto dot = ref.rfind('.');
    if (dot != std::string::npos) {
        auto qualifier  = ref.substr(0, dot);
        auto local_name = ref.substr(dot + 1);

        if (try_resolve_state_ref(qualifier).has_value()) {
            errors_.error(loc, "state '" + qualifier + "' has no variant '" + local_name + "'");
            return "";
        }
        if (qualifier != current_module_name_ && find_imported_module(qualifier) == nullptr) {
            errors_.error(loc, "unknown module qualifier '" + qualifier + "' in trait reference");
            return "";
        }
        auto np_it = imports_.non_pub_trait_names.find(qualifier);
        if (np_it != imports_.non_pub_trait_names.end() && np_it->second.contains(local_name)) {
            errors_.error(loc, "trait '" + local_name + "' is not public in module '" + qualifier + "'");
        } else {
            errors_.error(loc, "unknown trait '" + local_name + "' in module '" + qualifier + "'");
        }
        return "";
    }

    // Bare name provided only by ordinary (non-prelude) imports: point at the
    // qualified spelling.
    if (!imports_.empty()) {
        auto pit = imports_.trait_providers.find(ref);
        if (pit != imports_.trait_providers.end() && !pit->second.empty() &&
            !find_std_core_provider(imports_, pit->second).has_value()) {
            errors_.error(loc, imported_reference_diagnostic(imports_, "trait", ref, pit->second));
            return "";
        }
    }

    return "";  // not found; caller reports error as needed
}

std::optional<SymbolId> SemanticAnalyzer::try_resolve_trait_ref_to_symbol(const std::string& ref) const {
    return try_resolve_ref_of_kind(ref, {SymbolKind::Trait});
}

std::optional<SymbolId> SemanticAnalyzer::try_resolve_state_ref(const std::string& ref) const {
    return try_resolve_ref_of_kind(ref, {SymbolKind::State});
}

std::optional<SymbolId> SemanticAnalyzer::try_resolve_trait_or_slot_ref(const std::string& ref) const {
    if (auto trait = try_resolve_trait_ref_to_symbol(ref)) {
        return trait;
    }
    if (auto state = try_resolve_state_ref(ref)) {
        return state_slot_trait(*state);
    }
    return std::nullopt;
}

const ResolvedState* SemanticAnalyzer::find_resolved_state(const SymbolId& state) const {
    if (state.kind != SymbolKind::State) {
        return nullptr;
    }
    if (state.module == current_module_id_) {
        const auto found = result_.states.find(state.local_name);
        return found == result_.states.end() ? nullptr : &found->second;
    }
    for (const auto& [_, imported] : imports_.modules) {
        if (imported.module_name != state.module.name) {
            continue;
        }
        if (const auto found = imported.states.find(state.local_name); found != imported.states.end()) {
            return &found->second;
        }
    }
    return nullptr;
}

const ResolvedState* SemanticAnalyzer::state_of_trait(const std::optional<SymbolId>& trait) const {
    if (!trait.has_value()) {
        return nullptr;
    }
    const auto* declaration = find_resolved_trait(*trait);
    if (declaration == nullptr || !declaration->state.has_value()) {
        return nullptr;
    }
    return find_resolved_state(*declaration->state);
}

// ── Task 3.3: Canonical event ID resolution ─────────────────────────────────────

std::optional<SymbolId> SemanticAnalyzer::try_resolve_event_ref_to_symbol(const std::string& ref) const {
    // Unqualified: locally declared event takes priority over prelude; the
    // shared wrapper preserves this because resolve_name consults
    // module_scope_symbols_ (locally declared symbols only) before std.core.
    return try_resolve_ref_of_kind(ref, {SymbolKind::Event});
}

std::optional<SymbolId> SemanticAnalyzer::try_resolve_phase_ref_to_symbol(const std::string& ref) const {
    return try_resolve_ref_of_kind(ref, {SymbolKind::Phase});
}

std::optional<ResolvedHandlerTrigger> SemanticAnalyzer::try_resolve_handler_trigger(const std::string& ref) const {
    auto symbol = try_resolve_ref_of_kind(ref, {SymbolKind::Event, SymbolKind::Phase});
    if (symbol.has_value()) {
        const auto kind = symbol->kind == SymbolKind::Phase ? HandlerTriggerKind::Phase : HandlerTriggerKind::Event;
        return ResolvedHandlerTrigger{.kind = kind, .symbol = *symbol};
    }
    return try_resolve_render_stage_trigger(ref);
}

void SemanticAnalyzer::synthesize_lost_markers() {
    for (const auto& link : link_fields(result_.traits)) {
        const auto* holder = find_resolved_trait(link.holder);
        ResolvedTrait marker;
        marker.name = link.marker.local_name;
        assign_canonical_identity(marker, link.marker);
        marker.is_pub    = holder != nullptr && holder->is_pub;
        marker.is_stdlib = holder != nullptr && holder->is_stdlib;
        marker.lost_link = LostLink{.holder = link.holder, .field = link.field};
        if (!result_.traits.emplace(link.marker.local_name, std::move(marker)).second) {
            errors_.error({}, "trait '" + link.marker.local_name + "' has the name of a link's lost marker; rename it");
        }
    }
}

std::optional<LostLink> SemanticAnalyzer::lost_link_of(const EventHandlerNode& handler) const {
    if (handler.trigger_form != HandlerTriggerForm::Lost || !handler.resolved_trigger.has_value()) {
        return std::nullopt;
    }
    const auto* marker = find_resolved_trait(handler.resolved_trigger->symbol);
    return marker == nullptr ? std::nullopt : marker->lost_link;
}

// `on lost H.f`: the `on added` of the lost marker of link field `f` of trait or variant `H`.
std::optional<ResolvedHandlerTrigger> SemanticAnalyzer::try_resolve_lost_trigger(const EventHandlerNode& handler) const {
    const auto dot = handler.event_name.rfind('.');
    if (dot == std::string::npos) {
        return std::nullopt;
    }
    const auto holder = try_resolve_trait_ref_to_symbol(handler.event_name.substr(0, dot));
    const auto* trait = holder.has_value() ? find_resolved_trait(*holder) : nullptr;
    const auto* field = trait == nullptr ? nullptr : find_field_in(trait->fields, handler.event_name.substr(dot + 1));
    if (field == nullptr || !is_link_type(field->type)) {
        return std::nullopt;
    }
    return ResolvedHandlerTrigger{.kind = HandlerTriggerKind::TraitAdded, .symbol = lost_marker_symbol(*holder, field->name)};
}

std::optional<ResolvedHandlerTrigger> SemanticAnalyzer::try_resolve_lifecycle_trigger(
    const EventHandlerNode& handler) const {
    if (handler.trigger_form == HandlerTriggerForm::Lost) {
        return try_resolve_lost_trigger(handler);
    }
    auto trait = try_resolve_trait_ref_to_symbol(handler.event_name);
    if (!trait.has_value()) {
        return std::nullopt;
    }
    const auto kind = handler.trigger_form == HandlerTriggerForm::Added ? HandlerTriggerKind::TraitAdded
                                                                        : HandlerTriggerKind::TraitRemoved;
    return ResolvedHandlerTrigger{.kind = kind, .symbol = *trait};
}

// `render.vertex` / `render.fragment`: the stage triggers of std.core.render, however it is spelled.
std::optional<ResolvedHandlerTrigger> SemanticAnalyzer::try_resolve_render_stage_trigger(const std::string& ref) const {
    auto resolved = resolve_name(dotted_segments(ref));
    if (!resolved.has_value() || resolved->symbol != drawing_rule_trigger().symbol ||
        resolved->member_segments.size() != 1) {
        return std::nullopt;
    }
    const auto& stage = resolved->member_segments.front();
    if (stage != "vertex" && stage != "fragment") {
        return std::nullopt;
    }
    return drawing_stage_trigger(stage == "vertex");
}

void SemanticAnalyzer::diagnose_unresolved_handler_trigger(const std::string& owner_desc,
                                                            const std::string& event_name,
                                                            const SourceLocation& loc) const {
    if (event_name == "spawn") {
        errors_.error(loc,
                      "'spawn' is no longer an event; use `on added <Trait>` with a trait the new entity carries");
        return;
    }
    if (event_name == "destroy") {
        errors_.error(loc,
                      "'destroy' is no longer an event; add a marker trait (e.g. `Dying`), react with "
                      "`on added Dying`, then `destroy`");
        return;
    }
    auto resolved = resolve_name(dotted_segments(event_name));
    if (resolved.has_value() && resolved->symbol.kind == SymbolKind::Phase && resolved->member_segments.size() == 1 &&
        (resolved->member_segments.front() == "vertex" || resolved->member_segments.front() == "fragment")) {
        errors_.error(loc,
                      "'" + make_canonical_id(resolved->symbol) + "' has no stage '" + resolved->member_segments.front() +
                          "'; only `render.vertex` and `render.fragment` are stages");
        return;
    }
    errors_.error(loc, owner_desc + " handles unknown event or phase '" + event_name + "'");
}

// The built-in fields of a stage, read and written through the stage handler's alias.
std::optional<ResolvedStruct> SemanticAnalyzer::build_render_stage_activation_struct(const SymbolId& symbol) {
    ResolvedStruct activation;
    if (symbol == drawing_stage_trigger(true).symbol) {
        for (const auto& field : drawing_vertex_input_fields()) {
            activation.fields.push_back(ResolvedField{.name = field.name, .type = field.type, .is_let = true});
        }
        for (const auto& field : drawing_vertex_output_fields()) {
            activation.fields.push_back(ResolvedField{.name = field.name, .type = field.type, .is_var = true});
        }
    } else if (symbol == drawing_stage_trigger(false).symbol) {
        for (const auto& field : drawing_fragment_input_fields()) {
            activation.fields.push_back(ResolvedField{.name = field.name, .type = field.type, .is_let = true});
        }
        for (const auto& field : drawing_fragment_output_fields()) {
            activation.fields.push_back(ResolvedField{.name = field.name, .type = field.type, .is_var = true});
        }
    } else {
        return std::nullopt;
    }
    activation.name = symbol.local_name;
    assign_canonical_identity(activation, symbol);
    return activation;
}

bool SemanticAnalyzer::is_external_event(const SymbolId& symbol) const {
    if (symbol.kind != SymbolKind::Event) {
        return false;
    }
    if (symbol.module == current_module_id_) {
        if (const auto it = result_.events.find(symbol.local_name); it != result_.events.end()) {
            return it->second.is_external;
        }
        return false;
    }
    for (const auto& [_, imported] : imports_.modules) {
        if (imported.module_name != symbol.module.name) {
            continue;
        }
        if (const auto it = imported.event_symbols.find(symbol.local_name); it != imported.event_symbols.end()) {
            return it->second.is_external;
        }
    }
    return false;
}

const std::vector<ResolvedField>* SemanticAnalyzer::find_event_fields(const SymbolId& symbol) const {
    if (symbol.kind != SymbolKind::Event) {
        return nullptr;
    }
    if (symbol.module == current_module_id_) {
        if (const auto found = result_.events.find(symbol.local_name); found != result_.events.end()) {
            return &found->second.fields;
        }
        return nullptr;
    }
    for (const auto& [_, imported] : imports_.modules) {
        if (imported.module_name != symbol.module.name) {
            continue;
        }
        if (const auto found = imported.event_symbols.find(symbol.local_name); found != imported.event_symbols.end()) {
            return &found->second.fields;
        }
    }
    return nullptr;
}

const ResolvedPhase* SemanticAnalyzer::find_local_phase(const SymbolId& symbol) const {
    if (symbol.kind != SymbolKind::Phase || symbol.module != current_module_id_) {
        return nullptr;
    }
    const auto found = result_.phases.find(symbol.local_name);
    return found == result_.phases.end() ? nullptr : &found->second;
}

const ImportedPhase* SemanticAnalyzer::find_imported_phase(const SymbolId& symbol) const {
    if (symbol.kind != SymbolKind::Phase || symbol.module == current_module_id_) {
        return nullptr;
    }
    for (const auto& [_, imported] : imports_.modules) {
        if (imported.module_name != symbol.module.name) {
            continue;
        }
        if (const auto found = imported.phase_symbols.find(symbol.local_name); found != imported.phase_symbols.end()) {
            return &found->second;
        }
    }
    return nullptr;
}

const std::vector<ResolvedField>* SemanticAnalyzer::find_phase_fields(const SymbolId& symbol) const {
    if (const auto* local = find_local_phase(symbol); local != nullptr) {
        return &local->fields;
    }
    if (const auto* imported = find_imported_phase(symbol); imported != nullptr) {
        return &imported->fields;
    }
    return nullptr;
}

// ── Task 3.4: Canonical rule ID resolution ──────────────────────────────────────

std::optional<SymbolId> SemanticAnalyzer::try_resolve_rule_ref_to_symbol(const std::string& ref) const {
    return try_resolve_ref_of_kind(ref, {SymbolKind::Rule});
}

std::optional<SymbolId> SemanticAnalyzer::resolve_rule_after_ref_to_symbol(
    const std::string& ref,
    const SourceLocation& /*loc*/,
    const std::unordered_set<std::string>& /*local_rule_names*/) const {
    // All locally declared rules are registered in module_scope_symbols_,
    // which resolve_name consults, so the caller-collected name set is
    // redundant with the unified lookup.
    return try_resolve_ref_of_kind(ref, {SymbolKind::Rule});
}

// ── Task 3.5: Canonical template/entity ID resolution ───────────────────────────

std::optional<SymbolId> SemanticAnalyzer::try_resolve_template_ref_to_symbol(const std::string& ref) const {
    // Spawn/template references accept both template and entity declarations.
    return try_resolve_ref_of_kind(ref, {SymbolKind::Template, SymbolKind::Entity});
}

// ── Task 3.6: Canonical func ID resolution ──────────────────────────────────────

std::optional<SymbolId> SemanticAnalyzer::try_resolve_func_ref_to_symbol(const std::string& ref) const {
    // Missing-SymbolId fallback (synthesizing from the func's declaring module)
    // lives in lookup_imported_symbol via resolved_decl_symbol.
    return try_resolve_ref_of_kind(ref, {SymbolKind::Func});
}

// ── Unified name resolution (unified-name-resolution change, D1/D2/D4) ──────

const ImportedSymbols* SemanticAnalyzer::find_imported_module(const std::string& qualifier_or_canonical) const {
    auto it = imports_.modules.find(qualifier_or_canonical);
    if (it != imports_.modules.end()) {
        return &it->second;
    }
    // Canonical module paths are valid qualifiers even when the module was
    // imported under an alias (spec: alias and canonical are interchangeable).
    // Exact qualifier keys (aliases) win over the canonical scan; aliases are
    // single identifiers, so only dot-free module names can ever collide.
    for (const auto& [_, syms] : imports_.modules) {
        if (syms.module_name == qualifier_or_canonical) {
            return &syms;
        }
    }
    return nullptr;
}

std::optional<SymbolId> SemanticAnalyzer::lookup_imported_symbol(const ImportedSymbols& syms, const std::string& name) {
    // A state's slot trait shares its name, so the state wins.
    if (auto state_it = syms.states.find(name); state_it != syms.states.end()) {
        return resolved_decl_symbol(state_it->second, SymbolKind::State, syms.module_name, name);
    }
    // One namespace per module: at most one of these maps can hold the name.
    if (auto trait_it = syms.traits.find(name); trait_it != syms.traits.end()) {
        return resolved_decl_symbol(trait_it->second, SymbolKind::Trait, syms.module_name, name);
    }
    if (auto relation_it = syms.relations.find(name); relation_it != syms.relations.end()) {
        return resolved_decl_symbol(relation_it->second, SymbolKind::Relation, syms.module_name, name);
    }
    if (auto struct_it = syms.structs.find(name); struct_it != syms.structs.end()) {
        return resolved_decl_symbol(struct_it->second, SymbolKind::Struct, syms.module_name, name);
    }
    if (auto enum_it = syms.enums.find(name); enum_it != syms.enums.end()) {
        return resolved_decl_symbol(enum_it->second, SymbolKind::Enum, syms.module_name, name);
    }
    if (auto func_it = syms.funcs.find(name); func_it != syms.funcs.end()) {
        return resolved_decl_symbol(func_it->second, SymbolKind::Func, syms.module_name, name);
    }
    if (auto tmpl_it = syms.templates.find(name); tmpl_it != syms.templates.end()) {
        return tmpl_it->second.symbol_id.value_or(make_symbol_id(SymbolKind::Template, syms.module_name, name));
    }
    if (auto event_it = syms.event_symbols.find(name); event_it != syms.event_symbols.end()) {
        return event_it->second.symbol_id.value_or(make_symbol_id(SymbolKind::Event, syms.module_name, name));
    }
    if (auto phase_it = syms.phase_symbols.find(name); phase_it != syms.phase_symbols.end()) {
        return phase_it->second.symbol_id.value_or(make_symbol_id(SymbolKind::Phase, syms.module_name, name));
    }
    if (auto rule_it = syms.rules.find(name); rule_it != syms.rules.end()) {
        return rule_it->second.symbol_id.value_or(make_symbol_id(SymbolKind::Rule, syms.module_name, name));
    }
    if (auto fs_it = syms.func_symbols.find(name); fs_it != syms.func_symbols.end()) {
        return fs_it->second.symbol_id.value_or(make_symbol_id(SymbolKind::Func, syms.module_name, name));
    }
    if (auto const_it = syms.consts.find(name); const_it != syms.consts.end()) {
        return resolved_decl_symbol(const_it->second, SymbolKind::Const, syms.module_name, name);
    }
    if (syms.assets.contains(name)) {
        return make_symbol_id(SymbolKind::Asset, syms.module_name, name);
    }
    if (syms.inputs.contains(name)) {
        return make_symbol_id(SymbolKind::Input, syms.module_name, name);
    }
    if (auto group_it = syms.groups.find(name); group_it != syms.groups.end() && group_it->second.is_pub) {
        return group_it->second.group;
    }
    return std::nullopt;
}

std::optional<SymbolId> SemanticAnalyzer::lookup_local_symbol(const std::string& name) const {
    auto it = module_scope_symbols_.find(name);
    if (it == module_scope_symbols_.end()) {
        return std::nullopt;
    }
    return it->second;
}

std::optional<ResolvedRef> SemanticAnalyzer::resolve_name(const std::vector<std::string>& segments) const {
    if (segments.empty()) {
        return std::nullopt;
    }

    // Module qualifiers first, longest dotted prefix wins (D2); at least one
    // trailing segment must remain to name the symbol.
    for (std::size_t take = segments.size() - 1; take >= 1; --take) {
        std::string prefix = segments[0];
        for (std::size_t i = 1; i < take; ++i) {
            prefix += "." + segments[i];
        }
        const bool is_current      = prefix == current_module_name_;
        const ImportedSymbols* mod = find_imported_module(prefix);
        if (!is_current && mod == nullptr) {
            continue;
        }

        const std::string& sym_name = segments[take];
        std::vector<std::string> members(segments.begin() + static_cast<std::ptrdiff_t>(take) + 1, segments.end());
        if (is_current) {
            if (auto local = lookup_local_symbol(sym_name)) {
                return ResolvedRef{.symbol = *local, .member_segments = std::move(members)};
            }
        }
        if (mod != nullptr) {
            if (auto imported = lookup_imported_symbol(*mod, sym_name)) {
                return ResolvedRef{.symbol = *imported, .member_segments = std::move(members)};
            }
        }
        // The longest matching module qualifier is authoritative: a matched
        // module that lacks the symbol is a failure, not a cue to reinterpret
        // the prefix as a shorter module plus more segments.
        return std::nullopt;
    }

    // Bare name: local declarations, then the std.core prelude. Ordinary
    // imports stay namespace bindings (Oberon policy) — no unqualified lookup.
    std::vector<std::string> members(segments.begin() + 1, segments.end());
    if (auto local = lookup_local_symbol(segments[0])) {
        return ResolvedRef{.symbol = *local, .member_segments = std::move(members)};
    }
    if (const ImportedSymbols* prelude = find_imported_module("std.core")) {
        if (auto sym = lookup_imported_symbol(*prelude, segments[0])) {
            return ResolvedRef{.symbol = *sym, .member_segments = std::move(members)};
        }
    }
    return std::nullopt;
}

std::optional<ResolvedRef> SemanticAnalyzer::resolve_name_required(const std::vector<std::string>& segments,
                                                                   const SourceLocation& loc) {
    auto resolved = resolve_name(segments);
    if (resolved.has_value()) {
        return resolved;
    }

    std::string spelled = segments.empty() ? "" : segments[0];
    for (std::size_t i = 1; i < segments.size(); ++i) {
        spelled += "." + segments[i];
    }

    // When the head names a symbol some import provides, suggest qualified
    // spellings (alias and canonical) instead of a bare "unknown symbol".
    std::vector<std::string> suggestions;
    if (!segments.empty()) {
        const auto add_suggestions = [&](const std::unordered_map<std::string, std::vector<std::string>>& providers) {
            auto pit = providers.find(segments[0]);
            if (pit == providers.end()) {
                return;
            }
            for (const auto& qualifier : pit->second) {
                suggestions.push_back(std::format("'{}.{}'", qualifier, spelled));
                const auto* mod = find_imported_module(qualifier);
                if (mod != nullptr && mod->module_name != qualifier) {
                    suggestions.push_back("'" + mod->module_name + "." + spelled + "'");
                }
            }
        };
        add_suggestions(imports_.enum_providers);
        add_suggestions(imports_.trait_providers);
        add_suggestions(imports_.struct_providers);
        add_suggestions(imports_.func_providers);
        add_suggestions(imports_.event_providers);
        add_suggestions(imports_.phase_providers);
    }

    std::string message = "unknown symbol '" + spelled + "'";
    if (!suggestions.empty()) {
        message += "; ordinary imports must be qualified: use " + suggestions[0];
        if (suggestions.size() > 1) {
            message += " or " + suggestions[1];
        }
    }
    errors_.error(loc, message);
    return std::nullopt;
}

std::optional<SymbolId> SemanticAnalyzer::try_resolve_ref_of_kind(const std::string& ref,
                                                                  std::initializer_list<SymbolKind> kinds) const {
    auto resolved = resolve_name(dotted_segments(ref));
    if (!resolved.has_value()) {
        return std::nullopt;
    }
    if (resolved->symbol.kind == SymbolKind::State && resolved->member_segments.size() == 1 &&
        std::ranges::find(kinds, SymbolKind::Trait) != kinds.end()) {
        const auto* state = find_resolved_state(resolved->symbol);
        if (state == nullptr || !state->variant_index(resolved->member_segments[0]).has_value()) {
            return std::nullopt;
        }
        return state_variant_trait(resolved->symbol, resolved->member_segments[0]);
    }
    if (!resolved->member_segments.empty()) {
        return std::nullopt;
    }
    if (std::ranges::find(kinds, resolved->symbol.kind) == kinds.end()) {
        return std::nullopt;
    }
    return resolved->symbol;
}

std::optional<SymbolId> SemanticAnalyzer::resolve_callee_symbol(const ExprNode& callee) const {
    auto segments = callee_chain_segments(callee);
    if (!segments.has_value()) {
        return std::nullopt;
    }
    if (is_built_in_input_call(*segments)) {
        segments->front() = "std.input";
    }
    auto resolved = resolve_name(*segments);
    if (!resolved.has_value() || !resolved->member_segments.empty() || resolved->symbol.kind != SymbolKind::Func) {
        return std::nullopt;
    }
    return resolved->symbol;
}

const ResolvedEnum* SemanticAnalyzer::find_resolved_enum(const SymbolId& symbol) const {
    if (symbol.kind != SymbolKind::Enum) {
        return nullptr;
    }
    if (symbol.module.name == current_module_name_) {
        auto it = result_.enums.find(symbol.local_name);
        if (it != result_.enums.end()) {
            return &it->second;
        }
    }
    for (const auto& [_, syms] : imports_.modules) {
        if (syms.module_name != symbol.module.name) {
            continue;
        }
        auto it = syms.enums.find(symbol.local_name);
        if (it != syms.enums.end()) {
            return &it->second;
        }
    }
    return nullptr;
}

void SemanticAnalyzer::resolve_enum_member_expr(MemberExpr& member, const SourceLocation& loc) {
    auto segments = member_chain_segments(member);
    if (!segments.has_value() || segments->size() < 2) {
        return;  // non-identifier head or too short — runtime member access
    }

    auto resolved = resolve_name(*segments);
    if (!resolved.has_value() || resolved->symbol.kind != SymbolKind::Enum) {
        return;  // not an enum reference — leave to type checking / callers
    }
    if (resolved->member_segments.empty()) {
        return;  // the chain names the enum type itself, not a member
    }
    const auto canonical = make_canonical_id(resolved->symbol);
    if (resolved->member_segments.size() > 1) {
        errors_.error(loc, "enum member '" + resolved->member_segments[0] + "' of '" + canonical + "' has no members");
        return;
    }
    const ResolvedEnum* enum_decl = find_resolved_enum(resolved->symbol);
    if (enum_decl == nullptr) {
        return;  // enum record unavailable (should not happen after phase 2)
    }
    const std::string& wanted = resolved->member_segments[0];
    for (std::size_t i = 0; i < enum_decl->variants.size(); ++i) {
        if (enum_decl->variants[i] == wanted) {
            member.resolved_enum_member = ResolvedEnumMember{
                .enum_id = resolved->symbol, .member = wanted, .index = static_cast<std::int32_t>(i)};
            return;
        }
    }
    errors_.error(loc, "'" + wanted + "' is not a member of enum '" + canonical + "'");
}

void SemanticAnalyzer::validate_input_property(const InputPropNode& prop, InputKind input_kind) {
    const bool is_key_prop   = prop.key == "key" || prop.key == "negative" || prop.key == "positive";
    const bool is_mouse_prop = prop.key == "mouse";
    const bool is_gamepad    = prop.key == "gamepad";

    if (!is_key_prop && !is_mouse_prop && !is_gamepad) {
        if (prop.key == "invert") {
            const auto* lit = std::get_if<LiteralExpr>(&prop.value->expr);
            if (lit == nullptr || lit->kind != LiteralExpr::Kind::Bool) {
                errors_.error(prop.location, "input property 'invert' requires a bool value");
            }
        }
        return;
    }

    std::string expected = "Key";
    if (is_mouse_prop) {
        expected = "MouseButton";
    } else if (is_gamepad) {
        expected = input_kind == InputKind::Button ? "GamepadButton" : "GamepadAxis";
    }
    const std::string expected_canonical = "std.input." + expected;

    const auto* member = std::get_if<MemberExpr>(&prop.value->expr);
    if (member == nullptr) {
        errors_.error(prop.location,
                      "input property '" + prop.key + "' must reference a " + expected_canonical + " member");
        return;
    }

    if (member->resolved_enum_member.has_value()) {
        const auto& rem = *member->resolved_enum_member;
        if (rem.enum_id.module.name != "std.input" || rem.enum_id.local_name != expected) {
            errors_.error(prop.location,
                          "input property '" + prop.key + "' requires a " + expected_canonical + " member, got '" +
                              make_canonical_id(rem.enum_id) + "." + rem.member + "'");
        }
        return;
    }

    // No resolved member: produce a precise required-mode diagnostic,
    // avoiding a duplicate when resolve_enum_member_expr already reported
    // (known enum, unknown member).
    auto segments = member_chain_segments(*member);
    if (!segments.has_value() || segments->size() < 2) {
        errors_.error(prop.location,
                      "input property '" + prop.key + "' must reference a " + expected_canonical + " member");
        return;
    }
    auto resolved = resolve_name(*segments);
    if (resolved.has_value()) {
        if (resolved->symbol.kind == SymbolKind::Enum) {
            return;  // unknown-member error already reported by resolve_enum_member_expr
        }
        errors_.error(prop.location,
                      "input property '" + prop.key + "' requires a " + expected_canonical + " member, got '" +
                          make_canonical_id(resolved->symbol) + "'");
        return;
    }
    (void)resolve_name_required(*segments, prop.location);
}

void SemanticAnalyzer::validate_input_decl_props(const InputDeclNode& node) {
    for (const auto& prop : node.props) {
        validate_input_property(prop, node.input_kind);
    }
}

// ── Task 3.4: Canonical rule ID resolution for after: clauses ───────────────────

std::string SemanticAnalyzer::resolve_rule_after_ref(const std::string& ref,
                                                     const SourceLocation& loc,
                                                     const char* clause) {
    // Unified lookup: alias- and canonical-qualified, current-module-qualified,
    // bare local, and std.core prelude spellings all resolve identically.
    if (auto resolved = try_resolve_ref_of_kind(ref, {SymbolKind::Rule})) {
        return make_canonical_id(*resolved);
    }

    auto dot = ref.rfind('.');
    if (dot != std::string::npos) {
        auto qualifier  = ref.substr(0, dot);
        auto local_name = ref.substr(dot + 1);
        if (qualifier != current_module_name_ && find_imported_module(qualifier) == nullptr) {
            errors_.error(loc, "unknown module qualifier '" + qualifier + "' in '" + clause + ":' clause");
            return "";
        }
        errors_.error(loc,
                      "unknown rule '" + local_name + "' in module '" + qualifier + "' in '" + clause + ":' clause");
        return "";
    }

    // Bare name provided only by ordinary (non-prelude) imports: point at the
    // qualified spelling instead of a generic unknown-rule error.
    if (!imports_.empty()) {
        auto pit = imports_.rule_providers.find(ref);
        if (pit != imports_.rule_providers.end() && !pit->second.empty() &&
            !find_std_core_provider(imports_, pit->second).has_value()) {
            errors_.error(loc, imported_reference_diagnostic(imports_, "rule", ref, pit->second));
            return "";
        }
    }

    return "";  // not found; caller reports error as needed
}

// ── std.text.format recognition ────────────────────────────────────────────────

static std::optional<std::string> extract_dotted_path(const ExprNode& expr);

bool SemanticAnalyzer::is_std_text_format_callee(const ExprNode& callee) const {
    const auto* member = std::get_if<MemberExpr>(&callee.expr);
    if (member == nullptr || member->member != "format") {
        return false;
    }
    const auto qualifier = extract_dotted_path(*member->object);
    if (!qualifier.has_value()) {
        return false;
    }
    if (*qualifier == "std.text") {
        return true;
    }
    const auto imported = imports_.modules.find(*qualifier);
    if (imported != imports_.modules.end() && imported->second.module_name == "std.text") {
        return true;
    }
    if (result_.ast == nullptr) {
        return false;
    }
    return std::ranges::any_of(result_.ast->declarations, [&qualifier](const Declaration& declaration) {
        const auto* use = std::get_if<UseNode>(&declaration);
        return use != nullptr && use->module_name == "std.text" && use->alias == qualifier;
    });
}

// ── Query expression helpers ──────────────────────────────────────────────────

static std::optional<std::string> extract_dotted_path(const ExprNode& expr) {
    if (const auto* ident = std::get_if<IdentExpr>(&expr.expr)) {
        return ident->name;
    }
    if (const auto* member = std::get_if<MemberExpr>(&expr.expr)) {
        auto prefix = extract_dotted_path(*member->object);
        if (prefix) {
            return *prefix + "." + member->member;
        }
    }
    return std::nullopt;
}

static bool is_known_query_module(const std::string& name) {
    return name == "std.query" || name == "std.ui";
}

// Whether a known query module actually provides the named function; the
// codegen only lowers these pairings (everything else becomes broken C++).
static bool query_module_provides(const std::string& module_name, const std::string& func_name) {
    if (module_name == "std.query") {
        return func_name == "parent" || func_name == "children" || func_name == "hierarchy_preorder" ||
               func_name == "hierarchy_postorder";
    }
    if (module_name == "std.ui") {
        return func_name == "stacking_order";
    }
    return false;
}

std::optional<std::string> SemanticAnalyzer::get_query_func_name(const ExprNode& callee) const {
    if (auto resolved = get_query_module_and_func(callee)) {
        return resolved->second;
    }
    return std::nullopt;
}

std::optional<std::pair<std::string, std::string>> SemanticAnalyzer::get_query_module_and_func(
    const ExprNode& callee) const {
    if (result_.ast == nullptr) {
        return std::nullopt;
    }
    const auto* member = std::get_if<MemberExpr>(&callee.expr);
    if (member == nullptr) {
        return std::nullopt;
    }
    const auto& func_name = member->member;
    auto qualifier        = extract_dotted_path(*member->object);
    if (!qualifier.has_value()) {
        return std::nullopt;
    }
    if (is_known_query_module(*qualifier)) {
        return std::make_pair(*qualifier, func_name);
    }
    for (const auto& decl : result_.ast->declarations) {
        const auto* use_node = std::get_if<UseNode>(&decl);
        if (use_node == nullptr || !is_known_query_module(use_node->module_name)) {
            continue;
        }
        if (use_node->alias.has_value() && *use_node->alias == *qualifier) {
            return std::make_pair(use_node->module_name, func_name);
        }
    }
    return std::nullopt;
}

void SemanticAnalyzer::validate_query_named_args(
    const QueryCallExpr& qcall,
    const std::string& func_name,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& local_bindings,
    const ResolvedStruct* handler_event) const {
    if (func_name != "parent" && func_name != "children" && func_name != "stacking_order") {
        return;
    }
    const auto of = std::ranges::find_if(qcall.named_args, [](const auto& argument) { return argument.name == "of"; });
    if (of == qcall.named_args.end()) {
        errors_.error(qcall.location, "`" + func_name + "` requires an `of` named argument");
        return;
    }
    const auto type = infer_expr_type(*of->value, filter_bindings, local_bindings, handler_event);
    if (type.kind != TypeKind::EntityId && type.kind != TypeKind::Unknown) {
        errors_.error(of->location, "`" + func_name + "` `of` argument must be of type `entity_id`");
    }
}

// ── std.text.format validation ────────────────────────────────────────────────

void SemanticAnalyzer::validate_one_text_format_call(
    const CallExpr& call,
    const SourceLocation& loc,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& local_bindings,
    const ResolvedStruct* handler_event) {
    if (call.args.empty()) {
        errors_.error(loc, "std.text.format requires a format string as the first argument");
        return;
    }

    // First arg must be a string literal
    const auto* fmt_lit = std::get_if<LiteralExpr>(&call.args[0]->expr);
    if (fmt_lit == nullptr || fmt_lit->kind != LiteralExpr::Kind::String) {
        errors_.error(loc, "the first argument to std.text.format must be a string literal");
        return;
    }

    // Parse and validate the format string
    FormatStringAnalysis analysis;
    std::string parse_error;
    if (!analyze_format_string(fmt_lit->value, analysis, parse_error)) {
        errors_.error(loc, parse_error);
        return;
    }

    const auto value_arg_count = static_cast<int>(call.args.size()) - 1;

    if (analysis.has_automatic) {
        if (value_arg_count != analysis.automatic_count) {
            errors_.error(loc,
                          "format string has " + std::to_string(analysis.automatic_count) + " placeholder(s) but " +
                              std::to_string(value_arg_count) + " argument(s) were provided");
            return;
        }
    } else if (analysis.has_manual) {
        if (analysis.manual_max_index >= value_arg_count) {
            errors_.error(loc,
                          "format string placeholder index " + std::to_string(analysis.manual_max_index) +
                              " is out of range; only " + std::to_string(value_arg_count) +
                              " format argument(s) were provided");
            return;
        }
    } else {
        // No placeholders: no value args allowed
        if (value_arg_count > 0) {
            errors_.error(loc,
                          "format string has no placeholders but " + std::to_string(value_arg_count) +
                              " argument(s) were provided");
            return;
        }
    }

    // Validate value arg types
    for (size_t i = 1; i < call.args.size(); ++i) {
        auto arg_type = infer_expr_type(*call.args[i], filter_bindings, local_bindings, handler_event);
        if (arg_type.kind != TypeKind::Unknown && !is_format_supported_type(arg_type.kind)) {
            errors_.error(call.args[i]->location,
                          "type '" + arg_type.name + "' is not supported by std.text.format in v1");
        }
    }
}

void SemanticAnalyzer::validate_text_format_in_expr(
    const ExprNode& expr,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& local_bindings,
    const ResolvedStruct* handler_event) {
    if (const auto* call = std::get_if<CallExpr>(&expr.expr)) {
        if (is_std_text_format_callee(*call->callee)) {
            validate_one_text_format_call(*call, expr.location, filter_bindings, local_bindings, handler_event);
        } else {
            validate_text_format_in_expr(*call->callee, filter_bindings, local_bindings, handler_event);
            for (const auto& arg : call->args) {
                validate_text_format_in_expr(*arg, filter_bindings, local_bindings, handler_event);
            }
        }
    } else if (const auto* binary = std::get_if<BinaryExpr>(&expr.expr)) {
        validate_text_format_in_expr(*binary->left, filter_bindings, local_bindings, handler_event);
        validate_text_format_in_expr(*binary->right, filter_bindings, local_bindings, handler_event);
    } else if (const auto* unary = std::get_if<UnaryExpr>(&expr.expr)) {
        validate_text_format_in_expr(*unary->operand, filter_bindings, local_bindings, handler_event);
    } else if (const auto* member = std::get_if<MemberExpr>(&expr.expr)) {
        validate_text_format_in_expr(*member->object, filter_bindings, local_bindings, handler_event);
    } else if (const auto* if_expr = std::get_if<IfExpr>(&expr.expr)) {
        validate_text_format_in_expr(*if_expr->condition, filter_bindings, local_bindings, handler_event);
        validate_text_format_in_expr(*if_expr->then_expr, filter_bindings, local_bindings, handler_event);
        validate_text_format_in_expr(*if_expr->else_expr, filter_bindings, local_bindings, handler_event);
    } else if (const auto* match_expr = std::get_if<MatchExpr>(&expr.expr)) {
        validate_text_format_in_expr(*match_expr->subject, filter_bindings, local_bindings, handler_event);
        for (const auto& arm : match_expr->arms) {
            validate_text_format_in_expr(*arm.body, filter_bindings, local_bindings, handler_event);
        }
    } else if (const auto* list = std::get_if<ListExpr>(&expr.expr)) {
        for (const auto& elem : list->elements) {
            validate_text_format_in_expr(*elem, filter_bindings, local_bindings, handler_event);
        }
    } else if (const auto* qcall = std::get_if<QueryCallExpr>(&expr.expr)) {
        for (const auto& arg : qcall->named_args) {
            validate_text_format_in_expr(*arg.value, filter_bindings, local_bindings, handler_event);
        }
    }
}

template <typename S>
void SemanticAnalyzer::validate_statement_text_format(
    const S& s,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    std::unordered_map<std::string, TypeInfo>& locals,
    const ResolvedStruct* handler_event) {
    if constexpr (std::is_same_v<S, LetStmt>) {
        validate_text_format_in_expr(*s.value, filter_bindings, locals, handler_event);
        locals[s.name] = infer_expr_type(*s.value, filter_bindings, locals, handler_event);
    } else if constexpr (std::is_same_v<S, VarAssign>) {
        validate_text_format_in_expr(*s.value, filter_bindings, locals, handler_event);
    } else if constexpr (std::is_same_v<S, ExprStmt>) {
        validate_text_format_in_expr(*s.expr, filter_bindings, locals, handler_event);
    } else if constexpr (std::is_same_v<S, ReturnStmt>) {
        if (s.value) {
            validate_text_format_in_expr(**s.value, filter_bindings, locals, handler_event);
        }
    } else if constexpr (std::is_same_v<S, EmitStmt>) {
        if (s.target) {
            validate_text_format_in_expr(**s.target, filter_bindings, locals, handler_event);
        }
        for (const auto& field : s.payload) {
            validate_text_format_in_expr(*field.value, filter_bindings, locals, handler_event);
        }
    } else if constexpr (std::is_same_v<S, IfStmt>) {
        validate_text_format_in_expr(*s.condition, filter_bindings, locals, handler_event);
        validate_text_format_in_stmts(s.then_body, filter_bindings, locals, handler_event);
        for (const auto& branch : s.else_if_branches) {
            validate_text_format_in_expr(*branch.condition, filter_bindings, locals, handler_event);
            validate_text_format_in_stmts(branch.body, filter_bindings, locals, handler_event);
        }
        validate_text_format_in_stmts(s.else_body, filter_bindings, locals, handler_event);
    } else if constexpr (std::is_same_v<S, ForeachStmt>) {
        validate_text_format_in_expr(*s.iterable, filter_bindings, locals, handler_event);
        validate_text_format_in_stmts(s.body, filter_bindings, locals, handler_event);
    } else if constexpr (std::is_same_v<S, MatchStmt>) {
        validate_text_format_in_expr(*s.subject, filter_bindings, locals, handler_event);
        for (const auto& arm : s.arms) {
            validate_text_format_in_stmts(arm.body, filter_bindings, locals, handler_event);
        }
    }
}

void SemanticAnalyzer::validate_text_format_in_stmts(
    const std::vector<std::unique_ptr<StmtNode>>& stmts,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& local_bindings,
    const ResolvedStruct* handler_event) {
    auto locals = local_bindings;
    for (const auto& stmt : stmts) {
        std::visit(
            [&](const auto& s) { this->validate_statement_text_format(s, filter_bindings, locals, handler_event); },
            stmt->stmt);
    }
}

void SemanticAnalyzer::validate_text_format_calls(  // NOLINT(readability-function-cognitive-complexity) -- 32 after
                                                    // build_filter_bindings extraction; not further in scope here
    ProgramNode& program) {
    for (auto& decl : program.declarations) {
        std::visit(
            [this](auto& node) {
                using T = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<T, FuncNode>) {
                    validate_text_format_in_stmts(node.body, {}, {}, nullptr);
                } else if constexpr (std::is_same_v<T, RuleNode>) {
                    for (auto& handler : node.handlers) {
                        auto filter_bindings = build_filter_bindings(node.filter);

                        std::optional<ResolvedStruct> phase_activation;
                        // See the identical fix/comment where this pattern first
                        // appears (rule handler validation, above): handler.event_name
                        // is the raw, possibly-dotted source spelling and won't match
                        // event_structs_' simple-name keys for a cross-module trigger.
                        const ResolvedStruct* handler_event =
                            (handler.resolved_trigger.has_value() &&
                             handler.resolved_trigger->kind == HandlerTriggerKind::Event)
                                ? find_resolved_event(handler.resolved_trigger->symbol.local_name)
                                : nullptr;
                        if (handler.resolved_trigger.has_value() &&
                            handler.resolved_trigger->kind == HandlerTriggerKind::Phase) {
                            const auto& phase_symbol = handler.resolved_trigger->symbol;
                            if (const auto* fields = find_phase_fields(phase_symbol); fields != nullptr) {
                                phase_activation.emplace();
                                phase_activation->name   = phase_symbol.local_name;
                                phase_activation->fields = *fields;
                                assign_canonical_identity(*phase_activation, phase_symbol);
                                handler_event = &*phase_activation;
                            }
                        }
                        std::unordered_map<std::string, TypeInfo> local_bindings;
                        if (handler_event != nullptr) {
                            const auto symbol = resolved_decl_symbol(
                                *handler_event, SymbolKind::Event, current_module_name_, handler_event->name);
                            local_bindings[handler.event_name] =
                                make_resolved_user_type(TypeKind::Struct, symbol, handler_event->name);
                            if (handler.alias.has_value()) {
                                local_bindings[*handler.alias] =
                                    make_resolved_user_type(TypeKind::Struct, symbol, handler_event->name);
                            }
                        }
                        bind_lifecycle_trigger_alias(handler, filter_bindings, local_bindings);

                        validate_text_format_in_stmts(handler.body, filter_bindings, local_bindings, handler_event);
                    }
                }
            },
            decl);
    }
}

static std::optional<TypeInfo> asset_handle_type(TypeKind kind) {
    switch (kind) {
        case TypeKind::MeshId:
            return make_mesh_id_type();
        case TypeKind::ModelId:
            return make_model_id_type();
        case TypeKind::TextureId:
            return make_texture_id_type();
        case TypeKind::SoundId:
            return make_sound_id_type();
        case TypeKind::MusicId:
            return make_music_id_type();
        case TypeKind::FontId:
            return make_font_id_type();
        case TypeKind::MaterialId:
            return make_material_id_type();
        default:
            return std::nullopt;
    }
}

// The trait or event an argument passes by reference, or nullopt after reporting why it can't.
std::optional<SymbolId> SemanticAnalyzer::reference_argument(
    const ExprNode& arg,
    const ResolvedParam& param,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& local_bindings) const {
    const bool wants_trait = param.type.kind == TypeKind::TraitRef;
    if (const auto* access = std::get_if<TraitAccessExpr>(&arg.expr);
        wants_trait && access != nullptr && (access->pair_binding_index || access->resolved_entity_id)) {
        return access->resolved_trait_id;
    }
    const auto* ident = std::get_if<IdentExpr>(&arg.expr);
    const auto local  = ident == nullptr ? local_bindings.end() : local_bindings.find(ident->name);
    auto symbol = local == local_bindings.end() ? std::nullopt : local->second.symbol_id;
    if (symbol.has_value()) {
        const auto& type  = local->second;
        const bool viewed = type.kind == TypeKind::Struct &&
                            (symbol->kind == SymbolKind::Trait || symbol->kind == SymbolKind::Event);
        if (is_reference_type(type) || viewed) {
            return symbol;
        }
    }
    const auto bound = ident == nullptr || local != local_bindings.end() ? filter_bindings.end()
                                                                         : filter_bindings.find(ident->name);
    if (wants_trait && bound != filter_bindings.end() && bound->second != nullptr &&
        !bound->second->is_state_slot() && bound->first != bound->second->name) {
        return bound->second->symbol_id;
    }
    errors_.error(arg.location,
                  wants_trait ? "argument for trait parameter '" + param.name +
                                    "' must be a trait the rule binds: an alias, `binding[T]` or `Entity[T]`"
                              : "argument for event parameter '" + param.name +
                                    "' must be the alias of the handler's event");
    return std::nullopt;
}

// The trait or event an argument passes by reference where a value is expected.
static std::optional<TypeInfo> passed_reference(const ExprNode& arg,
                                                const std::unordered_map<std::string, TypeInfo>& local_bindings) {
    if (const auto* access = std::get_if<TraitAccessExpr>(&arg.expr); access != nullptr) {
        return access->resolved_trait_id.transform(make_trait_ref_type);
    }
    const auto* ident = std::get_if<IdentExpr>(&arg.expr);
    const auto local  = ident == nullptr ? local_bindings.end() : local_bindings.find(ident->name);
    if (local == local_bindings.end() || !is_reference_type(local->second)) {
        return std::nullopt;
    }
    return local->second;
}

void SemanticAnalyzer::check_reference_arguments(
    const CallExpr& call,
    const ResolvedFunc& function,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& local_bindings) const {
    for (std::size_t index = 0; index < std::min(call.args.size(), function.params.size()); ++index) {
        const auto& param = function.params[index];
        const auto& arg   = *call.args[index];
        if (!is_reference_type(param.type)) {
            if (const auto passed = passed_reference(arg, local_bindings); passed.has_value()) {
                errors_.error(arg.location,
                              "parameter '" + param.name + "' of '" + function.name + "' takes '" +
                                  type_display_name(param.type) + "', not " + reference_kind_name(*passed) + " '" +
                                  passed->name + "'");
            }
            continue;
        }
        // An extern takes a trait only to bind it in a shader, so a link may name the carrier too.
        const auto* link   = function.is_extern ? std::get_if<TraitAccessExpr>(&arg.expr) : nullptr;
        const auto symbol  = link != nullptr && link->link_target.has_value()
                                 ? link->link_target
                                 : reference_argument(arg, param, filter_bindings, local_bindings);
        if (!symbol.has_value() || symbol == param.type.symbol_id) {
            continue;
        }
        errors_.error(arg.location,
                      "parameter '" + param.name + "' of '" + function.name + "' takes " +
                          reference_kind_name(param.type) + " '" + param.type.name + "', got '" + symbol->local_name +
                          "'");
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
TypeInfo SemanticAnalyzer::infer_ident_expr_type(
    const IdentExpr& ident,
    const SourceLocation& location,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& local_bindings,
    const PairScope* pair_scope) const {
    if (ident.resolved_entity_id.has_value()) {
        return make_entity_id_type();
    }
    if (ident.template_slot.has_value()) {
        return ident.template_type;
    }
    if (auto local_it = local_bindings.find(ident.name); local_it != local_bindings.end()) {
        if (is_reference_type(local_it->second)) {
            errors_.error(location,
                          reference_kind_name(local_it->second) + " parameter '" + ident.name +
                              "' can only be read field by field or passed to a func parameter of the same type");
            return make_unknown_type();
        }
        return local_it->second;
    }
    if (const auto bound = pair_scope != nullptr ? pair_scope->find(ident.name) : PairScope::const_iterator{};
        pair_scope != nullptr && bound != pair_scope->end()) {
        if (bound->second.relation.has_value()) {
            report_row_binding_value(ident.name, location);
            return make_unknown_type();
        }
        return make_entity_id_type();
    }
    if (const auto bound = filter_bindings.find(ident.name);
        bound != filter_bindings.end() && bound->second != nullptr && bound->second->is_state_slot()) {
        errors_.error(location, kStateSlotUseMessage);
        return make_unknown_type();
    }
    const ResolvedField* matching_filter_field = nullptr;
    std::unordered_set<const ResolvedTrait*> visited_traits;
    for (const auto& [_, trait] : filter_bindings) {
        if (trait == nullptr || trait->is_state_slot() || visited_traits.contains(trait)) {
            continue;
        }
        visited_traits.insert(trait);
        for (const auto& field : trait->fields) {
            if (field.name != ident.name) {
                continue;
            }
            if (matching_filter_field != nullptr) {
                return make_unknown_type();
            }
            matching_filter_field = &field;
        }
    }
    if (matching_filter_field != nullptr) {
        return matching_filter_field->type;
    }
    if (ident.resolved_const_id.has_value()) {
        return find_const_type(*ident.resolved_const_id);
    }
    if (auto asset_it = asset_decl_types_.find(ident.name); asset_it != asset_decl_types_.end()) {
        if (auto type = asset_handle_type(asset_it->second); type.has_value()) {
            return *type;
        }
    }
    if (auto input_it = result_.inputs.find(ident.name); input_it != result_.inputs.end()) {
        return input_it->second.type == TypeKind::InputAxis ? make_input_axis_type() : make_input_button_type();
    }
    if (entity_names_.contains(ident.name)) {
        errors_.error(location,
                      "entity '" + ident.name + "' is an entity_id value only inside rules and archetype bodies");
        return make_unknown_type();
    }
    if (ident.name == "break" || ident.name == "continue") {
        errors_.error(location, "`break`/`continue` are not supported");
    }
    for (const auto& [qualifier, module] : imports_.modules) {
        if (module.consts.contains(ident.name) && !const_initializers_.contains(ident.name)) {
            errors_.error(location, "unknown identifier '" + ident.name +
                                        "'; an imported constant must be qualified: use '" + qualifier + "." +
                                        ident.name + "'");
            break;
        }
    }
    return make_unknown_type();
}

// 137 after extraction from infer_expr_type (task 6.12); resolves a member
// chain across pair-binding, filter-trait, handler-event, and local-struct/
// event/trait/phase owners plus qualified-alias lookup — an inherently large
// exhaustive dispatch, not further decomposable without threading more state.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
TypeInfo SemanticAnalyzer::descend_vector_color_members(TypeInfo start,
                                                        const std::vector<std::string>& segments,
                                                        std::size_t from_index) {
    TypeInfo current = std::move(start);
    for (std::size_t i = from_index; i < segments.size(); ++i) {
        const auto& seg = segments[i];
        if (current.kind == TypeKind::Vec2 || current.kind == TypeKind::Vec3) {
            if (seg == "x" || seg == "y" || (current.kind == TypeKind::Vec3 && seg == "z")) {
                current = make_float_type();
                continue;
            }
            return make_unknown_type();
        }
        if (current.kind == TypeKind::Color) {
            if (seg == "r" || seg == "g" || seg == "b" || seg == "a") {
                current = make_float_type();
                continue;
            }
            return make_unknown_type();
        }
        return make_unknown_type();
    }
    return current;
}

std::optional<TypeInfo> SemanticAnalyzer::infer_symbol_member_type(const SymbolId& symbol,
                                                                   const TypeInfo& local_type,
                                                                   const MemberExpr& member,
                                                                   const SourceLocation& location,
                                                                   const ResolvedStruct* handler_event) const {
    switch (symbol.kind) {
        case SymbolKind::Struct: {
            if (symbol.module.name == current_module_name_) {
                if (auto struct_it = result_.structs.find(symbol.local_name); struct_it != result_.structs.end()) {
                    return find_field_type_in(struct_it->second.fields, member.member);
                }
            }
            if (const auto* structure = find_imported_struct(symbol.module.name, symbol.local_name)) {
                return find_field_type_in(structure->fields, member.member);
            }
            break;
        }
        case SymbolKind::Event: {
            if (auto event_it = event_structs_.find(symbol.local_name); event_it != event_structs_.end()) {
                return find_field_type_in(event_it->second.fields, member.member);
            }
            break;
        }
        case SymbolKind::Trait: {
            if (const auto* trait = find_resolved_trait(make_canonical_id(symbol)); trait != nullptr) {
                return find_field_type_in(trait->fields, member.member);
            }
            break;
        }
        case SymbolKind::Phase: {
            const auto* fields = find_phase_fields(symbol);
            const auto* field  = fields == nullptr ? nullptr : find_field_in(*fields, member.member);
            if (field != nullptr && field->is_completion_only) {
                errors_.error(location,
                              "phase completion field '" + make_canonical_id(symbol) + "." + member.member +
                                  "' is available only to downstream phases");
            }
            if (field != nullptr) {
                return field->type;
            }
            // A stage handler's alias names its built-in fields, which exist only as `handler_event`.
            if (handler_event != nullptr && local_type.name == handler_event->name) {
                return find_field_type_in(handler_event->fields, member.member);
            }
            return make_unknown_type();
        }
        default:
            break;
    }
    return std::nullopt;
}

TypeInfo SemanticAnalyzer::infer_named_struct_member_type(const std::string& type_name,
                                                          const MemberExpr& member) const {
    const auto dot = type_name.rfind('.');
    if (dot != std::string::npos) {
        // Qualified alias name ("alias.StructName") or canonical name from resolved TypeInfo.
        const auto qualifier  = type_name.substr(0, dot);
        const auto local_name = type_name.substr(dot + 1);
        if (qualifier == current_module_name_) {
            if (auto struct_it = result_.structs.find(local_name); struct_it != result_.structs.end()) {
                return find_field_type_in(struct_it->second.fields, member.member);
            }
        }
        if (auto mod_it = imports_.modules.find(qualifier); mod_it != imports_.modules.end()) {
            if (auto s_it = mod_it->second.structs.find(local_name); s_it != mod_it->second.structs.end()) {
                return find_field_type_in(s_it->second.fields, member.member);
            }
        }
        if (const auto* structure = find_imported_struct(qualifier, local_name)) {
            return find_field_type_in(structure->fields, member.member);
        }
    }
    if (auto struct_it = result_.structs.find(type_name); struct_it != result_.structs.end()) {
        return find_field_type_in(struct_it->second.fields, member.member);
    }
    if (auto event_it = event_structs_.find(type_name); event_it != event_structs_.end()) {
        return find_field_type_in(event_it->second.fields, member.member);
    }
    return make_unknown_type();
}

// Any binding-rooted dotted chain left after the pre-pass names no selected trait.
std::optional<TypeInfo> SemanticAnalyzer::infer_pair_member_type(const std::vector<std::string>& chain,
                                                                 const SourceLocation& location,
                                                                 const PairScope& pair_scope) const {
    const auto& root_name = chain.front();
    const auto binding    = pair_scope.find(root_name);
    if (binding == pair_scope.end()) {
        return std::nullopt;
    }
    if (binding->second.relation.has_value()) {
        return infer_row_member_type(chain, location, *binding->second.relation);
    }
    errors_.error(location,
                  "'" + chain[1] + "' is unavailable on pair binding '" + root_name + "'; trait access is written '" +
                      root_name + "[Trait].field'");
    return make_unknown_type();
}

TypeInfo SemanticAnalyzer::infer_trait_access_type(
    const TraitAccessExpr& access,
    const std::vector<std::string>& fields,
    const SourceLocation& location,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& local_bindings,
    const ResolvedStruct* handler_event,
    const PairScope* pair_scope) const {
    check_cell_access(access, fields, location, filter_bindings, local_bindings, handler_event, pair_scope);
    if (access.resolved_entity_id.has_value() || access.pair_binding_index.has_value() || access.short_form ||
        access.carrier_self) {
        return access.resolved_trait_id.has_value() ? trait_field_type(*access.resolved_trait_id, fields)
                                                    : make_unknown_type();
    }
    if (const auto end = row_end_trait(*access.object, pair_scope); end.has_value()) {
        return infer_row_end_read_type(access, *end, fields, location);
    }
    const auto object = infer_expr_type(*access.object, filter_bindings, local_bindings, handler_event, pair_scope);
    if (is_link_type(object)) {
        return infer_link_read_type(access, object, fields, location, filter_bindings, local_bindings, pair_scope);
    }
    if (object.kind == TypeKind::EntityId) {
        report_entity_id_trait_read(*access.object, access.trait_name, nullptr, location);
    } else if (object.kind != TypeKind::Unknown) {
        errors_.error(location, non_entity_trait_message(*access.object, object));
    }
    return make_unknown_type();
}

// `x.f[T]` through an `each:` alias `x`: the holder trait whose link field `f` the object reads.
// Only the row's own holder can be hidden from the pass while its link is lost.
std::optional<SymbolId> SemanticAnalyzer::link_holder_of(
    const ExprNode& object,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const PairScope* pair_scope) {
    const auto* member = std::get_if<MemberExpr>(&object.expr);
    const auto* ident  = member == nullptr ? nullptr : std::get_if<IdentExpr>(&member->object->expr);
    if (ident == nullptr || pair_scope != nullptr) {
        return std::nullopt;
    }
    const auto found = filter_bindings.find(ident->name);
    return found == filter_bindings.end() || found->second == nullptr ? std::nullopt : found->second->symbol_id;
}

TypeInfo SemanticAnalyzer::infer_link_read_type(
    const TraitAccessExpr& access,
    const TypeInfo& link,
    const std::vector<std::string>& fields,
    const SourceLocation& location,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& local_bindings,
    const PairScope* pair_scope) const {
    const auto spelling = entity_id_object_spelling(*access.object);
    const auto& target  = *link.symbol_id;
    const auto in_func  = std::ranges::any_of(local_bindings | std::views::values,
                                             [](const TypeInfo& type) { return type.kind == TypeKind::TraitRef; });
    if (in_func) {
        errors_.error(location,
                      "can't read through link '" + spelling +
                          "' in a `func`; read it in the rule and pass the value or the target's trait");
        return make_unknown_type();
    }
    const auto trait = try_resolve_trait_ref_to_symbol(access.trait_name);
    if (trait.has_value() && *trait != target) {
        errors_.error(location,
                      "can't read '" + access.trait_name + "' through link '" + spelling + "', which links to '" +
                          target.local_name + "'; join the target in `pairs:` with '" + access.trait_name +
                          "' required");
        return make_unknown_type();
    }
    const auto holder = link_holder_of(*access.object, filter_bindings, pair_scope);
    const auto* field = std::get_if<MemberExpr>(&access.object->expr);
    if (!trait.has_value() || !holder.has_value() || field == nullptr) {
        errors_.error(location,
                      "a read through link '" + spelling +
                          "' needs the link field of the rule's own row, read through its `each:` alias, such as "
                          "'order.target[Unit].health'; in a `pairs:` rule join the target as a binding");
        return make_unknown_type();
    }
    access.link_target = target;
    access.link_holder = holder;
    access.link_field  = field->member;
    return trait_field_type(target, fields);
}

std::optional<SymbolId> SemanticAnalyzer::row_end_trait(const ExprNode& object, const PairScope* pair_scope) const {
    const auto* member  = std::get_if<MemberExpr>(&object.expr);
    const auto* ident   = member == nullptr ? nullptr : std::get_if<IdentExpr>(&member->object->expr);
    const auto* binding = ident == nullptr ? nullptr : find_pair_binding(pair_scope, ident->name);
    const auto from     = binding == nullptr ? std::nullopt : row_endpoint(object, ident->name);
    if (!from.has_value() || !binding->relation.has_value()) {
        return std::nullopt;
    }
    const auto* relation = find_resolved_relation(*binding->relation);
    if (relation == nullptr) {
        return std::nullopt;
    }
    return *from ? relation->from.trait : relation->to.trait;
}

TypeInfo SemanticAnalyzer::infer_row_end_read_type(const TraitAccessExpr& access,
                                                   const SymbolId& end,
                                                   const std::vector<std::string>& fields,
                                                   const SourceLocation& location) const {
    const auto spelling = entity_id_object_spelling(*access.object);
    const auto trait    = try_resolve_trait_ref_to_symbol(access.trait_name);
    if (!trait.has_value() || *trait != end) {
        errors_.error(location,
                      "can't read '" + access.trait_name + "' through relation end '" + spelling + "', which carries '" +
                          end.local_name + "'; join the entity in `pairs:`, or declare the end with the trait "
                                           "that holds the value");
        return make_unknown_type();
    }
    access.link_target = end;
    access.link_field  = spelling;
    return trait_field_type(end, fields);
}

std::optional<TypeInfo> SemanticAnalyzer::infer_filter_member_type(
    const std::vector<std::string>& chain,
    const SourceLocation& location,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings) const {
    if (auto trait_it = filter_bindings.find(chain.front());
        trait_it != filter_bindings.end() && trait_it->second != nullptr) {
        if (trait_it->second->is_state_slot()) {
            errors_.error(location, kStateSlotUseMessage);
            return make_unknown_type();
        }
        if (auto cell = cell_alias_member_type(*trait_it->second, chain[1]); cell.has_value()) {
            return cell;
        }
        const auto first = find_field_type_in(trait_it->second->fields, chain[1]);
        return descend_vector_color_members(first, chain, 2);
    }
    return std::nullopt;
}

TypeInfo SemanticAnalyzer::infer_handler_field_type(const MemberExpr& member,
                                                    const SourceLocation& location,
                                                    const ResolvedStruct& event) const {
    const auto* field = find_field_in(event.fields, member.member);
    if (field != nullptr && field->is_completion_only && event.symbol_id.has_value() &&
        event.symbol_id->kind == SymbolKind::Phase) {
        errors_.error(location,
                      "phase completion field '" + make_canonical_id(*event.symbol_id) + "." + member.member +
                          "' is available only to downstream phases");
    }
    return field == nullptr ? make_unknown_type() : field->type;
}

static bool has_fields(const TypeInfo& type) {
    return type.kind == TypeKind::Struct || is_reference_type(type);
}

TypeInfo SemanticAnalyzer::infer_member_expr_type(
    const MemberExpr& member,
    const SourceLocation& location,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& local_bindings,
    const ResolvedStruct* handler_event,
    const PairScope* pair_scope,
    const std::string* next_segment) const {
    // Resolved enum member access (`inp.Key.A`) types as its enum (D3/2.2).
    if (member.resolved_enum_member.has_value()) {
        return make_resolved_user_type(TypeKind::Enum, member.resolved_enum_member->enum_id);
    }
    if (member.resolved_entity_id.has_value()) {
        return make_entity_id_type();
    }
    if (member.resolved_const_id.has_value()) {
        return find_const_type(*member.resolved_const_id);
    }
    if (member.resolved_phase_dt.has_value()) {
        return phase_step_type(member.member);
    }
    if (member.resolved_asset_type.has_value()) {
        return asset_handle_type(*member.resolved_asset_type).value_or(make_unknown_type());
    }
    if (member.resolved_input_type.has_value()) {
        return *member.resolved_input_type == TypeKind::InputAxis ? make_input_axis_type() : make_input_button_type();
    }
    if (const auto path = trait_field_path(member); path.has_value()) {
        return infer_trait_access_type(
            *path->first, path->second, location, filter_bindings, local_bindings, handler_event, pair_scope);
    }
    const auto chain = member_chain_segments(member);
    if (chain.has_value() && pair_scope != nullptr) {
        if (auto type = infer_pair_member_type(*chain, location, *pair_scope)) {
            return *type;
        }
    }
    if (chain.has_value() && chain->size() >= 2) {
        if (auto type = infer_filter_member_type(*chain, location, filter_bindings)) {
            return *type;
        }
    }
    const auto* owner = std::get_if<IdentExpr>(&member.object->expr);
    if (owner == nullptr || owner->resolved_const_id.has_value()) {
        return infer_value_member_type(member, filter_bindings, local_bindings, handler_event, pair_scope, next_segment);
    }
    if (auto local_it = local_bindings.find(owner->name);
        local_it != local_bindings.end() && local_it->second.kind == TypeKind::EntityId) {
        report_entity_id_trait_read(*member.object, member.member, next_segment, location);
        return make_unknown_type();
    }
    if (handler_event != nullptr && owner->name == handler_event->name) {
        return infer_handler_field_type(member, location, *handler_event);
    }
    const auto local = local_bindings.find(owner->name);
    if (local == local_bindings.end()) {
        return make_unknown_type();
    }
    if (!has_fields(local->second)) {
        return descend_vector_color_members(local->second, {member.member}, 0);
    }
    const auto& local_type = local->second;
    if (local_type.symbol_id.has_value()) {
        if (auto type = infer_symbol_member_type(*local_type.symbol_id, local_type, member, location, handler_event)) {
            return *type;
        }
    }
    return infer_named_struct_member_type(local_type.name, member);
}

std::optional<TypeInfo> SemanticAnalyzer::infer_vector_constructor_call_type(
    const CallExpr& call,
    const SourceLocation& location,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& local_bindings,
    const ResolvedStruct* handler_event,
    const PairScope* pair_scope) const {
    const auto* ident = std::get_if<IdentExpr>(&call.callee->expr);
    if (ident == nullptr || (ident->name != "vec2" && ident->name != "vec3" && ident->name != "color")) {
        return std::nullopt;
    }

    auto check_numeric_args = [&] {
        for (const auto& arg : call.args) {
            auto arg_type = infer_expr_type(*arg, filter_bindings, local_bindings, handler_event, pair_scope);
            if (arg_type.kind != TypeKind::Float && arg_type.kind != TypeKind::Int &&
                arg_type.kind != TypeKind::Unknown) {
                errors_.error(location,
                              "'" + ident->name + "' argument must be of type 'float', got '" + arg_type.name + "'");
            }
        }
    };

    // color(r, g, b, a): exactly 4 channel arguments, no scalar-splat form
    // (dsl-vector-expressions "Color constructor") - unlike vec2/vec3, a
    // single-argument color(s) would be ambiguous between "splat" and "some
    // other 1-arg color constructor", so it's simply not offered.
    if (ident->name == "color") {
        if (call.args.size() != 4) {
            errors_.error(location, "'color' expects 4 arguments, got " + std::to_string(call.args.size()));
            return make_color_type();
        }
        check_numeric_args();
        return make_color_type();
    }

    const bool is_vec2                = ident->name == "vec2";
    const std::size_t component_count = is_vec2 ? 2 : 3;
    TypeInfo result_type              = is_vec2 ? make_vec2_type() : make_vec3_type();

    if (call.args.size() != 1 && call.args.size() != component_count) {
        errors_.error(location, "'" + ident->name + "' expects 1 (splat) or " + std::to_string(component_count) +
                                     " arguments, got " + std::to_string(call.args.size()));
        return result_type;
    }

    check_numeric_args();
    return result_type;
}

bool SemanticAnalyzer::validate_range_iterable(
    const ExprNode& iterable,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& local_bindings,
    const ResolvedStruct* handler_event,
    const PairScope* pair_scope) const {
    const auto* call = std::get_if<CallExpr>(&iterable.expr);
    if (call == nullptr) {
        return false;
    }
    const auto* ident = std::get_if<IdentExpr>(&call->callee->expr);
    if (ident == nullptr || ident->name != "range") {
        return false;
    }

    if (call->args.size() != 2 && call->args.size() != 3) {
        errors_.error(iterable.location,
                      "'range' expects 2 or 3 arguments, got " + std::to_string(call->args.size()));
        return true;
    }

    for (const auto& arg : call->args) {
        auto arg_type = infer_expr_type(*arg, filter_bindings, local_bindings, handler_event, pair_scope);
        if (arg_type.kind != TypeKind::Int && arg_type.kind != TypeKind::Unknown) {
            errors_.error(iterable.location,
                          "'range' argument must be of type 'int', got '" + arg_type.name + "'");
        }
    }
    return true;
}

// A template or spawn value has no handler scope here, so only a value that folds to a constant is checked.
void SemanticAnalyzer::report_constant_duration_mismatch(const TypeInfo& expected,
                                                         const ExprNode& value,
                                                         const SourceLocation& location) const {
    std::unordered_set<std::string> evaluating;
    const auto folded = evaluate_numeric_constant(value, const_initializers_, evaluating);
    if (!folded.has_value()) {
        return;
    }
    auto actual = make_float_type();
    if (folded->kind == TypeKind::Duration) {
        actual = make_duration_type();
    } else if (folded->kind == TypeKind::Int) {
        actual = make_int_type();
    }
    (void)report_duration_mismatch(expected, actual, value, location);
}

// `=`, `+=` and `-=` keep a duration a duration; `*=` and `/=` scale it by an `int`.
void SemanticAnalyzer::check_duration_assignment(const VarAssign& assign,
                                                 const TypeInfo& target,
                                                 const TypeInfo& value) const {
    if (target.kind != TypeKind::Duration && value.kind != TypeKind::Duration) {
        return;
    }
    if (assign.op == "=" || assign.op == "+=" || assign.op == "-=" || target.kind != TypeKind::Duration) {
        (void)report_duration_mismatch(target, value, *assign.value, assign.location);
        return;
    }
    if (value.kind != TypeKind::Int && value.kind != TypeKind::Unknown) {
        errors_.error(assign.location, "a duration scales only by an `int`; write `duration(seconds(d) " +
                                           assign.op.substr(0, 1) + " k)`");
    }
}

bool SemanticAnalyzer::report_duration_mismatch(const TypeInfo& expected,
                                                const TypeInfo& actual,
                                                const ExprNode& value,
                                                const SourceLocation& location) const {
    if (expected.kind == TypeKind::Unknown || actual.kind == TypeKind::Unknown) {
        return false;
    }
    if (expected.kind == TypeKind::Duration && actual.kind != TypeKind::Duration) {
        errors_.error(location, "expected a `duration`, got '" + type_display_name(actual) + "'; " + duration_hint(value));
        return true;
    }
    if (expected.kind != TypeKind::Duration && actual.kind == TypeKind::Duration) {
        errors_.error(location, "expected '" + type_display_name(expected) + "', got a `duration`; convert it with `seconds(" +
                                    spelled_or(value, "d") + ")`");
        return true;
    }
    return false;
}

void SemanticAnalyzer::report_entity_order(const BinaryExpr& comparison,
                                           const SourceLocation& location,
                                           const PairScope* pair_scope) const {
    const auto message = "entities have no operator `" + comparison.op + "`, only `==` and `!=`";
    if (pair_entity_binding(pair_scope, *comparison.left) == nullptr ||
        pair_entity_binding(pair_scope, *comparison.right) == nullptr) {
        errors_.error(location, message);
        return;
    }
    const auto left     = expression_spelling(*comparison.left, "a");
    const auto right    = expression_spelling(*comparison.right, "b");
    const bool swapped  = comparison.op == ">" || comparison.op == "<=";
    const bool or_equal = comparison.op.size() == 2;
    errors_.error(location,
                  std::format("{}; to compare their age, write `{}older({}, {})`",
                              message,
                              or_equal ? "not " : "",
                              swapped ? right : left,
                              swapped ? left : right));
}

TypeInfo SemanticAnalyzer::infer_duration_binary_type(const BinaryExpr& binary,
                                                      const TypeInfo& left,
                                                      const TypeInfo& right,
                                                      const SourceLocation& location) const {
    const auto& op            = binary.op;
    const bool left_duration  = left.kind == TypeKind::Duration;
    const bool right_duration = right.kind == TypeKind::Duration;
    const auto& other         = left_duration ? right : left;
    const auto& other_expr    = left_duration ? *binary.right : *binary.left;
    if (op == "==" || op == "!=" || op == "<" || op == ">" || op == "<=" || op == ">=") {
        (void)report_duration_mismatch(make_duration_type(), other, other_expr, other_expr.location);
        return make_bool_type();
    }
    if (op == "%") {
        errors_.error(location, "`%` is not defined for durations; write `d - (d / n) * n`");
        return make_unknown_type();
    }
    if (op == "+" || op == "-") {
        return report_duration_mismatch(make_duration_type(), other, other_expr, other_expr.location)
                   ? make_unknown_type()
                   : make_duration_type();
    }
    if (left_duration && right_duration) {
        if (op == "/") {
            return make_float_type();
        }
        errors_.error(location, "two durations can't be multiplied; a duration scales by an `int`");
        return make_unknown_type();
    }
    if (other.kind == TypeKind::Int && (op == "*" || left_duration)) {
        return make_duration_type();
    }
    if (other.kind == TypeKind::Float) {
        const auto& duration_expr = left_duration ? *binary.left : *binary.right;
        errors_.error(location, "a duration scales only by an `int`; write `duration(seconds(" +
                                    spelled_or(duration_expr, "d") + ") " + op + " " + spelled_or(other_expr, "k") +
                                    ")`");
        return make_unknown_type();
    }
    errors_.error(location, "no operator '" + op + "' for operand types '" + type_display_name(left) + "' and '" +
                                type_display_name(right) + "'");
    return make_unknown_type();
}

// `duration(x)` takes `float` (or `int`) seconds; `seconds(d)` takes a duration.
TypeInfo SemanticAnalyzer::infer_duration_conversion_type(
    const CallExpr& call,
    const std::string& name,
    const SourceLocation& location,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& local_bindings,
    const ResolvedStruct* handler_event,
    const PairScope* pair_scope) const {
    const bool to_duration = name == "duration";
    auto result            = to_duration ? make_duration_type() : make_float_type();
    if (call.args.size() != 1) {
        errors_.error(location, "`" + name + "(...)` takes one argument");
        return result;
    }
    const auto arg  = infer_expr_type(*call.args.front(), filter_bindings, local_bindings, handler_event, pair_scope);
    const bool fits = arg.kind == TypeKind::Unknown ||
                      (to_duration ? arg.kind == TypeKind::Float || arg.kind == TypeKind::Int
                                   : arg.kind == TypeKind::Duration);
    if (!fits) {
        const std::string expected =
            to_duration ? "`duration(...)` converts `float` seconds" : "`seconds(...)` takes a `duration`";
        errors_.error(location, expected + ", got '" + type_display_name(arg) + "'");
    }
    return result;
}

// `min`/`max` with a duration argument: a duration when the other argument is one too.
std::optional<TypeInfo> SemanticAnalyzer::infer_duration_join_type(
    const CallExpr& call,
    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
    const std::unordered_map<std::string, TypeInfo>& local_bindings,
    const ResolvedStruct* handler_event,
    const PairScope* pair_scope) const {
    const auto first  = infer_expr_type(*call.args[0], filter_bindings, local_bindings, handler_event, pair_scope);
    const auto second = infer_expr_type(*call.args[1], filter_bindings, local_bindings, handler_event, pair_scope);
    if (first.kind != TypeKind::Duration && second.kind != TypeKind::Duration) {
        return std::nullopt;
    }
    const bool first_duration = first.kind == TypeKind::Duration;
    const auto& other_arg     = first_duration ? *call.args[1] : *call.args[0];
    return report_duration_mismatch(make_duration_type(), first_duration ? second : first, other_arg, other_arg.location)
               ? make_unknown_type()
               : make_duration_type();
}

// 84 after extracting infer_ident_expr_type/infer_member_expr_type (task
// 6.12); still the exhaustive ExprNode-variant type-inference dispatch, with
// several arms recursing into itself (Unary/Binary/If/List).
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
TypeInfo SemanticAnalyzer::infer_expr_type(const ExprNode& expr,
                                           const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                           const std::unordered_map<std::string, TypeInfo>& local_bindings,
                                           const ResolvedStruct* handler_event,
                                           const PairScope* pair_scope) const {
    if (const auto* literal = std::get_if<LiteralExpr>(&expr.expr)) {
        switch (literal->kind) {
            case LiteralExpr::Kind::Int:
                return make_int_type();
            case LiteralExpr::Kind::Float:
                return make_float_type();
            case LiteralExpr::Kind::String:
                return make_string_type();
            case LiteralExpr::Kind::HexColor:
                return make_color_type();
            case LiteralExpr::Kind::Bool:
                return make_bool_type();
            case LiteralExpr::Kind::Duration:
                return make_duration_type();
        }
    }

    if (const auto* ident = std::get_if<IdentExpr>(&expr.expr)) {
        return infer_ident_expr_type(*ident, expr.location, filter_bindings, local_bindings, pair_scope);
    }

    if (std::holds_alternative<SelfExpr>(expr.expr)) {
        if (handler_event == nullptr && !local_bindings.contains("__self_context")) {
            errors_.error(expr.location, "`self` only allowed inside rule event handlers");
            return make_unknown_type();
        }
        if (pair_scope != nullptr && pair_scope->size() == 1 && pair_scope->begin()->second.relation.has_value()) {
            errors_.error(expr.location,
                          "`self` is unavailable in a relation row domain; a row is no entity, use `" +
                              pair_scope->begin()->first + ".from` or `" + pair_scope->begin()->first + ".to`");
            return make_unknown_type();
        }
        if (pair_scope != nullptr) {
            errors_.error(expr.location,
                          "`self` is unavailable in a pair handler; a pair tuple has no unique current entity, use "
                          "an explicit binding instead");
            return make_unknown_type();
        }
        return make_entity_id_type();
    }

    if (const auto* member = std::get_if<MemberExpr>(&expr.expr)) {
        return infer_member_expr_type(
            *member, expr.location, filter_bindings, local_bindings, handler_event, pair_scope);
    }
    if (const auto* access = std::get_if<TraitAccessExpr>(&expr.expr)) {
        return infer_trait_access_type(
            *access, {}, expr.location, filter_bindings, local_bindings, handler_event, pair_scope);
    }
    if (const auto* test = std::get_if<RelationTestExpr>(&expr.expr)) {
        return infer_relation_test_type(*test, filter_bindings, local_bindings, handler_event, pair_scope);
    }

    if (const auto* spawn = std::get_if<SpawnExpr>(&expr.expr)) {
        validate_template_arguments(spawn->template_name, spawn->arguments, spawn->location,
                                    filter_bindings, local_bindings, handler_event, pair_scope);
        return make_entity_id_type();
    }
    if (const auto* qcall = std::get_if<QueryCallExpr>(&expr.expr)) {
        if (handler_event == nullptr) {
            errors_.error(expr.location,
                          "query expressions require world access; only allowed inside rule event handlers");
        }
        for (const auto& pred : qcall->filters) {
            if (!is_trait_declared(pred.trait_name)) {
                errors_.error(pred.location, "undeclared trait '" + pred.trait_name + "' in query filter");
            }
        }
        auto resolved               = get_query_module_and_func(*qcall->callee);
        const std::string func_name = resolved.has_value() ? resolved->second : [&]() -> std::string {
            if (const auto* m = std::get_if<MemberExpr>(&qcall->callee->expr)) {
                return m->member;
            }
            return "";
        }();
        if (resolved.has_value() && !query_module_provides(resolved->first, resolved->second)) {
            errors_.error(qcall->location,
                          "'" + resolved->second + "' is not a query function of module '" + resolved->first + "'");
        }
        validate_query_named_args(*qcall, func_name, filter_bindings, local_bindings, handler_event);
        if (func_name == "stacking_order") {
            return make_int_type();
        }
        if (func_name == "parent") {
            return make_entity_id_type();
        }
        if (func_name == "children" || func_name == "hierarchy_preorder" || func_name == "hierarchy_postorder") {
            return make_list_type(make_entity_id_type());
        }
        return make_unknown_type();
    }
    if (const auto* call = std::get_if<CallExpr>(&expr.expr)) {
        if (call->resolved_struct_id.has_value()) {
            return infer_struct_construction_type(
                *call, expr.location, filter_bindings, local_bindings, handler_event, pair_scope);
        }
        if (call->has_named_args()) {
            errors_.error(expr.location, "named arguments are only allowed when constructing a struct");
        }
        if (const auto* ident = std::get_if<IdentExpr>(&call->callee->expr); ident != nullptr && ident->name == "range") {
            errors_.error(expr.location, "`range()` is only valid as the iterable of a `for` statement");
            return make_unknown_type();
        }
        if (auto vector_type = infer_vector_constructor_call_type(*call, expr.location, filter_bindings,
                                                                   local_bindings, handler_event, pair_scope)) {
            return *vector_type;
        }
        if (is_std_text_format_callee(*call->callee)) {
            return make_string_type();
        }
        if (const auto* ident = std::get_if<IdentExpr>(&call->callee->expr);
            ident != nullptr && ident->name == "float" && !func_names_.contains(ident->name)) {
            return make_float_type();
        }
        if (const auto* ident = std::get_if<IdentExpr>(&call->callee->expr);
            ident != nullptr && ident->name == "adjacent" && !func_names_.contains(ident->name)) {
            return make_bool_type();
        }
        if (const auto* ident = std::get_if<IdentExpr>(&call->callee->expr);
            ident != nullptr && is_duration_conversion(ident->name) && !func_names_.contains(ident->name)) {
            return infer_duration_conversion_type(
                *call, ident->name, expr.location, filter_bindings, local_bindings, handler_event, pair_scope);
        }
        if (auto* ident = std::get_if<IdentExpr>(&call->callee->expr); ident != nullptr && ident->name == "exists") {
            if (handler_event == nullptr) {
                errors_.error(expr.location,
                              "`exists()` requires world access; only allowed inside rule event handlers");
            }
            if (call->args.size() != 1) {
                return make_bool_type();
            }
            auto arg_type =
                infer_expr_type(*call->args.front(), filter_bindings, local_bindings, handler_event, pair_scope);
            if (arg_type.kind != TypeKind::EntityId && arg_type.kind != TypeKind::Unknown) {
                errors_.error(expr.location, "`exists()` argument must be of type `entity_id`");
            }
            return make_bool_type();
        }
        if (auto* ident = std::get_if<IdentExpr>(&call->callee->expr);
            ident != nullptr && !func_names_.contains(ident->name) && !imports_.empty()) {
            auto provider_it = imports_.func_providers.find(ident->name);
            if (provider_it != imports_.func_providers.end() && !provider_it->second.empty() &&
                !find_std_core_provider(imports_, provider_it->second).has_value()) {
                errors_.error(expr.location,
                              imported_reference_diagnostic(imports_, "function", ident->name, provider_it->second));
            }
        }
        // An argument that reads through a link is typed here, which marks the read for later passes.
        for (const auto& arg : call->args) {
            bool typed_here = false;
            visit_expression(*arg, [&](const ExprNode& node) {
                const auto* access     = std::get_if<TraitAccessExpr>(&node.expr);
                const auto* comparison = std::get_if<BinaryExpr>(&node.expr);
                typed_here = typed_here || (access != nullptr && !access->resolved_trait_id.has_value()) ||
                             (comparison != nullptr && is_order_operator(comparison->op));
            });
            if (typed_here) {
                (void)infer_expr_type(*arg, filter_bindings, local_bindings, handler_event, pair_scope);
            }
        }
        const auto* function =
            call->resolved_callee_id.has_value() ? find_resolved_func(*call->resolved_callee_id) : nullptr;
        if (function == nullptr) {
            return make_unknown_type();
        }
        if (reference_arguments_checked_) {
            check_reference_arguments(*call, *function, filter_bindings, local_bindings);
        }
        if (join_callee(*call).has_value()) {
            if (auto joined =
                    infer_duration_join_type(*call, filter_bindings, local_bindings, handler_event, pair_scope)) {
                return *std::move(joined);
            }
        }
        return function->return_type.value_or(make_unknown_type());
    }
    if (const auto* unary = std::get_if<UnaryExpr>(&expr.expr)) {
        auto operand = infer_expr_type(*unary->operand, filter_bindings, local_bindings, handler_event, pair_scope);
        if (unary->op == "-" && operand.kind == TypeKind::Bool) {
            errors_.error(expr.location, "no operator '-' for operand type 'bool'");
            return make_unknown_type();
        }
        if (unary->op != "not") {
            mark_operands(unary->operands, operand, operand);
            return operand;
        }
        require_bool(operand, unary->operand->location, "operand of `not`");
        return make_bool_type();
    }
    if (const auto* binary = std::get_if<BinaryExpr>(&expr.expr)) {
        auto left  = infer_expr_type(*binary->left, filter_bindings, local_bindings, handler_event, pair_scope);
        auto right = infer_expr_type(*binary->right, filter_bindings, local_bindings, handler_event, pair_scope);
        if (binary->op == "and" || binary->op == "or") {
            require_bool(left, binary->left->location, "left operand of `" + binary->op + "`");
            require_bool(right, binary->right->location, "right operand of `" + binary->op + "`");
            return make_bool_type();
        }
        if (is_order_operator(binary->op) &&
            (left.kind == TypeKind::EntityId || right.kind == TypeKind::EntityId)) {
            report_entity_order(*binary, expr.location, pair_scope);
            return make_bool_type();
        }
        if ((left.kind == TypeKind::Duration || right.kind == TypeKind::Duration) &&
            left.kind != TypeKind::Unknown && right.kind != TypeKind::Unknown) {
            mark_operands(binary->operands, left, right);
            return infer_duration_binary_type(*binary, left, right, expr.location);
        }
        if ((binary->op == "==" || binary->op == "!=") &&
            ((left.kind == TypeKind::EntityId && right.kind == TypeKind::Int) ||
             (right.kind == TypeKind::EntityId && left.kind == TypeKind::Int))) {
            errors_.error(expr.location,
                          "entity_id has no null literal; use `exists(id)` to test handle validity or `add`/`remove` "
                          "to model absent relationships via trait presence");
        }
        if (binary->op == "==" || binary->op == "!=" || binary->op == "<" || binary->op == ">" || binary->op == "<=" ||
            binary->op == ">=" || binary->op == "and" || binary->op == "or") {
            const auto numeric = [](TypeKind kind) { return kind == TypeKind::Int || kind == TypeKind::Float; };
            if (numeric(left.kind) && numeric(right.kind)) {
                mark_operands(binary->operands, left, right);
            }
            return make_bool_type();
        }
        mark_operands(binary->operands, left, right);
        if ((left.kind == TypeKind::Bool || left.kind == TypeKind::Vec2 || left.kind == TypeKind::Vec3 ||
             left.kind == TypeKind::Color || right.kind == TypeKind::Bool || right.kind == TypeKind::Vec2 ||
             right.kind == TypeKind::Vec3 || right.kind == TypeKind::Color) &&
            left.kind != TypeKind::Unknown && right.kind != TypeKind::Unknown) {
            if (auto result_kind = lookup_vector_binary_op_result(left.kind, binary->op, right.kind)) {
                return vector_result_type_info(*result_kind);
            }
            errors_.error(expr.location, "no operator '" + binary->op + "' for operand types '" + left.name +
                                              "' and '" + right.name + "'");
            return make_unknown_type();
        }
        if (left.kind == TypeKind::Unknown || right.kind == TypeKind::Unknown) {
            return make_unknown_type();
        }
        if (left.kind == TypeKind::Float || right.kind == TypeKind::Float) {
            return make_float_type();
        }
        if (left.kind == TypeKind::Int && right.kind == TypeKind::Int) {
            return make_int_type();
        }
        return left;
    }
    if (const auto* if_expr = std::get_if<IfExpr>(&expr.expr)) {
        return infer_if_expr_type(*if_expr, filter_bindings, local_bindings, handler_event, pair_scope);
    }
    if (const auto* match_expr = std::get_if<MatchExpr>(&expr.expr)) {
        return infer_match_expr_type(
            *match_expr, expr.location, filter_bindings, local_bindings, handler_event, pair_scope);
    }
    if (const auto* list = std::get_if<ListExpr>(&expr.expr)) {
        if (list->elements.empty()) {
            return make_list_type(make_unknown_type());
        }
        return make_list_type(
            infer_expr_type(*list->elements.front(), filter_bindings, local_bindings, handler_event, pair_scope));
    }
    return make_unknown_type();
}

std::unordered_set<std::string> SemanticAnalyzer::get_archetype_fields(
    const std::vector<ArchetypeTraitEntry>& traits) const {
    std::unordered_set<std::string> fields;
    for (const auto& entry : traits) {
        if (const auto* trait = find_resolved_trait(entry.trait_name)) {
            for (const auto& f : trait->fields) {
                fields.insert(f.name);
            }
        }
    }
    return fields;
}

// ── Shared trait-override-assignment validation (6-site family) ────────────

void SemanticAnalyzer::validate_trait_override_assignments(const std::vector<const ArchetypeTraitEntry*>& entries,
                                                           const std::string& context_desc,
                                                           bool check_self,
                                                           bool report_unknown_trait,
                                                           std::unordered_set<std::string>* provided) {
    for (const auto* entry : entries) {
        const auto* trait = find_resolved_trait(entry->trait_name);
        if (trait == nullptr) {
            if (report_unknown_trait) {
                errors_.error(entry->location, "undeclared trait '" + entry->trait_name + "' in " + context_desc);
            }
            continue;
        }

        std::unordered_set<std::string> trait_fields;
        for (const auto& field : trait->fields) {
            trait_fields.insert(field.name);
        }

        for (const auto& assign : entry->assignments) {
            if (provided != nullptr) {
                provided->insert(assign.name);
            }
            if (!trait_fields.contains(assign.name)) {
                errors_.error(
                    assign.location,
                    "unknown field '" + assign.name + "' for trait '" + entry->trait_name + "' in " + context_desc);
            }
            const auto* field = find_field_in(trait->fields, assign.name);
            reject_cell_field_value(*trait, assign.name, assign.location);
            report_constant_duration_mismatch(
                find_field_type_in(trait->fields, assign.name), *assign.value, assign.location);
            if (field != nullptr && field->type.kind != TypeKind::EntityId && names_entity(*assign.value)) {
                errors_.error(assign.location,
                              "type mismatch for field '" + assign.name + "' in " + context_desc +
                                  ": an entity name is an entity_id value");
            }
            if (check_self && expr_contains_self(*assign.value)) {
                errors_.error(assign.location, "`self` only allowed inside rule event handlers");
            }
        }
    }
}

// ── Task 5.1, 5.2: Validate template and unit declarations ──────────────────

void SemanticAnalyzer::validate_template_unit_declarations(  // NOLINT(readability-function-cognitive-complexity)
    ProgramNode& program) {
    for (auto& decl : program.declarations) {
        std::visit(
            [this](auto& node) {  // NOLINT(readability-function-cognitive-complexity)
                using T = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<T, TemplateNode> || std::is_same_v<T, EntityNode>) {
                    const std::string KIND = std::is_same_v<T, TemplateNode> ? "template" : "entity";

                    // Hierarchical children require the Parent trait for generated
                    // parent relations (dsl-hierarchical-entity-templates D6).
                    if (!node.children.empty() && !is_trait_declared("Parent")) {
                        errors_.error(node.location,
                                      "hierarchical `children:` requires the `Parent` trait to be available; "
                                      "add `use std.core` (or another module providing `Parent`)");
                    }

                    validate_child_archetypes(node.children, KIND, node.name);

                    // For template-backed entities, validate the template reference; body entries are
                    // overrides (not inline traits), so skip the standard trait/field checks below.
                    if constexpr (std::is_same_v<T, EntityNode>) {
                        if (node.template_ref.has_value()) {
                            validate_archetype_template_ref(
                                *node.template_ref, node.location, "entity '" + node.name + "'");
                            return;  // skip inline-entity trait validation for template-backed entities
                        }
                    }

                    // 5.1 / 3.1: Validate all traits in nested trait blocks are declared.
                    // Resolve via canonical helper to catch ambiguous imports and unknown qualifiers.
                    // AST trait_name is preserved for backward-compatible codegen (task 5.x).
                    for (auto& entry : node.traits) {
                        const auto prev_errors = errors_.error_count();
                        auto canonical         = resolve_trait_ref_to_canonical(entry.trait_name, entry.location);
                        if (canonical.empty() && errors_.error_count() == prev_errors) {
                            errors_.error(
                                entry.location,
                                "undeclared trait '" + entry.trait_name + "' in " + KIND + " '" + node.name + "'");
                        }
                    }

                    for (const auto& template_use : node.template_uses) {
                        resolve_archetype_template_use(template_use, KIND, node.name);
                    }

                    // 5.1: Validate field assignments in trait blocks belong to the trait
                    std::vector<const ArchetypeTraitEntry*> trait_entries;
                    trait_entries.reserve(node.traits.size());
                    for (const auto& entry : node.traits) {
                        trait_entries.push_back(&entry);
                    }
                    validate_trait_override_assignments(trait_entries,
                                                        KIND + " '" + node.name + "'",
                                                        /*check_self=*/true,
                                                        /*report_unknown_trait=*/false);

                    // 5.2: Compute required fields for templates
                    // (fields that are `var` with no default and not initialized in trait block)
                    if constexpr (std::is_same_v<T, TemplateNode>) {
                        std::unordered_set<std::string> provided;
                        for (auto& entry : node.traits) {
                            for (auto& assign : entry.assignments) {
                                provided.insert(assign.name);
                            }
                        }

                        std::unordered_set<std::string> required;
                        for (auto& entry : node.traits) {
                            const auto* trait = find_resolved_trait(entry.trait_name);
                            if (!trait) {
                                continue;
                            }

                            for (auto& field : trait->fields) {
                                if (field.is_var && !field.has_default && !provided.contains(field.name)) {
                                    required.insert(field.name);
                                }
                            }
                        }
                        template_required_fields_[node.name] = std::move(required);
                    }
                }
            },
            decl);
    }
}

// ── Hierarchical entity templates (dsl-hierarchical-entity-templates) ────────

// Validate a `from TemplateName` reference using the same local/imported
// resolution rules as top-level template-backed entities.
void SemanticAnalyzer::validate_archetype_template_ref(const std::string& tmpl_ref,
                                                       const SourceLocation& location,
                                                       const std::string& owner_desc) {
    // Unified lookup accepts alias-, canonical-, and current-module-qualified
    // spellings; the string-splitting below only produces diagnostics.
    if (try_resolve_ref_of_kind(tmpl_ref, {SymbolKind::Template}).has_value()) {
        return;
    }

    const auto dot = tmpl_ref.rfind('.');
    if (dot != std::string::npos) {
        const auto qualifier     = tmpl_ref.substr(0, dot);
        const auto template_name = tmpl_ref.substr(dot + 1);
        const auto* module       = find_imported_module(qualifier);
        if (module == nullptr) {
            errors_.error(location, "unknown module qualifier '" + qualifier + "' in 'from' clause of " + owner_desc);
        } else {
            auto non_pub_it = imports_.non_pub_template_names.find(qualifier);
            if (non_pub_it != imports_.non_pub_template_names.end() && non_pub_it->second.contains(template_name)) {
                errors_.error(location, "template '" + template_name + "' is not public in module '" + qualifier + "'");
            } else if (imported_symbols_contain_non_template(*module, template_name)) {
                errors_.error(location,
                              "'" + template_name + "' is not a template; 'from' clause must reference a template");
            } else {
                errors_.error(location, "undefined template '" + template_name + "' in module '" + qualifier + "'");
            }
        }
        return;
    }

    if (template_names_.contains(tmpl_ref)) {
        return;  // valid local template — override validation happens after flattening
    }
    if (local_non_template_symbol_exists(tmpl_ref)) {
        errors_.error(location, "'" + tmpl_ref + "' is not a template; 'from' clause must reference a template");
        return;
    }
    if (!imports_.empty()) {
        if (imports_.template_providers.contains(tmpl_ref)) {
            const auto& providers = imports_.template_providers.at(tmpl_ref);
            if (find_std_core_provider(imports_, providers).has_value()) {
                return;
            }
            errors_.error(location, imported_reference_diagnostic(imports_, "template", tmpl_ref, providers));
            return;
        }
        for (const auto& [qualifier, names] : imports_.non_pub_template_names) {
            if (names.contains(tmpl_ref)) {
                errors_.error(location, std::format("template '{}' is not public in module '{}'", tmpl_ref, qualifier));
                return;
            }
        }
    }
    errors_.error(location, "undefined template '" + tmpl_ref + "' in " + owner_desc);
}

// Validate authored child declarations: sibling role uniqueness, no manual
// Parent trait blocks (D8), and root-archetype trait/field rules for inline
// (non-`from`) children. `from`-child bodies are overrides and are validated
// against the flattened template during flattening.
void SemanticAnalyzer::validate_child_archetypes(  // NOLINT(readability-function-cognitive-complexity) -- still 28
                                                   // after trait-override extraction; not further in scope here
    const std::vector<ChildArchetypeNode>& children,
    const std::string& archetype_kind,
    const std::string& archetype_name) {
    std::unordered_set<std::string> sibling_roles;
    for (const auto& child : children) {
        if (!sibling_roles.insert(child.role).second) {
            errors_.error(child.location,
                          std::format("duplicate child role '{}' in {} '{}'; sibling child roles must be unique",
                                      child.role,
                                      archetype_kind,
                                      archetype_name));
        }

        for (const auto& entry : child.traits) {
            if (entry.trait_name == "Parent") {
                errors_.error(entry.location,
                              "child '" + child.role +
                                  "' declares a manual `Parent` trait; the `children:` nesting itself assigns "
                                  "the parent relation");
            }
        }

        if (child.template_ref.has_value()) {
            validate_archetype_template_ref(
                *child.template_ref,
                child.location,
                std::format("child '{}' of {} '{}'", child.role, archetype_kind, archetype_name));
        } else {
            for (const auto& entry : child.traits) {
                if (entry.trait_name == "Parent") {
                    continue;  // already reported above
                }
                if (!is_trait_declared(entry.trait_name)) {
                    errors_.error(entry.location,
                                  std::format("undeclared trait '{}' in child '{}' of {} '{}'",
                                              entry.trait_name,
                                              child.role,
                                              archetype_kind,
                                              archetype_name));
                }
            }

            for (const auto& template_use : child.template_uses) {
                resolve_archetype_template_use(template_use, "child", child.role);
            }

            std::vector<const ArchetypeTraitEntry*> trait_entries;
            trait_entries.reserve(child.traits.size());
            for (const auto& entry : child.traits) {
                trait_entries.push_back(&entry);
            }
            validate_trait_override_assignments(
                trait_entries, "child '" + child.role + "'", /*check_self=*/true, /*report_unknown_trait=*/false);
        }

        validate_child_archetypes(child.children, archetype_kind, archetype_name);
    }
}

// Validate a nested child override tree against a flattened child list:
// unknown roles, traits not present on the child, unknown fields, and `self`
// usage outside handlers (declaration sites only).
void SemanticAnalyzer::validate_child_override_tree(const std::vector<ChildOverrideNode>& overrides,
                                                    const std::vector<ChildArchetypeNode>& base_children,
                                                    const std::string& site_desc,
                                                    bool allow_self) {
    for (const auto& override_node : overrides) {
        auto target = std::ranges::find_if(
            base_children, [&override_node](const auto& candidate) { return candidate.role == override_node.role; });
        if (target == base_children.end()) {
            std::string known;
            for (const auto& child : base_children) {
                if (!known.empty()) {
                    known += ", ";
                }
                known += "'" + child.role + "'";
            }
            errors_.error(override_node.location,
                          "unknown child role '" + override_node.role + "' in " + site_desc +
                              (known.empty() ? "; it has no child roles" : "; known child roles: " + known));
            continue;
        }

        std::unordered_set<std::string> child_trait_names;
        for (const auto& entry : target->traits) {
            child_trait_names.insert(entry.trait_name);
        }

        std::vector<const ArchetypeTraitEntry*> valid_entries;
        for (const auto& entry : override_node.traits) {
            if (!child_trait_names.contains(entry.trait_name)) {
                errors_.error(entry.location,
                              "trait '" + entry.trait_name + "' is not part of child '" + override_node.role + "' in " +
                                  site_desc + "; cannot override it");
                continue;
            }
            valid_entries.push_back(&entry);
        }
        validate_trait_override_assignments(valid_entries,
                                            "child override '" + override_node.role + "'",
                                            /*check_self=*/!allow_self,
                                            /*report_unknown_trait=*/false);

        validate_child_override_tree(override_node.children, target->children, site_desc, allow_self);
    }
}

// Check that every required field (var, no default) of each descendant is
// satisfied by the flattened child traits or by creation-site overrides.
static std::unordered_set<std::string> provided_field_names(const std::vector<ArchetypeTraitEntry>& entries) {
    std::unordered_set<std::string> provided;
    for (const auto& entry : entries) {
        for (const auto& assignment : entry.assignments) {
            provided.insert(assignment.name);
        }
    }
    return provided;
}

void SemanticAnalyzer::validate_child_required_fields(const std::vector<ChildArchetypeNode>& children,
                                                      const std::vector<ChildOverrideNode>& overrides,
                                                      const std::string& site_desc,
                                                      const SourceLocation& site_loc) {
    for (const auto& child : children) {
        const ChildOverrideNode* override_node = nullptr;
        for (const auto& candidate : overrides) {
            if (candidate.role == child.role) {
                override_node = &candidate;
                break;
            }
        }

        auto provided = provided_field_names(child.traits);
        if (override_node != nullptr) {
            const auto overridden = provided_field_names(override_node->traits);
            provided.insert(overridden.begin(), overridden.end());
        }

        for (const auto& entry : child.traits) {
            const auto* trait = find_resolved_trait(entry.trait_name);
            if (trait == nullptr) {
                continue;
            }
            for (const auto& field : trait->fields) {
                if (field.is_var && !field.has_default && !provided.contains(field.name)) {
                    errors_.error(
                        site_loc,
                        "required field '" + field.name + "' not set for child '" + child.role + "' in " + site_desc);
                }
            }
        }

        validate_child_required_fields(child.children,
                                       override_node != nullptr ? override_node->children : kNoChildOverrides,
                                       site_desc,
                                       site_loc);
    }
}

void SemanticAnalyzer::validate_declared_entity_parents(const ProgramNode& program) {
    std::vector<const EntityNode*> entities;
    for (const auto& declaration : program.declarations) {
        if (const auto* entity = std::get_if<EntityNode>(&declaration)) {
            entities.push_back(entity);
        }
    }
    const auto cyclic = parent_first_order(entities).cyclic;
    if (cyclic.empty()) {
        return;
    }
    std::string names;
    for (const auto* entity : cyclic) {
        names += (names.empty() ? "" : ", ") + declared_entity_identity(*entity);
    }
    errors_.error(cyclic.front()->location, "declared entities form a Parent cycle: " + names);
}

// Load-time entities create their descendants at module load, so every
// descendant's required fields must be satisfied by the flattened tree.
void SemanticAnalyzer::validate_hierarchical_entities(ProgramNode& program) {
    for (auto& decl : program.declarations) {
        auto* entity = std::get_if<EntityNode>(&decl);
        if (entity == nullptr || entity->children.empty()) {
            continue;
        }
        validate_child_required_fields(
            entity->children, kNoChildOverrides, "entity '" + entity->name + "'", entity->location);
    }
}

struct SemanticAnalyzer::TemplateCycleValidator {
    struct Edge {
        std::string target;
        SourceLocation location;
    };
    enum class VisitState : std::uint8_t { Visiting, Done };
    SemanticAnalyzer* analyzer = nullptr;
    std::unordered_map<std::string, std::vector<Edge>> graph;
    std::vector<std::string> template_order;
    std::unordered_map<std::string, VisitState> state;
    std::vector<std::string> stack;
    std::unordered_set<std::string> reported_cycle_keys;

    void collect(ProgramNode& program) {
        for (auto& decl : program.declarations) {
            auto* tmpl = std::get_if<TemplateNode>(&decl);
            if (tmpl == nullptr) {
                continue;
            }

            template_order.push_back(tmpl->name);
            auto& edges = graph[tmpl->name];

            auto add_edge = [this, &edges](const std::string& target, const SourceLocation& location) {
                if (target.contains('.')) {
                    return;
                }
                if (analyzer->template_names_.contains(target)) {
                    edges.push_back({.target = target, .location = location});
                }
            };

            for (const auto& use : tmpl->template_uses) {
                add_edge(use.template_name, use.location);
            }

            // Child `from` references and child body `use` entries are template
            // dependency edges too: creating the template creates its children
            // (dsl-hierarchical-entity-templates D7/D11).
            std::function<void(const ChildArchetypeNode&)> collect_child_edges =
                [&add_edge, &collect_child_edges](const ChildArchetypeNode& child) {
                    if (child.template_ref.has_value()) {
                        add_edge(*child.template_ref, child.location);
                    }
                    for (const auto& use : child.template_uses) {
                        add_edge(use.template_name, use.location);
                    }
                    for (const auto& grandchild : child.children) {
                        collect_child_edges(grandchild);
                    }
                };
            for (const auto& child : tmpl->children) {
                collect_child_edges(child);
            }
        }
    }

    void report_cycle(const std::string& target, const SourceLocation& location) {
        auto cycle_start = std::ranges::find(stack, target);
        if (cycle_start == stack.end()) {
            return;
        }

        std::vector<std::string> cycle(cycle_start, stack.end());
        cycle.push_back(target);

        std::string key;
        for (const auto& name : cycle) {
            if (!key.empty()) {
                key += "->";
            }
            key += name;
        }
        if (!reported_cycle_keys.insert(key).second) {
            return;
        }

        std::ostringstream msg;
        msg << "cyclic template-use graph detected: ";
        for (std::size_t i = 0; i < cycle.size(); ++i) {
            if (i > 0) {
                msg << " -> ";
            }
            msg << cycle[i];
        }
        analyzer->errors_.error(location, msg.str());
    }

    void visit(const std::string& name) {
        if (auto state_it = state.find(name); state_it != state.end()) {
            return;
        }

        state[name] = VisitState::Visiting;
        stack.push_back(name);

        if (auto graph_it = graph.find(name); graph_it != graph.end()) {
            for (const auto& edge : graph_it->second) {
                auto edge_state = state.find(edge.target);
                if (edge_state == state.end()) {
                    visit(edge.target);
                    continue;
                }
                if (edge_state->second == VisitState::Visiting) {
                    report_cycle(edge.target, edge.location);
                }
            }
        }

        stack.pop_back();
        state[name] = VisitState::Done;
    }
};

void SemanticAnalyzer::validate_template_use_cycles(ProgramNode& program) {
    TemplateCycleValidator validator{
        .analyzer = this, .graph = {}, .template_order = {}, .state = {}, .stack = {}, .reported_cycle_keys = {}};
    validator.collect(program);
    for (const auto& name : validator.template_order) {
        validator.visit(name);
    }
}

void SemanticAnalyzer::validate_template_argument_purity(const ExprNode& expr) const {
    check_purity_deny_list(expr,
        [this](const CallExpr& call) {
            if (!call.resolved_callee_id.has_value()) {
                return;
            }
            const auto* function = find_resolved_func(*call.resolved_callee_id);
            if (function == nullptr || !function->effect_summary.has_value() || !function->effect_summary->empty()) {
                errors_.error(call.location, "template arguments and defaults must be pure");
            }
        },
        [this](const SpawnExpr& spawn) { errors_.error(spawn.location, "template arguments and defaults must be pure"); },
        [this](const QueryCallExpr& query) { errors_.error(query.location, "template arguments and defaults must be pure"); });
}

// Template arguments and defaults may read module constants by bare name.
std::unordered_map<std::string, TypeInfo> SemanticAnalyzer::template_value_scope(
    const std::unordered_map<std::string, TypeInfo>& locals) const {
    std::unordered_map<std::string, TypeInfo> scope;
    for (const auto& [name, constant] : result_.consts) {
        scope.emplace(name, constant.type);
    }
    for (const auto& [name, type] : locals) {
        scope[name] = type;
    }
    return scope;
}

void SemanticAnalyzer::validate_template_value_names(
    const ExprNode& expr,
    const std::unordered_map<std::string, const ResolvedTrait*>& filters,
    const std::unordered_map<std::string, TypeInfo>& locals,
    const ResolvedStruct* event, const PairScope* pairs) const {
    // A callee name and the root of a member chain carry no standalone type, so
    // only whole-expression inference can judge them; the pre-order walk reaches
    // each parent before the child it excuses.
    std::unordered_set<const ExprNode*> deferred;
    visit_expression(expr, [&](const ExprNode& node) {
        if (const auto* call = std::get_if<CallExpr>(&node.expr)) {
            deferred.insert(call->callee.get());
        }
        if (const auto* member = std::get_if<MemberExpr>(&node.expr)) {
            deferred.insert(member->object.get());
        }
        if (const auto* access = std::get_if<TraitAccessExpr>(&node.expr)) {
            deferred.insert(access->object.get());
        }
        const auto* ident = std::get_if<IdentExpr>(&node.expr);
        if (ident == nullptr || deferred.contains(&node) || is_known_type(ident->name)) {
            return;
        }
        const bool module_name = std::ranges::any_of(imports_.modules, [&](const auto& module) {
            return module.first == ident->name || module.first.starts_with(ident->name + ".");
        });
        if (module_name) {
            return;
        }
        if (infer_expr_type(node, filters, locals, event, pairs).kind == TypeKind::Unknown) {
            errors_.error(node.location, "name '" + ident->name + "' is unavailable in this template argument or default");
        }
    });
}

void SemanticAnalyzer::collect_template_signature(const TemplateNode& node) {
    auto& signature = result_.template_parameters[node.name];
    std::unordered_map<std::string, TypeInfo> earlier;
    for (const auto& parameter : node.parameters) {
        auto type = resolve_field_type(parameter.type);
        if (earlier.contains(parameter.name)) {
            errors_.error(parameter.location, "duplicate template parameter '" + parameter.name + "'");
            continue;
        }
        ResolvedTemplateParameter resolved{.name = parameter.name, .type = type, .location = parameter.location};
        if (parameter.default_value.has_value()) {
            resolved.default_value = clone_expr(**parameter.default_value);
            const auto scope       = template_value_scope(earlier);
            validate_template_argument_purity(*resolved.default_value);
            validate_template_value_names(*resolved.default_value, {}, scope, nullptr);
            const auto actual = infer_expr_type(*resolved.default_value, {}, scope, nullptr);
            if (!same_type(type, actual)) {
                errors_.error(
                    parameter.location,
                    "template default must match parameter type and use only constants or earlier parameters");
            }
        }
        signature.push_back(std::move(resolved));
        earlier.emplace(parameter.name, std::move(type));
    }
    for (const auto& child : node.children) {
        if (earlier.contains(child.role)) {
            errors_.error(child.location, "child role conflicts with template parameter '" + child.role + "'");
        }
    }
}

void SemanticAnalyzer::collect_template_parameters(ProgramNode& program) {
    // Applications are looked up by their source spelling, and an aliased import
    // is addressable by either its alias or its canonical module path, so both
    // spellings must resolve to the same signature.
    auto register_import = [this](const std::string& prefix, const std::string& name,
                                  const ImportedTemplate& imported) {
        if (prefix.empty()) {
            return;
        }
        auto qualified = prefix;
        qualified.append(".").append(name);
        result_.template_parameters[qualified] = imported.parameters;
        result_.template_blueprints[qualified] = imported.blueprint;
    };
    for (const auto& [qualifier, module] : imports_.modules) {
        for (const auto& [name, imported] : module.templates) {
            register_import(qualifier, name, imported);
            if (module.module_name != qualifier) {
                register_import(module.module_name, name, imported);
            }
        }
    }
    for (auto& declaration : program.declarations) {
        auto* node = std::get_if<TemplateNode>(&declaration);
        if (node == nullptr) {
            continue;
        }
        collect_template_signature(*node);
    }
}

void SemanticAnalyzer::validate_template_arguments(
    const std::string& name, const TemplateArguments& arguments, const SourceLocation& location,
    const std::unordered_map<std::string, const ResolvedTrait*>& filters,
    const std::unordered_map<std::string, TypeInfo>& locals,
    const ResolvedStruct* event, const PairScope* pairs) const {
    const auto found = result_.template_parameters.find(name);
    if (found == result_.template_parameters.end() || arguments.bound) {
        return;
    }
    arguments.bound  = true;
    const auto scope = template_value_scope(locals);
    std::unordered_map<std::string, const ResolvedTemplateParameter*> parameters;
    for (const auto& parameter : found->second) {
        parameters.emplace(parameter.name, &parameter);
    }
    std::unordered_set<std::string> supplied;
    for (const auto& argument : arguments.values) {
        if (!supplied.insert(argument.name).second) {
            errors_.error(argument.location, "duplicate template argument '" + argument.name + "'");
        }
        const auto parameter = parameters.find(argument.name);
        if (parameter == parameters.end()) {
            errors_.error(argument.location, "unknown template argument '" + argument.name + "'");
            continue;
        }
        validate_template_argument_purity(*argument.value);
        validate_template_value_names(*argument.value, filters, scope, event, pairs);
        const auto actual = infer_expr_type(*argument.value, filters, scope, event, pairs);
        if (!same_type(parameter->second->type, actual)) {
            errors_.error(argument.location, "template argument '" + argument.name + "' must have type '" + parameter->second->type.name + "'");
        } else if (const auto& expected = parameter->second->type;
                   is_link_type(expected) && !proves_link(*argument.value, *expected.symbol_id, actual, filters, pairs)) {
            report_unproven_link(argument.name, *expected.symbol_id, argument.location);
        }
        const auto index = static_cast<std::size_t>(parameter->second - found->second.data());
        arguments.bindings.push_back({.index = index, .type = parameter->second->type,
                                      .value = clone_expr(*argument.value)});
    }
    for (const auto& parameter : found->second) {
        if (!supplied.contains(parameter.name) && parameter.default_value == nullptr) {
            errors_.error(location, "missing required template argument '" + parameter.name + "'");
        }
        if (!supplied.contains(parameter.name) && parameter.default_value != nullptr) {
            const auto index = static_cast<std::size_t>(&parameter - found->second.data());
            arguments.bindings.push_back({.index = index, .type = parameter.type,
                                          .value = clone_expr(*parameter.default_value), .is_default = true});
        }
    }
}

void SemanticAnalyzer::validate_template_applications(ProgramNode& program) {
    using Locals = std::unordered_map<std::string, TypeInfo>;
    auto validate_uses = [this](const auto& uses, const Locals& locals) {
        for (const auto& use : uses) {
            validate_template_arguments(use.template_name, use.arguments, use.location, {}, locals, nullptr);
        }
    };
    auto validate_children = [this, &validate_uses](this auto&& self, const auto& children, const Locals& locals) -> void {
        for (const auto& child : children) {
            if (child.template_ref.has_value()) {
                validate_template_arguments(*child.template_ref, child.arguments, child.location, {}, locals, nullptr);
            }
            validate_uses(child.template_uses, locals);
            self(child.children, locals);
        }
    };
    for (const auto& declaration : program.declarations) {
        if (const auto* node = std::get_if<TemplateNode>(&declaration)) {
            Locals locals;
            for (const auto& parameter : result_.template_parameters.at(node->name)) {
                locals.emplace(parameter.name, parameter.type);
            }
            validate_uses(node->template_uses, locals);
            validate_children(node->children, locals);
        }
        if (const auto* node = std::get_if<EntityNode>(&declaration)) {
            if (node->template_ref.has_value()) {
                validate_template_arguments(*node->template_ref, node->arguments, node->location, {}, {}, nullptr);
            }
            validate_uses(node->template_uses, {});
            validate_children(node->children, {});
        }
    }
}

void SemanticAnalyzer::check_one_variant_per_state(const std::vector<ArchetypeTraitEntry>& traits,
                                                   const std::string& owner) {
    std::unordered_set<SymbolId> states;
    for (const auto& entry : traits) {
        const auto state = state_of_entry(entry);
        if (state.has_value() && !states.insert(*state).second) {
            errors_.error(entry.location, owner + " names two variants of state '" + state->local_name + "'");
        }
    }
}

void SemanticAnalyzer::validate_state_archetypes(const ProgramNode& program) {
    std::function<void(const std::vector<ChildArchetypeNode>&)> check_children =
        [&](const std::vector<ChildArchetypeNode>& children) {
            for (const auto& child : children) {
                check_one_variant_per_state(child.traits, "child '" + child.role + "'");
                check_children(child.children);
            }
        };
    for (const auto& decl : program.declarations) {
        if (const auto* entity = std::get_if<EntityNode>(&decl)) {
            check_one_variant_per_state(entity->traits, "entity '" + entity->name + "'");
            check_children(entity->children);
        } else if (const auto* tmpl = std::get_if<TemplateNode>(&decl)) {
            check_one_variant_per_state(tmpl->traits, "template '" + tmpl->name + "'");
            check_children(tmpl->children);
        }
    }
}

struct SemanticAnalyzer::TemplateFlattener {
    SemanticAnalyzer* analyzer = nullptr;
    std::reference_wrapper<const std::unordered_map<std::string, TemplateNode*>> local_templates;
    std::unordered_map<std::string, FlattenedArchetype> flattened_templates;
    std::unordered_set<std::string> visiting;

    [[nodiscard]] std::optional<FlattenedArchetype> find_flattened_template(const std::string& name) const {
        const auto found = analyzer->result_.template_blueprints.find(name);
        if (found == analyzer->result_.template_blueprints.end() || found->second == nullptr) {
            return std::nullopt;
        }
        const auto& blueprint = *found->second;
        return FlattenedArchetype{.traits = clone_archetype_trait_entries(blueprint.traits),
                                  .children = clone_child_archetype_nodes(blueprint.children),
                                  .initializers = blueprint.initializers};
    }

    void append_template_use(FlattenedArchetype& merged, const ArchetypeTemplateUseEntry& use) {
        std::optional<FlattenedArchetype> used;
        if (auto template_it = local_templates.get().find(use.template_name);
            template_it != local_templates.get().end() && template_it->second != nullptr) {
            used = flatten_template(*template_it->second);
        } else {
            used = find_flattened_template(use.template_name);
        }
        if (!used.has_value()) {
            return;
        }

        bind_application(*used, use.arguments, merged.initializers);
        for (const auto& used_trait : used->traits) {
            merge_trait_entry_into(merged.traits, used_trait);
        }
        for (const auto& used_child : used->children) {
            merge_child_archetype_into(merged.children, used_child);
        }
    }

    FlattenedArchetype flatten_body(const std::vector<ArchetypeBodyEntry>& body_entries,
                                    const std::vector<ArchetypeTemplateUseEntry>& template_uses,
                                    const std::vector<ArchetypeTraitEntry>& traits,
                                    const std::vector<ChildArchetypeNode>& children,
                                    std::vector<InitializerSlot> slots) {
        FlattenedArchetype merged;
        merged.initializers = std::move(slots);

        if (body_entries.empty()) {
            // Some tests construct AST nodes directly and predate body_entries.
            // Preserve the parser's effective order as use entries followed by
            // explicit trait blocks for those synthetic nodes.
            for (const auto& template_use : template_uses) {
                append_template_use(merged, template_use);
            }
            for (const auto& trait : traits) {
                merge_trait_entry_into(merged.traits, trait);
            }
        } else {
            for (const auto& entry : body_entries) {
                if (entry.kind == ArchetypeBodyEntry::Kind::TemplateUse) {
                    if (entry.index < template_uses.size()) {
                        append_template_use(merged, template_uses[entry.index]);
                    }
                    continue;
                }
                if (entry.index < traits.size()) {
                    merge_trait_entry_into(merged.traits, traits[entry.index]);
                }
            }
        }

        // Declared children flatten recursively and merge by role with any
        // children contributed by body-level `use` templates.
        for (const auto& child : children) {
            merge_child_archetype_into(merged.children, flatten_child(child, merged.initializers));
        }

        return merged;
    }

    ChildArchetypeNode flatten_child(const ChildArchetypeNode& node, std::vector<InitializerSlot>& slots) {
        ChildArchetypeNode flat;
        flat.role     = node.role;
        flat.location = node.location;

        auto own = flatten_body(node.body_entries, node.template_uses, node.traits, node.children, std::move(slots));
        slots = std::move(own.initializers);
        if (!node.template_ref.has_value()) {
            flat.traits   = std::move(own.traits);
            flat.children = std::move(own.children);
            return flat;
        }

        // D11: a `from`-template child splices the template's flattened subtree
        // (traits and descendants), then applies the child body and nested
        // overrides on top.
        FlattenedArchetype base;
        bool base_available = false;
        // Imported templates are keyed by their qualified spelling; a local one
        // is keyed by its bare name even when the source qualifies it with its
        // own module, so fall back to the unqualified name like entity sites do.
        const auto& tmpl_ref  = *node.template_ref;
        const auto dot        = tmpl_ref.rfind('.');
        const auto local_name = dot != std::string::npos ? tmpl_ref.substr(dot + 1) : tmpl_ref;
        if (auto imported = find_flattened_template(tmpl_ref); imported.has_value()) {
            base           = std::move(*imported);
            base_available = true;
        } else if (auto template_it = local_templates.get().find(local_name);
                   template_it != local_templates.get().end() && template_it->second != nullptr) {
            base           = flatten_template(*template_it->second);
            base_available = true;
        }
        if (base_available) {
            bind_application(base, node.arguments, slots);
        }

        for (const auto& trait : own.traits) {
            merge_trait_entry_into(base.traits, trait);
        }
        for (const auto& child : own.children) {
            merge_child_archetype_into(base.children, child);
        }
        if (base_available) {
            analyzer->validate_child_override_tree(
                node.child_overrides,
                base.children,
                "child '" + node.role + "' (from template '" + *node.template_ref + "')",
                /*allow_self=*/false);
        }
        apply_child_overrides_onto(base.children, node.child_overrides);

        flat.traits   = std::move(base.traits);
        flat.children = std::move(base.children);
        return flat;
    }

    FlattenedArchetype flatten_template(TemplateNode& tmpl) {
        if (auto flattened_it = flattened_templates.find(tmpl.name); flattened_it != flattened_templates.end()) {
            return clone_flattened(flattened_it->second);
        }

        if (!visiting.insert(tmpl.name).second) {
            // Cycle diagnostics are emitted by validate_template_use_cycles().
            // Avoid recursing indefinitely if analysis continues after errors.
            return FlattenedArchetype{.traits = clone_archetype_trait_entries(tmpl.traits), .children = {}};
        }

        std::vector<InitializerSlot> slots;
        for (const auto& parameter : analyzer->result_.template_parameters.at(tmpl.name)) {
            slots.push_back({.index = slots.size(), .type = parameter.type});
        }
        auto flattened = flatten_body(tmpl.body_entries, tmpl.template_uses, tmpl.traits, tmpl.children, std::move(slots));
        visiting.erase(tmpl.name);

        flattened_templates[tmpl.name] = clone_flattened(flattened);
        tmpl.traits                    = clone_archetype_trait_entries(flattened.traits);
        tmpl.children                  = clone_child_archetype_nodes(flattened.children);
        tmpl.initializers              = flattened.initializers;
        auto blueprint = std::make_shared<TemplateNode>();
        blueprint->name = tmpl.name;
        blueprint->resolved_template_id = tmpl.resolved_template_id;
        blueprint->traits = clone_archetype_trait_entries(tmpl.traits);
        blueprint->children = clone_child_archetype_nodes(tmpl.children);
        blueprint->initializers = tmpl.initializers;
        analyzer->result_.template_blueprints[tmpl.name] = std::move(blueprint);
        analyzer->archetype_traits_[tmpl.name]           = &tmpl.traits;
        analyzer->archetype_children_[tmpl.name]         = &tmpl.children;
        return flattened;
    }

    void flatten_entity(EntityNode* entity) {
        if (entity->template_ref.has_value()) {
            // Template-backed entity: start from template's flattened archetype, apply overrides
            const auto& tmpl_ref = *entity->template_ref;
            // analyzer->archetype_traits_ uses unqualified names; strip module qualifier if present
            const auto dot        = tmpl_ref.rfind('.');
            const auto lookup_key = dot != std::string::npos ? tmpl_ref.substr(dot + 1) : tmpl_ref;
            auto applied          = find_flattened_template(tmpl_ref);
            if (!applied.has_value()) {
                if (const auto found = local_templates.get().find(lookup_key);
                    found != local_templates.get().end() && found->second != nullptr) {
                    applied = flatten_template(*found->second);
                }
            }
            if (applied.has_value()) {
                bind_application(*applied, entity->arguments, entity->initializers);
                for (const auto& entry : entity->traits) {
                    merge_trait_entry_into(applied->traits, entry);
                }
                apply_child_overrides_onto(applied->children, entity->child_overrides);
                entity->traits                              = std::move(applied->traits);
                entity->children                            = std::move(applied->children);
                analyzer->archetype_traits_[entity->name]   = &entity->traits;
                analyzer->archetype_children_[entity->name] = &entity->children;
                return;
            }
            auto tmpl_it = analyzer->archetype_traits_.find(lookup_key);
            if (tmpl_it != analyzer->archetype_traits_.end() && tmpl_it->second != nullptr) {
                auto merged = clone_archetype_trait_entries(*tmpl_it->second);
                for (const auto& override_entry : entity->traits) {
                    merge_trait_entry_into(merged, override_entry);
                }
                entity->traits = std::move(merged);
            }
            // Splice the template's flattened child tree and apply the
            // entity's nested child overrides (validated afterwards in
            // validate_template_backed_entity_overrides).
            if (auto children_it = analyzer->archetype_children_.find(lookup_key);
                children_it != analyzer->archetype_children_.end() && children_it->second != nullptr) {
                auto merged_children = clone_child_archetype_nodes(*children_it->second);
                apply_child_overrides_onto(merged_children, entity->child_overrides);
                entity->children = std::move(merged_children);
            }
            // (If template not found, validation already reported the error; leave traits as-is)
        } else {
            auto flattened =
                flatten_body(entity->body_entries, entity->template_uses, entity->traits, entity->children, {});
            entity->traits       = clone_archetype_trait_entries(flattened.traits);
            entity->children     = clone_child_archetype_nodes(flattened.children);
            entity->initializers = std::move(flattened.initializers);
        }
        analyzer->archetype_traits_[entity->name]   = &entity->traits;
        analyzer->archetype_children_[entity->name] = &entity->children;
    }
};

void SemanticAnalyzer::flatten_template_compositions(ProgramNode& program) {
    std::unordered_map<std::string, TemplateNode*> local_templates;
    std::vector<TemplateNode*> template_order;

    for (auto& decl : program.declarations) {
        if (auto* tmpl = std::get_if<TemplateNode>(&decl)) {
            local_templates[tmpl->name] = tmpl;
            template_order.push_back(tmpl);
        }
    }

    TemplateFlattener flattener{
        .analyzer = this, .local_templates = local_templates, .flattened_templates = {}, .visiting = {}};

    for (auto* tmpl : template_order) {
        if (tmpl != nullptr) {
            (void)flattener.flatten_template(*tmpl);
        }
    }

    for (auto& decl : program.declarations) {
        if (auto* entity = std::get_if<EntityNode>(&decl)) {
            flattener.flatten_entity(entity);
        }
    }

    template_required_fields_.clear();
    for (auto* tmpl : template_order) {
        if (tmpl == nullptr) {
            continue;
        }

        const auto provided = provided_field_names(tmpl->traits);

        std::unordered_set<std::string> required;
        for (const auto& entry : tmpl->traits) {
            const auto* trait = find_resolved_trait(entry.trait_name);
            if (trait == nullptr) {
                continue;
            }
            for (const auto& field : trait->fields) {
                if (field.is_var && !field.has_default && !provided.contains(field.name)) {
                    required.insert(field.name);
                }
            }
        }
        template_required_fields_[tmpl->name] = std::move(required);
    }
}

// ── Template-backed entity override validation (runs after flattening) ───────

void SemanticAnalyzer::validate_template_backed_entity_overrides(  // NOLINT(readability-function-cognitive-complexity)
                                                                   // -- still 35 after trait-override extraction; not
                                                                   // further in scope here
    ProgramNode& program) {
    for (auto& decl : program.declarations) {
        auto* entity = std::get_if<EntityNode>(&decl);
        if (entity == nullptr || !entity->template_ref.has_value()) {
            continue;
        }

        const auto& tmpl_ref = *entity->template_ref;

        // Resolve the template's flattened archetype (already done by flatten_template_compositions).
        // archetype_traits_ uses unqualified names; strip module qualifier if present.
        const auto tmpl_dot = tmpl_ref.rfind('.');
        const auto tmpl_key = tmpl_dot != std::string::npos ? tmpl_ref.substr(tmpl_dot + 1) : tmpl_ref;
        auto tmpl_traits_it = archetype_traits_.find(tmpl_key);
        if (tmpl_traits_it == archetype_traits_.end() || tmpl_traits_it->second == nullptr) {
            continue;  // template not found — already reported in validate_template_unit_declarations
        }

        // Build set of trait names on the referenced template
        std::unordered_set<std::string> tmpl_trait_names;
        std::unordered_set<SymbolId> tmpl_states;
        for (const auto& te : *tmpl_traits_it->second) {
            tmpl_trait_names.insert(te.trait_name);
            if (auto state = state_of_entry(te)) {
                tmpl_states.insert(*state);
            }
        }

        // Validate each override entry; another variant of a template's state replaces it.
        std::vector<const ArchetypeTraitEntry*> valid_entries;
        for (auto& entry : entity->traits) {
            const auto state = state_of_entry(entry);
            if (!tmpl_trait_names.contains(entry.trait_name) && !(state.has_value() && tmpl_states.contains(*state))) {
                errors_.error(entry.location,
                              "trait '" + entry.trait_name + "' is not part of template '" + tmpl_ref +
                                  "'; cannot override it in entity '" + entity->name + "'");
                continue;
            }
            valid_entries.push_back(&entry);
        }
        validate_trait_override_assignments(
            valid_entries, "entity '" + entity->name + "'", /*check_self=*/true, /*report_unknown_trait=*/false);

        // Check required fields are satisfied by template defaults or entity overrides.
        // Deliberately scans every override (not just valid_entries above) to match
        // pre-refactor behavior — an override targeting an unrecognized trait still
        // counts its field names toward "provided", however incidentally.
        auto req_it = template_required_fields_.find(tmpl_key);
        if (req_it != template_required_fields_.end()) {
            const auto provided = provided_field_names(entity->traits);
            for (const auto& req : req_it->second) {
                if (!provided.contains(req)) {
                    errors_.error(entity->location,
                                  "required field '" + req + "' not set for entity '" + entity->name + "'");
                }
            }
        }

        // Validate nested child overrides against the template's flattened
        // child tree (dsl-hierarchical-entity-templates D5).
        if (auto children_it = archetype_children_.find(tmpl_key);
            children_it != archetype_children_.end() && children_it->second != nullptr) {
            validate_child_override_tree(entity->child_overrides,
                                         *children_it->second,
                                         "entity '" + entity->name + "' (from template '" + tmpl_ref + "')",
                                         /*allow_self=*/false);
        }
    }
}

// ── Task 5.3, 5.4: Validate spawn sites ─────────────────────────────────────

void SemanticAnalyzer::validate_spawn_stmts(  // NOLINT(readability-function-cognitive-complexity) -- still 63 after
                                              // trait-override extraction; not further in scope here
    const std::vector<std::unique_ptr<StmtNode>>& stmts,
    const std::string& context_name) {
    for (const auto& stmt : stmts) {
        std::visit(
            [this, &context_name](auto& s) {  // NOLINT(readability-function-cognitive-complexity) -- still 38 after
                                              // trait-override extraction; not further in scope here
                using S = std::decay_t<decltype(s)>;
                if constexpr (std::is_same_v<S, SpawnStmt>) {
                    // Handle dotted template references from imports (task 3.2).
                    auto tmpl_dot = s.template_name.rfind('.');
                    if (tmpl_dot != std::string::npos) {
                        validate_archetype_template_ref(s.template_name, s.location, "spawn statement");
                        return;  // field validation deferred — imported template body not available locally
                    }
                    // 5.4: Reject spawn of an entity
                    if (entity_names_.contains(s.template_name)) {
                        errors_.error(s.location,
                                      "'" + s.template_name +
                                          "' is an entity, not a template; use `spawn` only with "
                                          "`template` declarations");
                        return;
                    }
                    // 5.3: Reject spawn of unknown template
                    if (!template_names_.contains(s.template_name)) {
                        errors_.error(s.location, "undefined template '" + s.template_name + "'");
                        return;
                    }
                    // 5.3: Validate override trait blocks
                    auto traits_it = archetype_traits_.find(s.template_name);
                    if (traits_it != archetype_traits_.end() && traits_it->second != nullptr) {
                        // Validate each override trait entry
                        std::vector<const ArchetypeTraitEntry*> override_entries;
                        override_entries.reserve(s.overrides.size());
                        for (const auto& override : s.overrides) {
                            override_entries.push_back(&override);
                        }
                        validate_trait_override_assignments(override_entries,
                                                            "spawn override",
                                                            /*check_self=*/false,
                                                            /*report_unknown_trait=*/true);

                        // 5.3: Check required fields are provided
                        auto req_it = template_required_fields_.find(s.template_name);
                        if (req_it != template_required_fields_.end()) {
                            std::unordered_set<std::string> provided;
                            for (auto& override : s.overrides) {
                                for (auto& assign : override.assignments) {
                                    provided.insert(assign.name);
                                }
                            }
                            for (auto& req : req_it->second) {
                                if (!provided.contains(req)) {
                                    errors_.error(
                                        s.location,
                                        "required field '" + req + "' not set for template '" + s.template_name + "'");
                                }
                            }
                        }
                    }

                    // Hierarchical child overrides at the spawn site (only
                    // meaningful once flattening has registered child trees).
                    if (auto children_it = archetype_children_.find(s.template_name);
                        children_it != archetype_children_.end() && children_it->second != nullptr) {
                        validate_child_override_tree(s.child_overrides,
                                                     *children_it->second,
                                                     "template '" + s.template_name + "'",
                                                     /*allow_self=*/true);
                        validate_child_required_fields(*children_it->second,
                                                       s.child_overrides,
                                                       "spawn of template '" + s.template_name + "'",
                                                       s.location);
                    }
                } else if constexpr (std::is_same_v<S, IfStmt>) {
                    validate_spawn_stmts(s.then_body, context_name);
                    for (const auto& branch : s.else_if_branches) {
                        validate_spawn_stmts(branch.body, context_name);
                    }
                    validate_spawn_stmts(s.else_body, context_name);
                } else if constexpr (std::is_same_v<S, MatchStmt>) {
                    for (const auto& arm : s.arms) {
                        validate_spawn_stmts(arm.body, context_name);
                    }
                }
            },
            stmt->stmt);
    }
}

void SemanticAnalyzer::validate_spawn_expr(const SpawnExpr& spawn, const SourceLocation& location) {
    // Handle dotted template references from imports (task 3.2).
    if (spawn.template_name.rfind('.') != std::string::npos) {
        validate_archetype_template_ref(spawn.template_name, location, "spawn expression");
        return;  // field validation deferred — imported template body not available locally
    }
    if (entity_names_.contains(spawn.template_name)) {
        errors_.error(location,
                      "'" + spawn.template_name +
                          "' is an entity, not a template; use `spawn` only with `template` declarations");
        return;
    }
    if (!template_names_.contains(spawn.template_name)) {
        errors_.error(location, "undefined template '" + spawn.template_name + "'");
        return;
    }

    auto traits_it = archetype_traits_.find(spawn.template_name);
    if (traits_it == archetype_traits_.end() || traits_it->second == nullptr) {
        return;
    }

    std::vector<const ArchetypeTraitEntry*> override_entries;
    override_entries.reserve(spawn.overrides.size());
    for (const auto& override_entry : spawn.overrides) {
        override_entries.push_back(&override_entry);
    }
    std::unordered_set<std::string> provided;
    validate_trait_override_assignments(
        override_entries, "spawn override", /*check_self=*/false, /*report_unknown_trait=*/true, &provided);

    if (auto req_it = template_required_fields_.find(spawn.template_name); req_it != template_required_fields_.end()) {
        for (const auto& req : req_it->second) {
            if (!provided.contains(req)) {
                errors_.error(location,
                              "required field '" + req + "' not set for template '" + spawn.template_name + "'");
            }
        }
    }

    // Hierarchical child overrides at the spawn site. archetype_children_ is
    // populated during flattening, so this only runs in the post-flattening
    // validate_spawn_sites pass (validate_event_usage also reaches here
    // earlier, before child trees exist).
    if (auto children_it = archetype_children_.find(spawn.template_name);
        children_it != archetype_children_.end() && children_it->second != nullptr) {
        validate_child_override_tree(spawn.child_overrides,
                                     *children_it->second,
                                     "template '" + spawn.template_name + "'",
                                     /*allow_self=*/true);
        validate_child_required_fields(
            *children_it->second, spawn.child_overrides, "spawn of template '" + spawn.template_name + "'", location);
    }
}

void SemanticAnalyzer::validate_spawn_exprs(const std::vector<std::unique_ptr<StmtNode>>& stmts,
                                            const std::string& context_name) {
    for (const auto& stmt : stmts) {
        std::visit(
            [this, &context_name](const auto& s) {
                using S = std::decay_t<decltype(s)>;
                if constexpr (std::is_same_v<S, LetStmt>) {
                    if (const auto* spawn = std::get_if<SpawnExpr>(&s.value->expr)) {
                        validate_spawn_expr(*spawn, s.location);
                    }
                } else if constexpr (std::is_same_v<S, ExprStmt>) {
                    if (const auto* spawn = std::get_if<SpawnExpr>(&s.expr->expr)) {
                        validate_spawn_expr(*spawn, s.location);
                    }
                } else if constexpr (std::is_same_v<S, IfStmt>) {
                    validate_spawn_exprs(s.then_body, context_name);
                    for (const auto& branch : s.else_if_branches) {
                        validate_spawn_exprs(branch.body, context_name);
                    }
                    validate_spawn_exprs(s.else_body, context_name);
                } else if constexpr (std::is_same_v<S, MatchStmt>) {
                    for (const auto& arm : s.arms) {
                        validate_spawn_exprs(arm.body, context_name);
                    }
                }
            },
            stmt->stmt);
    }
}

void SemanticAnalyzer::validate_spawn_sites(ProgramNode& program) {
    for (auto& decl : program.declarations) {
        if (auto* rule = std::get_if<RuleNode>(&decl)) {
            for (auto& handler : rule->handlers) {
                validate_spawn_stmts(handler.body, rule->name);
                validate_spawn_exprs(handler.body, rule->name);
            }
        }
    }
}

// ── Task 5.5, 5.6, 5.7: Statement context validation ────────────────────────

void SemanticAnalyzer::validate_context_stmts(  // NOLINT(readability-function-cognitive-complexity) -- still 139 after
                                                // require_optional_entity_id_target extraction; not further in scope
                                                // here
    const std::vector<std::unique_ptr<StmtNode>>& stmts,
    const std::string& context_name,
    bool in_rule_handler) {
    for (const auto& stmt : stmts) {
        std::visit(
            [this, &context_name, in_rule_handler](auto& s) {  // NOLINT(readability-function-cognitive-complexity)
                using S = std::decay_t<decltype(s)>;
                std::unordered_map<std::string, TypeInfo> self_context_locals;
                if (in_rule_handler) {
                    self_context_locals["__self_context"] = make_entity_id_type();
                }
                auto validate_self_expr = [this, in_rule_handler](const ExprNode& expr,
                                                                  const SourceLocation& location) {
                    if (!in_rule_handler && expr_contains_self(expr)) {
                        errors_.error(location, "`self` only allowed inside rule event handlers");
                    }
                };
                if constexpr (std::is_same_v<S, SpawnStmt> || std::is_same_v<S, DestroyStmt> ||
                              std::is_same_v<S, LoadStmt> || std::is_same_v<S, AddTraitStmt> ||
                              std::is_same_v<S, RemoveTraitStmt> || std::is_same_v<S, ProjectTraitStmt> ||
                              std::is_same_v<S, SetTraitStmt>) {
                    if (!in_rule_handler) {
                        // Determine which keyword is used
                        std::string kw;
                        if constexpr (std::is_same_v<S, SpawnStmt>) {
                            kw = "spawn";
                        } else if constexpr (std::is_same_v<S, DestroyStmt>) {
                            kw = "destroy";
                        } else if constexpr (std::is_same_v<S, LoadStmt>) {
                            kw = "load";
                        } else if constexpr (std::is_same_v<S, AddTraitStmt>) {
                            kw = "add";
                        } else if constexpr (std::is_same_v<S, ProjectTraitStmt>) {
                            kw = "project";
                        } else if constexpr (std::is_same_v<S, SetTraitStmt>) {
                            kw = "set";
                        } else {
                            kw = "remove";
                        }
                        errors_.error(s.location, "`" + kw + "` only allowed inside rule event handlers");
                    }
                    // 5.6: For LoadStmt, validate module name is reachable via `use`
                    if constexpr (std::is_same_v<S, LoadStmt>) {
                        if (in_rule_handler && !use_names_.contains(s.module_name)) {
                            // Check prefix match (e.g. use levels allows load levels.level1)
                            bool found = false;
                            for (const auto& use_name : use_names_) {
                                if (s.module_name == use_name || s.module_name.substr(0, use_name.size()) == use_name) {
                                    found = true;
                                    break;
                                }
                            }
                            if (!found) {
                                errors_.error(s.location,
                                              "unknown module '" + s.module_name + "'; add `use " + s.module_name +
                                                  "` to import it");
                            }
                        }
                    }
                    if constexpr (std::is_same_v<S, AddTraitStmt> || std::is_same_v<S, RemoveTraitStmt>) {
                        const std::string& tname = s.trait_name;
                        if (!s.resolved_trait_id.has_value() && !try_resolve_state_ref(tname).has_value()) {
                            const auto prev_errors = errors_.error_count();
                            (void)resolve_trait_ref_to_canonical(tname, s.location);
                            if (errors_.error_count() == prev_errors) {
                                const std::string KW = std::is_same_v<S, AddTraitStmt> ? "add" : "remove";
                                std::string msg      = "undeclared trait '";
                                msg += tname;
                                msg += "' in `";
                                msg += KW;
                                msg += "` statement";
                                errors_.error(s.location, msg);
                            }
                        }
                        if constexpr (std::is_same_v<S, AddTraitStmt>) {
                            require_optional_entity_id_target(s.target_expr,
                                                              s.location,
                                                              "`to` target must be of type `entity_id`",
                                                              {},
                                                              self_context_locals,
                                                              nullptr);
                        } else {
                            require_optional_entity_id_target(s.target_expr,
                                                              s.location,
                                                              "`from` target must be of type `entity_id`",
                                                              {},
                                                              self_context_locals,
                                                              nullptr);
                        }
                    }
                    if constexpr (std::is_same_v<S, ProjectTraitStmt>) {
                        const std::string& tname = s.trait_name;
                        if (!is_trait_declared(tname)) {
                            const auto prev_errors = errors_.error_count();
                            (void)resolve_trait_ref_to_canonical(tname, s.location);
                            if (errors_.error_count() == prev_errors) {
                                errors_.error(s.location, "undeclared trait '" + tname + "' in `project` statement");
                            }
                        }
                        require_optional_entity_id_target(s.target_expr,
                                                          s.location,
                                                          "`project ... to` target must be of type `entity_id`",
                                                          {},
                                                          self_context_locals,
                                                          nullptr);
                        for (const auto& arg : s.args) {
                            validate_self_expr(*arg.value, arg.location);
                        }
                    }
                    if constexpr (std::is_same_v<S, DestroyStmt>) {
                        require_optional_entity_id_target(s.target_expr,
                                                          s.location,
                                                          "`destroy` target must be of type `entity_id`",
                                                          {},
                                                          self_context_locals,
                                                          nullptr);
                    }
                } else if constexpr (std::is_same_v<S, AddRelationStmt> || std::is_same_v<S, RemoveRelationStmt>) {
                    if (!in_rule_handler) {
                        errors_.error(s.location,
                                      std::string("`") + (std::is_same_v<S, AddRelationStmt> ? "add" : "remove") +
                                          "` only allowed inside rule event handlers");
                    }
                } else if constexpr (std::is_same_v<S, ForeachStmt>) {
                    validate_self_expr(*s.iterable, s.location);
                    validate_context_stmts(s.body, context_name, in_rule_handler);
                } else if constexpr (std::is_same_v<S, MatchStmt>) {
                    validate_self_expr(*s.subject, s.location);
                    for (const auto& arm : s.arms) {
                        validate_context_stmts(arm.body, context_name, in_rule_handler);
                    }
                } else if constexpr (std::is_same_v<S, IfStmt>) {
                    validate_context_stmts(s.then_body, context_name, in_rule_handler);
                    for (const auto& branch : s.else_if_branches) {
                        validate_context_stmts(branch.body, context_name, in_rule_handler);
                    }
                    validate_context_stmts(s.else_body, context_name, in_rule_handler);
                } else if constexpr (std::is_same_v<S, LetStmt> || std::is_same_v<S, VarAssign>) {
                    validate_self_expr(*s.value, s.location);
                } else if constexpr (std::is_same_v<S, ReturnStmt>) {
                    if (s.value.has_value()) {
                        validate_self_expr(**s.value, s.location);
                    }
                } else if constexpr (std::is_same_v<S, ExprStmt>) {
                    validate_self_expr(*s.expr, s.location);
                }
            },
            stmt->stmt);
    }
}

void SemanticAnalyzer::validate_stmt_contexts(ProgramNode& program) {
    for (auto& decl : program.declarations) {
        std::visit(
            [this](auto& node) {
                using T = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<T, FuncNode>) {
                    // func bodies must not contain spawn/destroy/load/add/remove
                    validate_context_stmts(node.body, node.name, false);
                } else if constexpr (std::is_same_v<T, RuleNode>) {
                    // Rule handlers: these statements are valid
                    for (auto& handler : node.handlers) {
                        validate_context_stmts(handler.body, node.name, true);
                    }
                }
            },
            decl);
    }
}

// ── Task 5.9: Validate exclude clause trait names ────────────────────────────
// (called as part of validate_rule_filters — integrated inline above)
// Note: exclude clause validation is done here as a separate pass for clarity.

// ── Task 11.12: Check no field access in no-filter rule bodies ───────────────

void SemanticAnalyzer::check_no_field_access(const std::vector<std::unique_ptr<StmtNode>>& stmts,
                                             const std::string& rule_name,
                                             std::unordered_set<std::string> locals) {
    for (const auto& stmt : stmts) {
        std::visit(
            [this, &rule_name, &locals](const auto& s) {
                using S = std::decay_t<decltype(s)>;
                if constexpr (std::is_same_v<S, LetStmt>) {
                    locals.insert(s.name);
                } else if constexpr (std::is_same_v<S, VarAssign>) {
                    // Bare names are locals; validate_event_stmts reports undeclared ones.
                    // Named writes, including failed ones already reported, are not self field access.
                    if (s.path.empty() || s.target != nullptr || locals.contains(s.name) ||
                        entity_names_.contains(s.name) || imports_.modules.contains(s.name)) {
                        return;
                    }
                    errors_.error(s.location,
                                  "trait field '" + s.name + "' is not accessible in rule '" + rule_name +
                                      "': no filter clause declares this trait");
                } else if constexpr (std::is_same_v<S, IfStmt>) {
                    check_no_field_access(s.then_body, rule_name, locals);
                    for (const auto& branch : s.else_if_branches) {
                        check_no_field_access(branch.body, rule_name, locals);
                    }
                    check_no_field_access(s.else_body, rule_name, locals);
                }
                // emit, spawn, destroy, load, add, remove, return, expr: all allowed
            },
            stmt->stmt);
    }
}

void SemanticAnalyzer::validate_trait_modifier_rules(ProgramNode& program) {
    for (auto& decl : program.declarations) {
        std::visit(
            [this](auto& node) {
                using T = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<T, RuleNode> || std::is_same_v<T, ExternRuleNode>) {
                    if (!node.exclude.entries.empty() || !node.exclude.trait_names.empty()) {
                        validate_exclude_clause(node);
                    }
                }
            },
            decl);
    }
}

void SemanticAnalyzer::validate_exclude_clause(const auto& node) {
    if (!node.exclude.entries.empty()) {
        for (auto& entry : node.exclude.entries) {
            if (!try_resolve_trait_or_slot_ref(entry.qualified_name).has_value()) {
                const auto prev_errors = errors_.error_count();
                (void)resolve_trait_ref_to_canonical(entry.qualified_name, entry.location);
                if (errors_.error_count() == prev_errors) {
                    errors_.error(entry.location, "undeclared trait '" + entry.qualified_name + "' in exclude clause");
                }
            }
        }
    } else {
        for (auto& trait_name : node.exclude.trait_names) {
            if (!try_resolve_trait_or_slot_ref(trait_name).has_value()) {
                const auto prev_errors = errors_.error_count();
                (void)resolve_trait_ref_to_canonical(trait_name, node.exclude.location);
                if (errors_.error_count() == prev_errors) {
                    errors_.error(node.exclude.location, "undeclared trait '" + trait_name + "' in exclude clause");
                }
            }
        }
    }
}

// ── Phase 5a: after: clause validation and cycle detection ─────────────────

void SemanticAnalyzer::validate_group_declarations(ProgramNode& program) {
    for (auto& decl : program.declarations) {
        auto* group = std::get_if<GroupNode>(&decl);
        if (group == nullptr || !group->phase.has_value() || !group->resolved_group_id.has_value()) {
            continue;
        }
        const auto& spelling = group->phase->spelling;
        const auto phase     = try_resolve_phase_ref_to_symbol(spelling);
        if (!phase.has_value()) {
            errors_.error(group->phase->location,
                          resolve_name(dotted_segments(spelling)).has_value()
                              ? "'" + spelling + "' is not a phase"
                              : "unknown phase '" + spelling + "' in group '" + group->name + "'");
            continue;
        }
        result_.execution_graph.group_declarations.push_back(GroupDeclaration{
            .group = *group->resolved_group_id, .phase = *phase, .is_pub = group->is_pub, .location = group->location});
    }
    // A second pass, so an after: entry may name a group declared later.
    for (auto& decl : program.declarations) {
        const auto* group = std::get_if<GroupNode>(&decl);
        if (group != nullptr && !group->after_groups.empty() && group->resolved_group_id.has_value()) {
            resolve_group_after(*group);
        }
    }
}

void SemanticAnalyzer::resolve_group_after(const GroupNode& group) {
    auto& declarations = result_.execution_graph.group_declarations;
    const auto self    = std::ranges::find(declarations, *group.resolved_group_id, &GroupDeclaration::group);
    if (self == declarations.end()) {
        return;
    }
    const auto self_phase = self->phase;
    std::vector<SymbolId> after_groups;
    for (const auto& ref : group.after_groups) {
        const auto target = resolve_group_membership_ref(ref, group.location);
        if (!target.has_value()) {
            continue;
        }
        if (*target == *group.resolved_group_id) {
            errors_.error(group.location, "group '" + group.name + "' cannot list itself in after:");
            continue;
        }
        const auto* declaration = find_group_declaration(*target);
        if (declaration != nullptr && declaration->phase != self_phase) {
            errors_.error(group.location,
                          "group '" + group.name + "' in phase '" + self_phase.local_name +
                              "' cannot follow group '" + ref + "' in phase '" + declaration->phase.local_name + "'");
            continue;
        }
        if (std::ranges::find(after_groups, *target) == after_groups.end()) {
            after_groups.push_back(*target);
        }
    }
    self->after_groups = std::move(after_groups);
}

const GroupDeclaration* SemanticAnalyzer::find_group_declaration(const SymbolId& group) const {
    if (group.module == current_module_id_) {
        const auto& local = result_.execution_graph.group_declarations;
        const auto found =
            std::ranges::find_if(local, [&](const auto& declaration) { return declaration.group == group; });
        return found == local.end() ? nullptr : &*found;
    }
    for (const auto& [_, syms] : imports_.modules) {
        if (syms.module_name != group.module.name) {
            continue;
        }
        if (const auto found = syms.groups.find(group.local_name); found != syms.groups.end()) {
            return &found->second;
        }
    }
    return nullptr;
}

bool SemanticAnalyzer::report_private_group(const std::string& ref, const SourceLocation& loc) {
    const auto dot = ref.rfind('.');
    if (dot == std::string::npos) {
        return false;
    }
    const auto qualifier = ref.substr(0, dot);
    const auto local     = ref.substr(dot + 1);
    const auto* module   = find_imported_module(qualifier);
    if (module == nullptr) {
        return false;
    }
    const auto group = module->groups.find(local);
    if (group == module->groups.end() || group->second.is_pub) {
        return false;
    }
    errors_.error(loc, "group '" + local + "' is not public in module '" + qualifier + "'");
    return true;
}

std::optional<SymbolId> SemanticAnalyzer::resolve_ordering_ref(const std::string& ref,
                                                               const SourceLocation& loc,
                                                               const char* clause) {
    if (auto target = try_resolve_ref_of_kind(ref, {SymbolKind::Rule, SymbolKind::Group})) {
        return target;
    }
    if (auto other = resolve_name(dotted_segments(ref)); other.has_value() && other->member_segments.empty()) {
        errors_.error(loc, "'" + ref + "' is not a rule or group");
        return std::nullopt;
    }
    if (report_private_group(ref, loc)) {
        return std::nullopt;
    }
    const auto previous_errors = errors_.error_count();
    (void)resolve_rule_after_ref(ref, loc, clause);
    if (errors_.error_count() == previous_errors) {
        errors_.error(loc, "unknown rule '" + ref + "' in " + clause + " clause");
    }
    return std::nullopt;
}

std::optional<SymbolId> SemanticAnalyzer::resolve_group_membership_ref(const std::string& ref,
                                                                       const SourceLocation& loc) {
    if (auto group = try_resolve_ref_of_kind(ref, {SymbolKind::Group})) {
        return group;
    }
    if (resolve_name(dotted_segments(ref)).has_value()) {
        errors_.error(loc, "'" + ref + "' is not a group");
    } else if (!report_private_group(ref, loc)) {
        errors_.error(loc, "unknown group '" + ref + "'");
    }
    return std::nullopt;
}

bool SemanticAnalyzer::report_missing_group_phase_handler(const RuleOrderingSubject& subject,
                                                          const SymbolId& group,
                                                          const std::string& spelling,
                                                          const char* verb) {
    const auto* declaration = find_group_declaration(group);
    if (declaration == nullptr ||
        std::ranges::find(subject.handled_phases, declaration->phase) != subject.handled_phases.end()) {
        return false;
    }
    errors_.error(subject.location,
                  "rule '" + subject.name + "' " + verb + " group '" + spelling + "' but has no handler for phase '" +
                      declaration->phase.local_name + "'");
    return true;
}

std::optional<SymbolId> SemanticAnalyzer::resolve_rule_group_membership(const RuleOrderingSubject& subject,
                                                                        const std::string& ref) {
    auto group = resolve_group_membership_ref(ref, subject.location);
    if (!group.has_value()) {
        return std::nullopt;
    }
    if (report_missing_group_phase_handler(subject, *group, ref, "joins")) {
        return std::nullopt;
    }
    return group;
}

void SemanticAnalyzer::resolve_ordering_clause(const RuleOrderingSubject& subject,
                                               const std::vector<std::string>& refs,
                                               const char* clause,
                                               std::vector<SymbolId>& rules,
                                               std::vector<SymbolId>& groups) {
    for (const auto& ref : refs) {
        const auto target = resolve_ordering_ref(ref, subject.location, clause);
        if (!target.has_value()) {
            continue;
        }
        const bool is_rule = target->kind == SymbolKind::Rule;
        if (is_rule && *target == subject.rule) {
            errors_.error(subject.location, "rule '" + subject.name + "' cannot list itself in " + clause + ":");
            continue;
        }
        if (!is_rule && subject.group == target) {
            errors_.error(subject.location,
                          "rule '" + subject.name + "' cannot order against its own group '" + ref + "'");
            continue;
        }
        if (!is_rule && report_missing_group_phase_handler(subject, *target, ref, "orders against")) {
            continue;
        }
        auto& resolved = is_rule ? rules : groups;
        if (std::ranges::find(resolved, *target) == resolved.end()) {
            resolved.push_back(*target);
        }
    }
}

template <typename Rule>
void SemanticAnalyzer::resolve_rule_ordering(Rule& rule) {
    rule.resolved_after_rule_ids.clear();
    rule.resolved_ordering = {};
    if (!rule.resolved_rule_id.has_value()) {
        return;
    }
    RuleOrderingSubject subject{.name           = rule.name,
                                .rule           = *rule.resolved_rule_id,
                                .location       = rule.location,
                                .group          = {},
                                .handled_phases = {}};
    for (const auto& handler : rule.handlers) {
        if (handler.resolved_trigger.has_value() && handler.resolved_trigger->kind == HandlerTriggerKind::Phase) {
            subject.handled_phases.push_back(handler.resolved_trigger->symbol);
        }
    }
    if constexpr (std::is_same_v<Rule, RuleNode>) {
        if (is_drawing_rule(rule)) {
            subject.handled_phases.push_back(drawing_rule_trigger().symbol);
        }
    }
    if (rule.group_ref.has_value()) {
        subject.group                = resolve_rule_group_membership(subject, *rule.group_ref);
        rule.resolved_ordering.group = subject.group;
    }
    resolve_ordering_clause(
        subject, rule.after_rules, "after", rule.resolved_after_rule_ids, rule.resolved_ordering.after_groups);
    resolve_ordering_clause(subject,
                            rule.before_rules,
                            "before",
                            rule.resolved_ordering.before_rules,
                            rule.resolved_ordering.before_groups);
}

void SemanticAnalyzer::push_explicit_edge(const HandlerIdentity& before,
                                          const HandlerIdentity& after,
                                          ScheduleEdgeKind kind) {
    auto& edges = result_.execution_graph.schedule_edges;
    if (std::ranges::none_of(edges, [&](const auto& edge) {
            return edge.before == before && edge.after == after && edge.kind == kind;
        })) {
        edges.push_back(ScheduleEdge{
            .before = before, .after = after, .kind = kind, .orientation = ScheduleEdgeOrientation::Explicit});
    }
}

// Expands rule-level after:/before: into same-trigger handler edges. The local
// handler may be either endpoint; an imported counterpart is kept for the
// linker, while a local rule without a matching handler gives no edge.
void SemanticAnalyzer::add_rule_level_edges(const SymbolId& rule,
                                            const std::vector<SymbolId>& after_rules,
                                            const std::vector<SymbolId>& before_rules,
                                            const std::unordered_set<SymbolId>& local_rule_ids) {
    auto& handlers             = result_.execution_graph.handlers;
    const auto has_counterpart = [&](const HandlerIdentity& counterpart) {
        return !local_rule_ids.contains(counterpart.rule) ||
               std::ranges::any_of(handlers, [&](const auto& node) { return node.identity == counterpart; });
    };
    for (auto& local : handlers) {
        if (local.identity.rule != rule) {
            continue;
        }
        for (const auto& predecessor_rule : after_rules) {
            const HandlerIdentity predecessor{.rule = predecessor_rule, .trigger = local.identity.trigger};
            if (!has_counterpart(predecessor)) {
                continue;
            }
            if (std::ranges::find(local.explicit_after, predecessor) == local.explicit_after.end()) {
                local.explicit_after.push_back(predecessor);
            }
            push_explicit_edge(predecessor, local.identity, ScheduleEdgeKind::ExplicitRule);
        }
        for (const auto& successor_rule : before_rules) {
            const HandlerIdentity successor{.rule = successor_rule, .trigger = local.identity.trigger};
            if (has_counterpart(successor)) {
                push_explicit_edge(local.identity, successor, ScheduleEdgeKind::ExplicitRule);
            }
        }
    }
}

void SemanticAnalyzer::record_rule_group_facts(const SymbolId& rule,
                                               const ResolvedRuleOrdering& ordering,
                                               const SourceLocation& location) {
    auto& graph                    = result_.execution_graph;
    const auto handler_in_phase_of = [&](const SymbolId& group) -> HandlerNode* {
        const auto* declaration = find_group_declaration(group);
        if (declaration == nullptr) {
            return nullptr;
        }
        const HandlerIdentity identity{
            .rule    = rule,
            .trigger = ResolvedHandlerTrigger{.kind = HandlerTriggerKind::Phase, .symbol = declaration->phase}};
        const auto found =
            std::ranges::find_if(graph.handlers, [&](const auto& node) { return node.identity == identity; });
        return found == graph.handlers.end() ? nullptr : &*found;
    };
    if (ordering.group.has_value()) {
        if (auto* member = handler_in_phase_of(*ordering.group); member != nullptr) {
            member->group = ordering.group;
        }
    }
    const auto record = [&](const std::vector<SymbolId>& groups, GroupOrderingDirection direction) {
        for (const auto& group : groups) {
            if (const auto* handler = handler_in_phase_of(group); handler != nullptr) {
                graph.group_orderings.push_back(GroupOrdering{
                    .handler = handler->identity, .group = group, .direction = direction, .location = location});
            }
        }
    };
    record(ordering.after_groups, GroupOrderingDirection::After);
    record(ordering.before_groups, GroupOrderingDirection::Before);
}

struct SemanticAnalyzer::HandlerOrderingResolver {
    SemanticAnalyzer* analyzer = nullptr;
    std::reference_wrapper<const std::unordered_set<std::string>> local_rule_names;
    std::reference_wrapper<const std::unordered_set<SymbolId>> local_rule_ids;
    std::reference_wrapper<const std::unordered_map<HandlerIdentity, HandlerNode*, HandlerIdentityHash>> nodes;

    void add_edge(HandlerNode& dependent, const HandlerIdentity& predecessor, const SourceLocation& location) const {
        if (predecessor == dependent.identity) {
            analyzer->errors_.error(location,
                                    "handler '" + dependent.identity.canonical_id() + "' cannot list itself in after:");
            return;
        }
        if (local_rule_ids.get().contains(predecessor.rule) && !nodes.get().contains(predecessor)) {
            analyzer->errors_.error(location, "unknown handler '" + predecessor.canonical_id() + "' in after: clause");
            return;
        }
        if (std::ranges::find(dependent.explicit_after, predecessor) == dependent.explicit_after.end()) {
            dependent.explicit_after.push_back(predecessor);
        }
        analyzer->push_explicit_edge(predecessor, dependent.identity, ScheduleEdgeKind::ExplicitHandler);
    }

    void resolve_reference(HandlerNode& dependent, const HandlerReferenceNode& reference) const {
        auto predecessor_rule = analyzer->resolve_rule_after_ref_to_symbol(
            reference.rule.spelling, reference.rule.location, local_rule_names);
        if (!predecessor_rule.has_value()) {
            const auto previous_errors = analyzer->errors_.error_count();
            (void)analyzer->resolve_rule_after_ref(reference.rule.spelling, reference.rule.location, "after");
            if (analyzer->errors_.error_count() == previous_errors) {
                analyzer->errors_.error(reference.rule.location,
                                        "unknown rule '" + reference.rule.spelling + "' in handler after: clause");
            }
            return;
        }
        const auto predecessor_trigger = analyzer->try_resolve_handler_trigger(reference.trigger.spelling);
        if (!predecessor_trigger.has_value()) {
            analyzer->errors_.error(
                reference.trigger.location,
                "unknown handler trigger '" + reference.trigger.spelling + "' in handler after: clause");
            return;
        }
        if (*predecessor_trigger != dependent.identity.trigger) {
            analyzer->errors_.error(reference.location,
                                    "handler dependency '" + reference.spelling() + "' is not eligible for '" +
                                        dependent.identity.canonical_id() + "': resolved triggers differ");
            return;
        }
        add_edge(
            dependent, HandlerIdentity{.rule = *predecessor_rule, .trigger = *predecessor_trigger}, reference.location);
    }

    template <typename Rule>
    void expand_rule(Rule& rule) {
        if (!rule.resolved_rule_id.has_value()) {
            return;
        }

        analyzer->add_rule_level_edges(
            *rule.resolved_rule_id, rule.resolved_after_rule_ids, rule.resolved_ordering.before_rules, local_rule_ids);
        analyzer->record_rule_group_facts(*rule.resolved_rule_id, rule.resolved_ordering, rule.location);

        for (std::size_t handler_index = 0; handler_index < rule.handlers.size(); ++handler_index) {
            const auto& handler = rule.handlers[handler_index];
            if (!handler.resolved_trigger.has_value()) {
                continue;
            }
            const HandlerIdentity dependent_identity{.rule    = *rule.resolved_rule_id,
                                                     .trigger = *handler.resolved_trigger};
            const auto dependent_it = nodes.get().find(dependent_identity);
            if (dependent_it == nodes.get().end() ||
                dependent_it->second->declaration_order.handler_index != handler_index) {
                continue;
            }
            auto& dependent = *dependent_it->second;
            for (const auto& reference : handler.after_handlers) {
                resolve_reference(dependent, reference);
            }
        }
    }
};

void SemanticAnalyzer::validate_after_clauses(ProgramNode& program) {
    std::unordered_set<std::string> local_rule_names;
    std::unordered_set<SymbolId> local_rule_ids;
    for (auto& decl : program.declarations) {
        if (auto* rule = std::get_if<RuleNode>(&decl)) {
            local_rule_names.insert(rule->name);
            if (rule->resolved_rule_id.has_value()) {
                local_rule_ids.insert(*rule->resolved_rule_id);
            }
        }
        if (auto* rule = std::get_if<ExternRuleNode>(&decl)) {
            local_rule_names.insert(rule->name);
            if (rule->resolved_rule_id.has_value()) {
                local_rule_ids.insert(*rule->resolved_rule_id);
            }
        }
    }

    std::unordered_map<std::string, std::vector<std::string>> after_resolved;
    for (auto& decl : program.declarations) {
        const auto resolve = [&](auto& rule) {
            resolve_rule_ordering(rule);
            auto& predecessors = after_resolved[rule.name];
            std::ranges::transform(rule.resolved_after_rule_ids,
                                   std::back_inserter(predecessors),
                                   [](const SymbolId& predecessor) { return make_canonical_id(predecessor); });
        };
        if (auto* rule = std::get_if<RuleNode>(&decl)) {
            resolve(*rule);
        } else if (auto* extern_rule = std::get_if<ExternRuleNode>(&decl)) {
            resolve(*extern_rule);
        }
    }

    // Preserve the compatibility dependency view while the handler graph is
    // the authoritative representation of executable ordering.
    for (auto& dep : result_.dependency_graph) {
        if (const auto found = after_resolved.find(dep.rule_name); found != after_resolved.end()) {
            dep.after_rules = found->second;
        }
    }

    std::unordered_map<HandlerIdentity, HandlerNode*, HandlerIdentityHash> nodes;
    for (auto& node : result_.execution_graph.handlers) {
        nodes.emplace(node.identity, &node);
    }

    HandlerOrderingResolver resolver{
        .analyzer = this, .local_rule_names = local_rule_names, .local_rule_ids = local_rule_ids, .nodes = nodes};
    for (auto& declaration : program.declarations) {
        if (auto* rule = std::get_if<RuleNode>(&declaration)) {
            resolver.expand_rule(*rule);
        } else if (auto* external = std::get_if<ExternRuleNode>(&declaration)) {
            resolver.expand_rule(*external);
        }
    }

    // Conflict-edge detection, handler-cycle checking, and per-activation
    // topological leveling are computed by the shared scheduling core, which
    // also performs the phase-barrier/event-flow construction that
    // build_dependency_graph used to do inline (see execution_graph_scheduler.hpp).
    expand_group_orderings(result_.execution_graph);
    derive_link_losses(result_.execution_graph.handlers, result_.traits);
    // A module that imports others is linked later, and the link decides what its own archetypes can't.
    const auto reachability =
        imports_.modules.empty() ? std::optional(reachable_trait_sets(result_)) : std::optional<ReachabilityFacts>{};
    (void)compute_handler_schedule(result_.execution_graph,
                                   template_trait_lookup(result_.persistence),
                                   single_trait_facts(result_),
                                   reachability.has_value() ? find_commit_checks(result_) : CommitChecks{},
                                   reachability.has_value() ? &*reachability : nullptr,
                                   errors_);
    validate_lifecycle_trigger_traits(result_.execution_graph, errors_);
}

}  // namespace cactus
