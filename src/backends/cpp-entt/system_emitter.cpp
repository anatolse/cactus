#include "backends/cpp-entt/system_emitter.hpp"
#include "common/ast_expressions.hpp"
#include "common/codegen_error.hpp"

#include "frontend/hierarchy_forest.hpp"
#include "frontend/projection_fusion.hpp"
#include "frontend/symbol_identity.hpp"
#include "frontend/trait_writers.hpp"

#include "backends/cpp-entt/accumulation_plan.hpp"
#include "backends/cpp-entt/clamped_fields.hpp"
#include "backends/cpp-entt/cell_codegen.hpp"
#include "backends/cpp-entt/contract_audit_emitter.hpp"
#include "backends/cpp-entt/persistence_emitter.hpp"
#include "backends/cpp-entt/index_cell_size.hpp"
#include "backends/cpp-entt/keep_slots.hpp"
#include "backends/cpp-entt/pass_plan.hpp"
#include "backends/cpp-entt/range_checks.hpp"
#include "backends/cpp-entt/rule_trace_emitter.hpp"
#include "backends/cpp-entt/type_utils.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <format>
#include <functional>
#include <iterator>
#include <map>
#include <numeric>
#include <optional>
#include <ranges>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace cactus {

namespace {

bool symbol_is(const SymbolId& symbol, SymbolKind kind, std::string_view module_name, std::string_view local_name) {
    return symbol.kind == kind && symbol.module.name == module_name && symbol.local_name == local_name;
}

bool symbol_is(const std::optional<SymbolId>& symbol,
               SymbolKind kind,
               std::string_view module_name,
               std::string_view local_name) {
    return symbol.has_value() && symbol_is(*symbol, kind, module_name, local_name);
}

std::string stdlib_runtime_prefix(const SymbolId& func_id) {
    if (func_id.kind != SymbolKind::Func) {
        return {};
    }
    const std::string& module_name = func_id.module.name;
    if (symbol_is(func_id, SymbolKind::Func, "std.core", "older")) {
        return "cactus::runtime::entt_backend";
    }
    if (module_name == "std.math") {
        return "cactus::runtime::stdlib::math";
    }
    if (module_name == "std.math.vec2") {
        return "cactus::runtime::stdlib::math::vec2";
    }
    if (module_name == "std.math.vec3") {
        return "cactus::runtime::stdlib::math::vec3";
    }
    if (module_name == "std.math.quat") {
        return "cactus::runtime::stdlib::math::quat";
    }
    if (module_name == "std.input") {
        return "cactus::runtime::entt_backend";
    }
    if (module_name == "std.physics.flat") {
        return "::";
    }
    if (module_name == "std.editor") {
        return "cactus::runtime::entt_backend";
    }
    if (module_name == "std.camera.flat") {
        return "cactus::runtime::entt_backend";
    }
    if (module_name == "std.transform.flat") {
        return "cactus::runtime::entt_backend";
    }
    if (module_name == "std.transform.volume") {
        return "cactus::runtime::entt_backend";
    }
    if (module_name == "std.random") {
        return "cactus::runtime::stdlib::random";
    }
    if (module_name == "std.render.models") {
        return "cactus::runtime::entt_backend";
    }
    if (module_name == "std.pointer") {
        return "cactus::runtime::entt_backend";
    }
    if (module_name == "std.app") {
        return "cactus::runtime::entt_backend";
    }
    return {};
}

// Per-function codegen metadata for a stdlib call: the runtime symbol to call
// (defaults to the DSL name when unset) and whether the call needs `registry`
// injected as its first C++ argument. Both facts live on the same entry so
// adding a new stdlib function only means touching one place, not two
// separately-maintained tables that can silently drift out of sync.
struct StdlibFuncInfo {
    std::string runtime_name;
    bool needs_registry = false;
};
using FuncRenameMap = std::unordered_map<std::string, StdlibFuncInfo>;
const std::unordered_map<std::string, FuncRenameMap>& runtime_func_names() {
    static const std::unordered_map<std::string, FuncRenameMap> value = {
        {"std.core", {{"older", {.runtime_name = "older", .needs_registry = true}}}},
        {"std.render.models",
         {{"animation_count", {.runtime_name = "model_animation_count"}},
          {"animation_name", {.runtime_name = "model_animation_name"}},
          {"bounds_size", {.runtime_name = "model_bounds_size"}},
          {"bounds_center", {.runtime_name = "model_bounds_center"}}}},
        {"std.editor",
         {{"spawn_template", {.runtime_name = "spawn_template", .needs_registry = true}}}},
        {"std.input", {{"consume", {.runtime_name = "consume_input_button"}}}},
        {"std.camera.flat",
         {{"screen_to_world", {.runtime_name = "screen_to_world_2d"}},
          {"screen_delta_to_world", {.runtime_name = "screen_delta_to_world_2d"}}}},
        {"std.transform.flat",
         {{"world_position", {.runtime_name = "entity_position_2d", .needs_registry = true}}}},
        {"std.transform.volume",
         {{"world_position", {.runtime_name = "entity_position_3d", .needs_registry = true}}}},
        {"std.pointer", {{"top_target", {.runtime_name = "pointer_top_target", .needs_registry = true}}}},
    };
    return value;
}

// std.ui mixes a handful of backend-owned metric facts (window_size/text_size/
// texture_size — platform state per design.md decision #10) with ordinary
// authored `func` helpers (nonnegative, max_size, ...) in the same module, so
// it cannot use the blanket per-module prefix above: that would route every
// authored helper call through a nonexistent cactus::runtime::entt_backend
// symbol of the same name. Name the three metric facts explicitly instead.
const std::unordered_map<std::string, std::string>& ui_metric_func_names() {
    static const std::unordered_map<std::string, std::string> value = {
        {"window_size", "ui_window_size"},
        {"text_size", "ui_text_size"},
        {"texture_size", "ui_texture_size"},
    };
    return value;
}

bool is_stdlib_ui_metric_func(const SymbolId& func_id) {
    return func_id.kind == SymbolKind::Func && func_id.module.name == "std.ui" &&
           ui_metric_func_names().contains(func_id.local_name);
}

std::string stdlib_ui_metric_func_call(const SymbolId& func_id,
                                       const std::vector<std::unique_ptr<ExprNode>>& args,
                                       const auto& emit_arg) {
    std::string result = "cactus::runtime::entt_backend::" + ui_metric_func_names().at(func_id.local_name) + "(";
    for (size_t i = 0; i < args.size(); ++i) {
        if (i > 0) {
            result += ", ";
        }
        result += emit_arg(*args[i]);
    }
    result += ")";
    return result;
}

std::string stdlib_runtime_func_name(const std::string& module_name, const std::string& func_name) {
    const auto module_it = runtime_func_names().find(module_name);
    if (module_it != runtime_func_names().end()) {
        const auto func_it = module_it->second.find(func_name);
        if (func_it != module_it->second.end()) {
            return func_it->second.runtime_name;
        }
    }
    return func_name;
}

bool is_stdlib_physics_flat_query(const std::string& func_name) {
    return func_name == "query_cast_nearest" || func_name == "query_overlap_deepest" ||
           func_name == "query_overlap_all";
}

bool is_stdlib_physics_flat_query(const SymbolId& func_id) {
    return symbol_is(func_id, SymbolKind::Func, "std.physics.flat", func_id.local_name) &&
           is_stdlib_physics_flat_query(func_id.local_name);
}

std::string stdlib_physics_flat_query_call(const std::string& func_name,
                                           const std::vector<std::unique_ptr<ExprNode>>& args,
                                           const auto& emit_arg) {
    std::string result = "cactus_" + func_name + "(registry";
    for (const auto& arg : args) {
        result += ", ";
        result += emit_arg(*arg);
    }
    result += ")";
    return result;
}

// Returns "prefix::runtime_name" for a resolved stdlib function identity, or empty if not applicable.
std::string stdlib_runtime_call_name(const SymbolId& func_id) {
    if (func_id.kind != SymbolKind::Func) {
        return {};
    }
    if (is_stdlib_physics_flat_query(func_id)) {
        return {};
    }
    const std::string prefix = stdlib_runtime_prefix(func_id);
    if (prefix.empty()) {
        return {};
    }
    const std::string runtime_name = stdlib_runtime_func_name(func_id.module.name, func_id.local_name);
    std::string result;
    result.reserve(prefix.size() + runtime_name.size() + 2U);
    result.append(prefix).append("::").append(runtime_name);
    return result;
}

bool stdlib_call_needs_registry(const SymbolId& func_id) {
    if (func_id.kind != SymbolKind::Func) {
        return false;
    }
    const auto module_it = runtime_func_names().find(func_id.module.name);
    if (module_it == runtime_func_names().end()) {
        return false;
    }
    const auto func_it = module_it->second.find(func_id.local_name);
    return func_it != module_it->second.end() && func_it->second.needs_registry;
}

std::string lower_resolved_stdlib_call(const SymbolId& func_id,
                                       const std::vector<std::unique_ptr<ExprNode>>& args,
                                       const auto& emit_arg) {
    if (symbol_is(func_id, SymbolKind::Func, "std.text", "format")) {
        std::string result = "std::format(";
        for (size_t i = 0; i < args.size(); ++i) {
            if (i > 0) {
                result += ", ";
            }
            result += emit_arg(*args[i]);
        }
        return result + ")";
    }
    if (is_stdlib_physics_flat_query(func_id)) {
        return stdlib_physics_flat_query_call(func_id.local_name, args, emit_arg);
    }
    if (is_stdlib_ui_metric_func(func_id)) {
        return stdlib_ui_metric_func_call(func_id, args, emit_arg);
    }
    const std::string runtime_name = stdlib_runtime_call_name(func_id);
    if (runtime_name.empty()) {
        return {};
    }
    const bool needs_registry = stdlib_call_needs_registry(func_id);
    std::string result        = runtime_name + "(";
    if (needs_registry) {
        result += "registry";
    }
    for (size_t i = 0; i < args.size(); ++i) {
        if (i > 0 || needs_registry) {
            result += ", ";
        }
        result += emit_arg(*args[i]);
    }
    result += ")";
    return result;
}

std::string snake_case(const std::string& value) {
    std::string result;
    for (const char ch : value) {
        if (std::isupper(static_cast<unsigned char>(ch)) != 0) {
            if (!result.empty() && result.back() != '_') {
                result += '_';
            }
            result += static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        } else {
            result += ch;
        }
    }
    return result;
}

const std::string& template_creation_module(const SymbolId& template_id, const DecoratedProgram& program) {
    const bool is_local = program.pub_templates.contains(template_id.local_name) ||
                          program.non_pub_templates.contains(template_id.local_name);
    return is_local ? program.module_name : template_id.module.name;
}

std::string template_create_ref(const SymbolId& template_id, const DecoratedProgram& program) {
    return archetype_create_function_name(template_creation_module(template_id, program), template_id.local_name).ref();
}

std::string template_create_at_ref(const SymbolId& template_id, const DecoratedProgram& program) {
    return archetype_create_at_function_name(template_creation_module(template_id, program), template_id.local_name)
        .ref();
}

std::string event_cpp_type(const std::string& event_name, const DecoratedProgram& program) {
    if (program.ast != nullptr) {
        for (const auto& decl : program.ast->declarations) {
            if (const auto* ev = std::get_if<EventNode>(&decl)) {
                if (ev->name == event_name) {
                    const std::string& mod = ev->module_name.empty() ? program.module_name : ev->module_name;
                    return cpp_type_ref(SymbolKind::Event, mod, event_name);
                }
            }
        }
    }
    return cpp_type_ref(SymbolKind::Event, program.module_name, event_name);
}

std::string event_cpp_type(const SymbolId& event_id, const DecoratedProgram& program) {
    if (program.ast != nullptr) {
        for (const auto& decl : program.ast->declarations) {
            if (const auto* event = std::get_if<EventNode>(&decl);
                event != nullptr && event->resolved_event_id.has_value() && *event->resolved_event_id == event_id) {
                const auto& module = event->module_name.empty() ? program.module_name : event->module_name;
                return cpp_type_ref(SymbolKind::Event, module, event->name);
            }
        }
    }

    const auto canonical = make_canonical_id(event_id);
    for (const auto& [_, event] : program.events) {
        if ((event.symbol_id.has_value() && *event.symbol_id == event_id) || event.canonical_id == canonical) {
            return cpp_type_ref(SymbolKind::Event, event.module_name, event.name);
        }
    }
    return event_cpp_type_name(event_id);
}

std::string handler_trigger_cpp_type(const EventHandlerNode& handler, const DecoratedProgram& program) {
    if (handler.resolved_trigger.has_value() && handler.resolved_trigger->kind == HandlerTriggerKind::Phase) {
        return cpp_type_ref(handler.resolved_trigger->symbol);
    }
    if (!handler.resolved_trigger.has_value()) {
        return event_cpp_type(handler.event_name, program);
    }
    if (auto lifecycle = EnttCodegenUtils::lifecycle_occurrence_cpp_type(*handler.resolved_trigger, program)) {
        return *lifecycle;
    }
    return event_cpp_type(handler.resolved_trigger->symbol, program);
}

// A lifecycle trigger's alias names the trait (or its snapshot), never the occurrence itself.
std::string handler_trigger_binding(const EventHandlerNode& handler) {
    if (handler.has_lifecycle_trigger()) {
        return "cactus_trigger";
    }
    // A dotted trigger has no single-identifier spelling of its own.
    if (handler.alias.has_value() || handler.event_name.contains('.')) {
        return handler.alias.value_or("cactus_trigger");
    }
    return snake_case(handler.event_name);
}

// Scoped, not a parameter: rewrite_expr's recursive calls pass only partial context.
struct HandlerTriggerSpelling {
    std::string spelling;  // as written after `on`, e.g. "Turn" or "combat.Hit"
    std::string binding;   // the handler's payload parameter
};

// The value an enclosing ActiveScope<T> points at, or null.
template <typename T>
T*& active_scope() {
    thread_local T* active = nullptr;
    return active;
}

template <typename T>
class ActiveScope {
public:
    explicit ActiveScope(T& value) : previous_(std::exchange(active_scope<T>(), &value)) {}
    ActiveScope(const ActiveScope&)            = delete;
    ActiveScope& operator=(const ActiveScope&) = delete;
    ActiveScope(ActiveScope&&)                 = delete;
    ActiveScope& operator=(ActiveScope&&)      = delete;
    ~ActiveScope() { active_scope<T>() = previous_; }

private:
    T* previous_;
};

// A trait-match arm alias and the matched entity it names, inside the arm's body.
struct MatchArmEntity {
    std::string alias;
    std::string entity;
    const MatchArmEntity* outer = nullptr;
};

using HandlerTriggerScope = ActiveScope<const HandlerTriggerSpelling>;

// The handler whose body is being emitted.
struct HandlerBodyCodegen {
    const HandlerContract* contract = nullptr;
    const PassPlan* pass            = nullptr;
    bool structure_deferred         = false;  // structural commands wait for commit
    bool uses_paint_order           = false;  // the body reads the pass's paint-order cache
    // In a parallel level, shared-structure sync runs here, once on the main thread, not in the body.
    std::ostringstream* prepare = nullptr;
    // Runs at the top of the handler, before it binds any component.
    std::ostringstream* walk_start = nullptr;
    std::string keep_check_rule;     // a keep whose run may be skipped: the name check mode reports
    std::string keep_output_record;  // run by its commands once applied: what it now keeps
    std::string keep_self_call;      // check mode runs the keep again in full through this call
    const KeepSlotPlan::Keep* keep_plan = nullptr;
    bool keep_restricted     = false;  // pair snapshots read `cactus_restrict_<binding>` when it is set
    bool keep_units_from_end = true;   // a delta relation keep's units are its rows' `from` ends
    bool keep_row_witnessed  = false;  // a delta row-domain keep: `cactus_row_changes` holds its changes
    bool keep_tuple_witnessed = false;  // a delta pair keep of rows: its full run records each tuple's witness
    const KeepSlotPlan::Handler* handler_plan = nullptr;  // a delta or full phase handler's unit
    const KeepSlotPlan::Fold* fold            = nullptr;  // the field fold the handler is a member of
    std::string fold_target;  // a full member: the entity each row writes, which must be in the fold's run
};

// The plan of the handler whose body is being emitted.
static const PassPlan& active_pass() {
    return *active_scope<HandlerBodyCodegen>()->pass;
}

// The payload parameter when `expr` spells the active handler's trigger name.
std::optional<std::string> lowered_trigger_reference(const ExprNode& expr) {
    const auto* trigger = active_scope<const HandlerTriggerSpelling>();
    if (trigger == nullptr || trigger->spelling.empty()) {
        return std::nullopt;
    }
    if (dotted_name_of(expr) != trigger->spelling) {
        return std::nullopt;
    }
    return trigger->binding;
}

std::ostringstream* active_prepare_sink() {
    const auto* body = active_scope<HandlerBodyCodegen>();
    return body == nullptr ? nullptr : body->prepare;
}

// Settles every relation store and derived cache `contract` reads, so the handler only reads them.
void emit_relation_prepares(std::ostringstream& out, const HandlerContract& contract, const DecoratedProgram& program) {
    std::vector<const ResolvedRelation*> relations;
    for (const auto& read : contract.reads) {
        if (read.kind != SymbolKind::Relation) {
            continue;
        }
        if (const auto* relation = EnttCodegenUtils::find_relation(program, read); relation != nullptr) {
            relations.push_back(relation);
        }
    }
    std::ranges::sort(relations, {}, [](const ResolvedRelation* relation) { return relation->canonical_id; });
    for (const auto* relation : relations) {
        const auto reader = EnttCodegenUtils::relation_reader_cpp(program, *relation->symbol_id);
        if (!relation->derivation.has_value()) {
            out << "    (void)" << reader << ".revision();\n";
        } else if (relation->derivation->kind == DerivationKind::Components) {
            out << "    (void)" << reader << ".rows();\n";
        } else {
            out << "    (void)" << reader << ";\n";
        }
    }
}

void emit_prepare_function(std::ostringstream& out,
                           const RuleNode& sys,
                           const EventHandlerNode& handler,
                           const HandlerContract* contract,
                           std::ostringstream& prepare,
                           const DecoratedProgram& program) {
    if (contract != nullptr) {
        emit_relation_prepares(prepare, *contract, program);
    }
    out << "void " << rule_function_name(sys, program, "on").name
        << "_prepare(entt::registry& registry, const " << handler_trigger_cpp_type(handler, program) << "&) {\n";
    out << "    (void)registry;\n";
    out << prepare.str();
    out << "}\n\n";
}

const HandlerContract* graph_contract(const RuleNode& rule,
                                      const std::optional<ResolvedHandlerTrigger>& trigger,
                                      const DecoratedProgram& program) {
    if (!rule.resolved_rule_id.has_value() || !trigger.has_value()) {
        return nullptr;
    }
    const HandlerIdentity identity{.rule = *rule.resolved_rule_id, .trigger = *trigger};
    const auto found = std::ranges::find_if(program.execution_graph.handlers,
                                            [&](const auto& node) { return node.identity == identity; });
    return found == program.execution_graph.handlers.end() ? nullptr : &found->contract;
}

// The body being emitted, when its handler's contract is known, structural
// commands wait for commit and Parent isn't projected, so the forest can't
// change while the body runs.
HandlerBodyCodegen* settled_handler_body() {
    auto* body = active_scope<HandlerBodyCodegen>();
    if (body == nullptr || body->contract == nullptr || !body->structure_deferred) {
        return nullptr;
    }
    const bool projects_parent = std::ranges::any_of(
        body->contract->projects, [](const SymbolId& trait) { return trait.local_name == "Parent"; });
    return projects_parent ? nullptr : body;
}

// A child loop can follow the sibling links when the body projects no trait the
// loop's filter tests.
bool walks_child_links(const QueryCallExpr& qcall) {
    const auto* body = settled_handler_body();
    if (body == nullptr) {
        return false;
    }
    return std::ranges::all_of(qcall.filters, [&](const QueryFilterPredicate& filter) {
        return filter.resolved_trait_id.has_value() && !body->contract->projects.contains(*filter.resolved_trait_id);
    });
}

// Draw orders come from the pass's cache when the body can change neither the
// forest nor any z_index; reports the use so the pass declares the cache.
bool reads_paint_order_cache() {
    auto* body = settled_handler_body();
    if (body == nullptr) {
        return false;
    }
    const auto& contract = *body->contract;
    const auto is_node   = [](const SymbolId& trait) {
        return trait.module.name == "std.ui" && trait.local_name == "Node";
    };
    if (std::ranges::any_of(contract.projects, is_node) ||
        std::ranges::any_of(contract.writes, [&](const SymbolId& trait) {
            return is_node(trait) && field_access(contract.write_fields, trait).covers("z_index");
        })) {
        return false;
    }
    body->uses_paint_order = true;
    return true;
}

std::string filter_simple_name(const FilterEntry& entry) {
    auto dot = entry.qualified_name.rfind('.');
    return (dot != std::string::npos) ? entry.qualified_name.substr(dot + 1) : entry.qualified_name;
}

struct FilterBinding {
    std::string trait_name;     // simple name (for alias/dedupe bookkeeping)
    std::string lookup_name;    // canonical id when resolved, else simple name (for find_trait)
    std::string cpp_type_name;  // canonical C++ type name (for code emission)
    std::string binding_name;   // variable name suffix (e.g. "WorldTransform_comp" or alias)
};

// ── Pair relation codegen scope (dsl-pair-relations) ─────────────────────────

struct PairCodegenBinding {
    PairCodegenBinding()                                                = default;
    PairCodegenBinding(const PairCodegenBinding&)                       = default;
    PairCodegenBinding& operator=(const PairCodegenBinding&)            = default;
    PairCodegenBinding(PairCodegenBinding&&) noexcept(false)            = default;
    PairCodegenBinding& operator=(PairCodegenBinding&&) noexcept(false) = default;
    ~PairCodegenBinding()                                               = default;
    std::string binding_name;
    // dsl-rule-limit: the binding a provably-one `limit: ... per` names, whose
    // trait access is emitted mutable (registry.get<T>) instead of the
    // read-only registry.get<const T> every other pair binding gets. Mirrors
    // the frontend's PairBindingScope::writable.
    bool writable = false;
    // Builds this binding's collider descriptor: a specialized builder when the
    // selection names exactly one shape trait, the generic lookup otherwise.
    std::string collider_shape_builder = EnttCodegenUtils::collider_shape_builder();
    // Set inside a reduction fold, where descriptors come from the pass cache.
    bool collider_shapes_cached = false;
    // A row binding: a relation row, not an entity.
    bool row = false;
    std::optional<SymbolId> relation;
    // Traits the enclosing code read once into `hoisted_read_name` locals.
    std::vector<SymbolId> hoisted;
};

static std::string hoisted_read_name(const PairCodegenBinding& binding, std::size_t index) {
    return "cactus_read_" + binding.binding_name + "_" + std::to_string(index);
}

struct PairCodegenScope {
    std::vector<PairCodegenBinding> bindings;  // exactly two, source order

    [[nodiscard]] const PairCodegenBinding* find(const std::string& name) const {
        for (const auto& binding : bindings) {
            if (binding.binding_name == name) {
                return &binding;
            }
        }
        return nullptr;
    }
};

using LexicalLocalBindings = std::unordered_set<std::string>;

// Coarse scalar-numeric classification, tracked per lexical local alongside
// LexicalLocalBindings, used solely to decide where the C++ emitter must
// insert an explicit static_cast<float> to keep mixed int/float DSL
// arithmetic — which Cactus's own type checker permits freely — from
// tripping clang-tidy's bugprone-narrowing-conversions on the generated
// output (see stdlib std.ui's Grid/Stack measurement formulas, the first DSL
// code to mix a GridItem `int` field with `vec2` float components).
enum class NumericKind : std::uint8_t { Unknown, Int, Float };

using LocalNumericKinds = std::unordered_map<std::string, NumericKind>;

// rewrite_stmt threads the enclosing lexical scope down as nullable pointers
// (nullptr at the handler's outermost statements); every nested block needs
// its own owned copy to extend before recursing.
LexicalLocalBindings clone_or_empty(const LexicalLocalBindings* locals) {
    return locals != nullptr ? *locals : LexicalLocalBindings{};
}

LocalNumericKinds clone_or_empty(const LocalNumericKinds* kinds) {
    return kinds != nullptr ? *kinds : LocalNumericKinds{};
}

// Every handler body starts a fresh lexical scope seeded with just the
// trigger binding (and its `as` alias, if any) — shared by all three
// handler-body emission shapes (selectionless/filtered/fallback).
LexicalLocalBindings handler_lexical_locals(const EventHandlerNode& handler) {
    LexicalLocalBindings lexical_locals;
    // `on added T as x` binds x as a filter alias; only a removed snapshot is a plain local.
    if (!handler.has_lifecycle_trigger()) {
        lexical_locals.insert(handler.event_name);
    }
    const bool added = handler.resolved_trigger.has_value() && handler.resolved_trigger->kind == HandlerTriggerKind::TraitAdded;
    if (handler.alias.has_value() && !added) {
        lexical_locals.insert(*handler.alias);
    }
    return lexical_locals;
}

std::vector<FilterBinding> filter_bindings(const FilterClause& filter, const DecoratedProgram& program) {
    std::vector<FilterBinding> result;
    std::unordered_set<std::string> seen_traits;
    for (const auto& entry : filter.entries) {
        const auto trait_name = filter_simple_name(entry);
        const auto lookup_name =
            entry.resolved_trait_id.has_value() ? make_canonical_id(*entry.resolved_trait_id) : trait_name;
        const auto cpp_type_name =
            EnttCodegenUtils::trait_cpp_name(entry.resolved_trait_id, entry.qualified_name, program);
        if (seen_traits.insert(trait_name).second) {
            result.push_back(FilterBinding{.trait_name    = trait_name,
                                           .lookup_name   = lookup_name,
                                           .cpp_type_name = cpp_type_name,
                                           .binding_name  = component_local(cpp_type_name)});
        }
        if (entry.alias.has_value()) {
            result.push_back(FilterBinding{.trait_name    = trait_name,
                                           .lookup_name   = lookup_name,
                                           .cpp_type_name = cpp_type_name,
                                           .binding_name  = *entry.alias});
        }
    }
    for (const auto& trait_name : filter.trait_names) {
        const auto cpp_type_name = EnttCodegenUtils::trait_cpp_name(trait_name, program);
        if (seen_traits.insert(trait_name).second) {
            result.push_back(FilterBinding{.trait_name    = trait_name,
                                           .lookup_name   = trait_name,
                                           .cpp_type_name = cpp_type_name,
                                           .binding_name  = component_local(cpp_type_name)});
        }
    }
    return result;
}

// Returns trait lookup names (canonical id when resolved) for semantic lookups
// in program.traits — simple names alone are ambiguous once both stdlib
// transform variants are linked.
std::vector<std::string> filter_trait_names(const FilterClause& filter, const DecoratedProgram& program) {
    std::vector<std::string> result;
    std::unordered_set<std::string> seen;
    for (const auto& binding : filter_bindings(filter, program)) {
        if (seen.insert(binding.lookup_name).second) {
            result.push_back(binding.lookup_name);
        }
    }
    return result;
}

// Returns canonical C++ type names for view<> template arguments.
std::vector<std::string> filter_cpp_type_names(const FilterClause& filter, const DecoratedProgram& program) {
    std::vector<std::string> result;
    std::unordered_set<std::string> seen;
    for (const auto& binding : filter_bindings(filter, program)) {
        if (seen.insert(binding.cpp_type_name).second) {
            result.push_back(binding.cpp_type_name);
        }
    }
    return result;
}

// ── Pair binding codegen (dsl-pair-relations) ────────────────────────────────

struct PairBindingCodegen {
    PairBindingCodegen()                                                = default;
    PairBindingCodegen(const PairBindingCodegen&)                       = default;
    PairBindingCodegen& operator=(const PairBindingCodegen&)            = default;
    PairBindingCodegen(PairBindingCodegen&&) noexcept(false)            = default;
    PairBindingCodegen& operator=(PairBindingCodegen&&) noexcept(false) = default;
    ~PairBindingCodegen()                                               = default;
    std::vector<std::string> cpp_types;          // dedup'd view<> template args, source order
    std::vector<std::string> exclude_cpp_types;  // the block form's `without:` traits
    PairCodegenBinding scope;                    // scope.binding_name is also this binding's source-level name
};

// `entt::exclude<...>` for a binding that excludes traits, else empty.
std::string exclude_argument(const PairBindingCodegen& binding) {
    return binding.exclude_cpp_types.empty() ? std::string{}
                                             : "entt::exclude<" + join_strings(binding.exclude_cpp_types, ", ") + ">";
}

std::string membership_cpp(const PairBindingCodegen& binding) {
    const auto excluded = exclude_argument(binding);
    return "cactus::runtime::entt_backend::ordered_membership<" + join_strings(binding.cpp_types, ", ") +
           ">(registry" + (excluded.empty() ? "" : ", " + excluded) + ")";
}

std::string member_view_cpp(const PairBindingCodegen& binding) {
    return "registry.view<" + join_strings(binding.cpp_types, ", ") + ">(" + exclude_argument(binding) + ")";
}

// ` && !registry.any_of<...>(entity)` for a binding that excludes traits, else empty.
std::string exclusion_test_cpp(const PairBindingCodegen& binding, const std::string& entity) {
    return binding.exclude_cpp_types.empty()
               ? std::string{}
               : " && !registry.any_of<" + join_strings(binding.exclude_cpp_types, ", ") + ">(" + entity + ")";
}

// Whether `entity`, a live entity, is a member of the binding.
std::string member_test_cpp(const PairBindingCodegen& binding, const std::string& entity) {
    return "registry.all_of<" + join_strings(binding.cpp_types, ", ") + ">(" + entity + ")" +
           exclusion_test_cpp(binding, entity);
}

// The traits whose changes can change the binding's membership, then the traits `keys` read.
std::string followed_traits_cpp(const PairBindingCodegen& binding, const std::vector<std::string>& keys) {
    auto traits = binding.cpp_types;
    traits.insert(traits.end(), binding.exclude_cpp_types.begin(), binding.exclude_cpp_types.end());
    for (const auto& key : keys) {
        if (!std::ranges::contains(traits, key)) {
            traits.push_back(key);
        }
    }
    return join_strings(traits, ", ");
}

std::string collider_shape_builder(const PairBindingNode& binding) {
    std::vector<std::string_view> shapes;
    for (const auto& entry : binding.traits) {
        if (const auto shape = collider_shape_trait(entry.resolved_trait_id); shape.has_value()) {
            shapes.push_back(*shape);
        }
    }
    return EnttCodegenUtils::collider_shape_builder(shapes.size() == 1 ? std::optional{shapes.front()} : std::nullopt);
}

PairBindingCodegen build_pair_binding_codegen(const PairBindingNode& binding, const DecoratedProgram& program) {
    PairBindingCodegen result;
    result.scope.binding_name = binding.name;
    result.scope.row          = binding.is_row();
    result.scope.relation     = binding.resolved_relation_id;
    std::unordered_set<std::string> seen_cpp_types;
    for (const auto& entry : binding.traits) {
        const auto cpp_type_name =
            EnttCodegenUtils::trait_cpp_name(entry.resolved_trait_id, entry.qualified_name, program);
        if (seen_cpp_types.insert(cpp_type_name).second) {
            result.cpp_types.push_back(cpp_type_name);
        }
    }
    result.exclude_cpp_types            = filter_cpp_type_names(binding.exclude, program);
    result.scope.collider_shape_builder = collider_shape_builder(binding);
    return result;
}

// The binding's creation-ordered membership, cached across passes. A pass
// that narrows the snapshot copies it; every other pass reads it in place.
void emit_pair_binding_snapshot(std::ostringstream& out, const PairBindingCodegen& binding, int indent, bool narrowed) {
    const std::string ind(static_cast<std::size_t>(indent) * 4U, ' ');
    const std::string& name = binding.scope.binding_name;
    const auto membership = membership_cpp(binding);
    const auto* body      = active_scope<HandlerBodyCodegen>();
    const auto source = body != nullptr && body->keep_restricted
                            ? "(cactus_restrict_" + name + ".has_value() ? *cactus_restrict_" + name + " : " +
                                  membership + ")"
                            : membership;
    out << ind << (narrowed ? "std::vector<entt::entity> " : "[[maybe_unused]] const auto& ") << name
        << "_snapshot = " << source << ";\n";
    auto* prepare = active_prepare_sink();
    const auto settle = "    (void)" + membership + ";\n";
    if (prepare != nullptr && !prepare->view().contains(settle)) {
        *prepare << settle;
    }
}

// Stores `value` in `target` and, when that changed it, marks `entity` in each of `slots`.
std::string changed_write(const std::string& target,
                          const std::string& value,
                          const std::vector<std::uint32_t>& slots,
                          std::string_view feeds,
                          std::string_view entity,
                          std::optional<std::uint32_t> writer,
                          std::string_view field,
                          const std::string& ind) {
    std::string out = ind + "if (cactus::runtime::entt_backend::assign_changed(" + target + ", " + value + ")) {\n";
    for (const auto slot : slots) {
        out += std::format("{}    cactus::runtime::entt_backend::touch_changed_field({}, {}U, {}, {}, \"{}\");\n", ind,
                           feeds, slot, entity,
                           writer.has_value() ? std::to_string(*writer) + "U" : std::string{"std::nullopt"}, field);
    }
    return out + ind + "}\n";
}

// The feed slots of the readers that follow `field` of `trait`.
std::vector<std::uint32_t> followed_slots(const SymbolId& trait, std::string_view field) {
    const auto* plan = KeepSlotScope::active();
    return plan == nullptr ? std::vector<std::uint32_t>{} : plan->write_slots(trait, std::string{field});
}

// A stdlib extern body's write of `trait`'s `field`: compared and reported when a reader follows the field.
std::string reported_write(const SymbolId& trait,
                           std::string_view field,
                           const std::string& target,
                           const std::string& value,
                           std::string_view entity,
                           const std::string& ind) {
    const auto slots = followed_slots(trait, field);
    if (slots.empty()) {
        return ind + target + " = " + value + ";\n";
    }
    return changed_write(target, value, slots, "feeds", entity, std::nullopt, trait.local_name + "." + std::string{field},
                         ind);
}

// `feeds` for reported_write, declared only when a reader follows one of `fields`.
std::string reported_feeds(const SymbolId& trait, std::initializer_list<std::string_view> fields) {
    const bool followed = std::ranges::any_of(fields, [&](std::string_view field) {
        return !followed_slots(trait, field).empty();
    });
    return followed ? "    auto& feeds = cactus::runtime::entt_backend::generated_change_feeds(registry);\n"
                    : std::string{};
}

bool is_propagation_of(const ExternRuleNode& sys, std::string_view module) {
    return symbol_is(sys.resolved_rule_id, SymbolKind::Rule, module, "TransformPropagation");
}

enum class TransformDimension : std::uint8_t { Flat, Volume };

// Emits `PROPAGATION`, the runtime callbacks over one kind's LocalTransform `lt` and WorldTransform `wt`.
void emit_hierarchy_propagation(std::ostringstream& out,
                                const std::string& lt,
                                const std::string& wt,
                                TransformDimension dimension) {
    const bool volume     = dimension == TransformDimension::Volume;
    const std::string vec = volume ? "Vector3" : "Vector2";
    const auto world      = make_symbol_id(
        SymbolKind::Trait, volume ? "std.transform.volume" : "std.transform.flat", "WorldTransform");
    const auto per_axis = [&](std::string_view op, std::string_view field) {
        std::ostringstream axes;
        axes << vec << "{\n";
        for (const char axis : volume ? std::string_view{"xyz"} : std::string_view{"xy"}) {
            axes << "            ." << axis << " = parent_world." << field << "." << axis << " " << op << " local."
                 << field << "." << axis << ",\n";
        }
        axes << "            }";
        return axes.str();
    };
    const auto write = [&](std::string_view field, const std::string& value) {
        return reported_write(world, field, "world." + std::string{field}, value, "entity", "            ");
    };
    out << reported_feeds(world, {"position", "rotation", "scale"});
    out << "    const cactus::runtime::entt_backend::HierarchyPropagation PROPAGATION{\n";
    out << "        .has_local_world = [&](entt::entity entity) {\n";
    out << "            return registry.all_of<" << lt << ", " << wt << ">(entity);\n";
    out << "        },\n";
    out << "        .has_world = [&](entt::entity entity) { return registry.all_of<" << wt << ">(entity); },\n";
    out << "        .copy_local = [&](entt::entity entity) {\n";
    out << "            auto& local = registry.get<" << lt << ">(entity);\n";
    out << "            auto& world = registry.get<" << wt << ">(entity);\n";
    out << write("position", "local.position") << write("rotation", "local.rotation") << write("scale", "local.scale");
    out << "        },\n";
    out << "        .accumulate_from_parent = [&](entt::entity parent_entity, entt::entity entity) {\n";
    out << "            auto& local = registry.get<" << lt << ">(entity);\n";
    out << "            auto& world = registry.get<" << wt << ">(entity);\n";
    out << "            const auto& parent_world = registry.get<" << wt << ">(parent_entity);\n";
    out << write("position", per_axis("+", "position"));
    out << write("rotation", volume ? "cactus::runtime::stdlib::math::quat::compose(parent_world.rotation, local.rotation)"
                                    : "parent_world.rotation + local.rotation");
    out << write("scale", per_axis("*", "scale"));
    out << "        },\n";
    out << "    };\n";
}

bool is_follow_bodies(const ExternRuleNode& sys) {
    return symbol_is(sys.resolved_rule_id, SymbolKind::Rule, "std.physics.volume", "FollowBodies");
}

bool is_mesh_renderer(const ExternRuleNode& sys) {
    return symbol_is(sys.resolved_rule_id, SymbolKind::Rule, "std.render.meshes", "MeshRenderer");
}

bool is_model_render(const ExternRuleNode& sys) {
    return symbol_is(sys.resolved_rule_id, SymbolKind::Rule, "std.render.models", "ModelRender");
}

bool is_model_animation(const ExternRuleNode& sys) {
    return symbol_is(sys.resolved_rule_id, SymbolKind::Rule, "std.render.models", "ModelAnimation");
}

bool is_voxel_volume_renderer(const ExternRuleNode& sys) {
    return symbol_is(sys.resolved_rule_id, SymbolKind::Rule, "std.voxel.volume", "RenderVolumes");
}

bool is_flipbook_player(const ExternRuleNode& sys) {
    return symbol_is(sys.resolved_rule_id, SymbolKind::Rule, "std.voxel.volume", "PlayFlipbooks");
}

bool is_billboard_renderer(const ExternRuleNode& sys) {
    return symbol_is(sys.resolved_rule_id, SymbolKind::Rule, "std.render.meshes", "BillboardRenderer");
}

bool is_point_light_render(const ExternRuleNode& sys) {
    return symbol_is(sys.resolved_rule_id, SymbolKind::Rule, "std.render.meshes", "PointLightRender");
}

bool is_directional_light_render(const ExternRuleNode& sys) {
    return symbol_is(sys.resolved_rule_id, SymbolKind::Rule, "std.render.meshes", "DirectionalLightRender");
}

bool is_any_text_renderer_2d(const ExternRuleNode& sys) {
    return symbol_is(sys.resolved_rule_id, SymbolKind::Rule, "std.render.text", "TextRenderer2D");
}

bool is_any_text_renderer_3d(const ExternRuleNode& sys) {
    return symbol_is(sys.resolved_rule_id, SymbolKind::Rule, "std.render.text", "TextRenderer3D");
}

bool is_screen_label_render(const ExternRuleNode& sys) {
    return symbol_is(sys.resolved_rule_id, SymbolKind::Rule, "std.render.text", "ScreenLabelRender");
}

bool is_standard_ui_render(const ExternRuleNode& sys) {
    return symbol_is(sys.resolved_rule_id, SymbolKind::Rule, "std.ui", "RenderUi");
}

bool is_pointer_router(const ExternRuleNode& sys) {
    return symbol_is(sys.resolved_rule_id, SymbolKind::Rule, "std.ui", "RoutePointer");
}

bool is_measure_screen(const ExternRuleNode& sys) {
    return symbol_is(sys.resolved_rule_id, SymbolKind::Rule, "std.camera.viewport", "MeasureScreen");
}

// Generic, non-branching event-payload renderers:
// exactly one compiler-owned handler per event, triggered by `on <Event>:` rather than a
// filter+phase view. Each reads only its event's own payload fields (delivered as the
// `occurrence` parameter — see generated_dispatch_event's HandlerImplementationKind::External
// + HandlerTriggerKind::Event branch in cpp_entt_codegen.cpp, which now passes the occurrence
// through instead of dropping it) and issues one raylib call. Matched and dispatched via the
// data-driven kDebugDrawRendererSpecs table below rather than one predicate + one dispatch
// `if` per primitive, so adding the next primitive is one table row, not two new functions
// that can silently fall out of sync (e.g. a forgotten EndMode call).

// Shared shape for every one-event-one-handler generic renderer above: resolve the
// triggering event's runtime type from the (sole) handler's resolved trigger, emit a
// `(registry, occurrence)` function (unlike the `(registry)`-only shape every filter/phase
// extern rule above uses, since these have no view to iterate — event dispatch already
// delivers exactly one invocation per occurrence), and wrap `draw_call_body` in the given
// BeginMode/EndMode pair for world-space primitives (empty strings for screen-space ones).
std::string emit_event_renderer_body(const ExternRuleNode& sys,
                                     const DecoratedProgram& program,
                                     const std::string& mode_begin,
                                     const std::string& mode_end,
                                     const std::string& draw_call_body) {
    if (sys.handlers.empty() || !sys.handlers.front().resolved_trigger.has_value()) {
        throw std::runtime_error("cpp-entt backend: extern rule '" + sys.name +
                                 "' has no resolved event handler for emit_event_renderer_body");
    }
    const auto& handler   = sys.handlers.front();
    const auto event_type = event_cpp_type(handler.resolved_trigger->symbol, program);
    std::ostringstream out;
    out << "void " << extern_rule_function_name(sys, program, "tick").name
        << "(entt::registry& registry, const " << event_type << "& occurrence) {\n";
    out << "    (void)registry;\n";
    if (!mode_begin.empty()) {
        out << "    " << mode_begin << "\n";
    }
    out << draw_call_body;
    if (!mode_end.empty()) {
        out << "    " << mode_end << "\n";
    }
    out << "}\n\n";
    return out.str();
}

constexpr const char* kBeginMode2D =
    "cactus::runtime::raylib::BeginMode2D(cactus::runtime::entt_backend::get_active_camera_2d());";
constexpr const char* kEndMode2D = "cactus::runtime::raylib::EndMode2D();";
constexpr const char* kBeginMode3D =
    "cactus::runtime::entt_backend::begin_mode_3d(cactus::runtime::entt_backend::get_active_camera_3d());";
constexpr const char* kEndMode3D = "cactus::runtime::entt_backend::end_mode_3d();";

// One row per generic event-payload renderer (see the comment above); (module_name, rule_name)
// identifies the extern rule to match, mode_begin/mode_end wrap world-space primitives in a
// raylib BeginMode/EndMode pair (empty for screen-space ones), and draw_call_body is the exact
// statement(s) emit_event_renderer_body splices into the generated handler.
struct DebugDrawRendererSpec {
    const char* module_name;
    const char* rule_name;
    std::string mode_begin;
    std::string mode_end;
    std::string draw_call_body;
};

const std::vector<DebugDrawRendererSpec>& debug_draw_renderer_specs() {
    static const std::vector<DebugDrawRendererSpec> specs = {
        {.module_name    = "std.debug",
         .rule_name      = "DrawDebugLine2DRenderer",
         .mode_begin     = kBeginMode2D,
         .mode_end       = kEndMode2D,
         .draw_call_body = "    cactus::runtime::raylib::DrawLineEx(occurrence.start, occurrence.end, "
                           "occurrence.thickness, occurrence.color);\n"},
        {.module_name    = "std.debug",
         .rule_name      = "DrawDebugTriangle2DRenderer",
         .mode_begin     = kBeginMode2D,
         .mode_end       = kEndMode2D,
         .draw_call_body = "    cactus::runtime::raylib::DrawTriangle(occurrence.a, occurrence.b, occurrence.c, "
                           "occurrence.color);\n"},
        {.module_name    = "std.debug",
         .rule_name      = "DrawDebugRingOutline2DRenderer",
         .mode_begin     = kBeginMode2D,
         .mode_end       = kEndMode2D,
         .draw_call_body = "    cactus::runtime::raylib::DrawRing(occurrence.center, "
                           "occurrence.inner_radius, occurrence.outer_radius, 0.0F, 360.0F, 32, "
                           "occurrence.color);\n"},
        {.module_name    = "std.debug",
         .rule_name      = "DrawDebugRectOutline2DRenderer",
         .mode_begin     = kBeginMode2D,
         .mode_end       = kEndMode2D,
         .draw_call_body = "    const Rectangle cactus_gen_rect{.x = occurrence.position.x, .y = occurrence.position.y,\n"
                           "                          .width = occurrence.size.x, .height = occurrence.size.y};\n"
                           "    cactus::runtime::raylib::DrawRectangleLinesEx(cactus_gen_rect, occurrence.thickness, "
                           "occurrence.color);\n"},
        {.module_name = "std.debug",
         .rule_name   = "DrawDebugLine3DRenderer",
         .mode_begin  = kBeginMode3D,
         .mode_end    = kEndMode3D,
         .draw_call_body =
             "    cactus::runtime::raylib::DrawLine3D(occurrence.start, occurrence.end, occurrence.color);\n"},
        {.module_name = "std.debug",
         .rule_name   = "DrawDebugWireBox3DRenderer",
         .mode_begin  = kBeginMode3D,
         .mode_end    = kEndMode3D,
         .draw_call_body =
             "    cactus::runtime::raylib::DrawCubeWiresV(occurrence.center, occurrence.size, occurrence.color);\n"},
        // raylib's DrawCircle3D takes a rotation axis + angle, not a plane normal; the event's
        // `normal` field maps to rotationAxis with a fixed 90-degree angle, matching the exact
        // hardcoded call this replaces (Rotate gizmo always passed axis (1,0,0), angle 90) —
        // task 5.3 visual-equivalence requirement, not a general normal-to-rotation solver.
        {.module_name    = "std.debug",
         .rule_name      = "DrawDebugCircle3DRenderer",
         .mode_begin     = kBeginMode3D,
         .mode_end       = kEndMode3D,
         .draw_call_body = "    cactus::runtime::raylib::DrawCircle3D(occurrence.center, occurrence.radius, "
                           "occurrence.normal, 90.0F, occurrence.color);\n"},
        {.module_name = "std.debug",
         .rule_name   = "DrawDebugCube3DRenderer",
         .mode_begin  = kBeginMode3D,
         .mode_end    = kEndMode3D,
         .draw_call_body =
             "    cactus::runtime::raylib::DrawCubeV(occurrence.center, occurrence.size, occurrence.color);\n"},
        {.module_name    = "std.ui",
         .rule_name      = "DrawScreenRectRenderer",
         .mode_begin     = "",
         .mode_end       = "",
         .draw_call_body = "    const Rectangle cactus_gen_rect{.x = occurrence.position.x, .y = occurrence.position.y,\n"
                           "                          .width = occurrence.size.x, .height = occurrence.size.y};\n"
                           "    if (occurrence.filled) {\n"
                           "        cactus::runtime::raylib::DrawRectangleRec(cactus_gen_rect, occurrence.color);\n"
                           "    } else {\n"
                           "        cactus::runtime::raylib::DrawRectangleLinesEx(cactus_gen_rect, occurrence.thickness, "
                           "occurrence.color);\n"
                           "    }\n"},
    };
    return specs;
}

std::string foreach_temp_name(const ForeachStmt& stmt, const std::string& role = "snapshot") {
    return "foreach_" + role + "_" + std::to_string(std::max(stmt.location.line, 0)) + "_" +
           std::to_string(std::max(stmt.location.column, 0));
}

// Generates a compiler-internal temporary name that cannot collide with a user-visible DSL
// identifier spliced into the same or an enclosing C++ scope. Reserved double-underscore
// prefixes (e.g. "cactus_gen_target") are avoided because they are reserved for the implementation by
// the C++ standard in any scope; a bare unprefixed name (e.g. "target", "existing") is avoided
// because generated code frequently splices a raw, unqualified DSL identifier into the same
// block, and a name like `target` or `existing` is a completely ordinary thing for a DSL author
// to bind. The "cactus_gen_" namespace prefix plus the source location suffix (mirroring
// foreach_temp_name's per-call-site uniqueness) makes an accidental collision with authored DSL
// source effectively impossible while remaining well-formed, non-reserved C++.
std::string gen_temp_name(const std::string& base, const SourceLocation& location) {
    return "cactus_gen_" + base + "_" + std::to_string(std::max(location.line, 0)) + "_" +
           std::to_string(std::max(location.column, 0));
}

void emit_storage_filter_skip(std::ostringstream& out,
                              const FilterClause& filter,
                              const FilterClause& exclude,
                              const DecoratedProgram& program,
                              int indent) {
    const std::string ind(static_cast<size_t>(indent) * 4, ' ');
    for (const auto& cpp_name : filter_cpp_type_names(filter, program)) {
        out << ind << "if (!registry.all_of<" << cpp_name << ">(entity)) {\n";
        out << ind << "    continue;\n";
        out << ind << "}\n";
    }
    for (const auto& cpp_name : filter_cpp_type_names(exclude, program)) {
        out << ind << "if (registry.all_of<" << cpp_name << ">(entity)) {\n";
        out << ind << "    continue;\n";
        out << ind << "}\n";
    }
}

// Distinct cpp_type_names among filter bindings, in first-seen order,
// restricted to traits that carry field data. EnTT's view.each never passes
// an empty (marker) component to its lambda, and there is nothing for
// registry.get<> to bind either, so both binding emitters below (and the
// shared handler-body lambda's parameter list) need this exact dedup-and-skip-
// empty set.
std::vector<std::string> filter_bindings_with_data_cpp_types(const std::vector<FilterBinding>& bindings,
                                                             const DecoratedProgram& program) {
    std::vector<std::string> result;
    std::unordered_set<std::string> seen_cpp;
    for (const auto& binding : bindings) {
        if (!seen_cpp.insert(binding.cpp_type_name).second) {
            continue;
        }
        const auto* trait   = EnttCodegenUtils::find_trait(program, binding.lookup_name);
        const bool is_empty = trait == nullptr || trait->fields.empty();
        if (!is_empty) {
            result.push_back(binding.cpp_type_name);
        }
    }
    return result;
}

// Equivalent of emit_view_each_header's component bindings, but fetched from a
// single known-valid entity via registry.get<> instead of a view.each() lambda
// parameter — used for recipient-targeted unary dispatch (targeted-event-delivery),
// where the handler runs for exactly one entity instead of iterating a view.
void emit_component_bindings_from_entity(std::ostringstream& out,
                                         const std::vector<FilterBinding>& bindings,
                                         const std::string& entity_name,
                                         int indent,
                                         const DecoratedProgram& program) {
    const std::string ind(static_cast<size_t>(indent) * 4, ' ');
    for (const auto& cpp_name : filter_bindings_with_data_cpp_types(bindings, program)) {
        out << ind << "[[maybe_unused]] auto& " << component_local(cpp_name) << " = registry.get<" << cpp_name << ">("
            << entity_name << ");\n";
    }
}

void emit_filter_alias_bindings(std::ostringstream& out,
                                const FilterClause& filter,
                                const DecoratedProgram& program,
                                int indent) {
    const std::string ind(static_cast<size_t>(indent) * 4, ' ');
    for (const auto& binding : filter_bindings(filter, program)) {
        if (binding.binding_name == component_local(binding.cpp_type_name)) {
            continue;
        }
        out << ind << "[[maybe_unused]] auto& " << binding.binding_name << " = "
            << component_local(binding.cpp_type_name) << ";\n";
    }
}

// `drive_from` pins which element drives iteration (EnTT's view.use<>). A
// multi-element view otherwise picks its own leading pool, which would ignore
// a registry.sort<> of any other pool — so an order-by'd rule must pin the
// same trait it sorted. Empty (the default) leaves EnTT's own choice alone.
void emit_view_declaration(std::ostringstream& out,
                           const std::vector<std::string>& cpp_type_names,
                           const std::vector<std::string>& exclude_cpp_type_names,
                           int indent,
                           const std::string& drive_from = {}) {
    const std::string ind(static_cast<size_t>(indent) * 4, ' ');
    out << ind << "auto view = registry.view<";
    for (size_t i = 0; i < cpp_type_names.size(); ++i) {
        if (i > 0) {
            out << ", ";
        }
        out << cpp_type_names[i];
    }
    out << ">(";
    if (!exclude_cpp_type_names.empty()) {
        out << "entt::exclude<";
        for (size_t i = 0; i < exclude_cpp_type_names.size(); ++i) {
            if (i > 0) {
                out << ", ";
            }
            out << exclude_cpp_type_names[i];
        }
        out << ">";
    }
    out << ");\n";
    // A single-storage view has no use<>: it always iterates the pool that was sorted.
    if (!drive_from.empty() && (cpp_type_names.size() > 1 || !exclude_cpp_type_names.empty())) {
        out << ind << "view.use<" << drive_from << ">();\n";
    }
}

void emit_view_each_header(std::ostringstream& out,
                           const std::vector<FilterBinding>& bindings,
                           int indent,
                           const DecoratedProgram& program) {
    const std::string ind(static_cast<size_t>(indent) * 4, ' ');
    out << ind << "view.each([&](entt::entity entity";
    for (const auto& cpp_name : filter_bindings_with_data_cpp_types(bindings, program)) {
        out << ", [[maybe_unused]] " << cpp_name << "& " << component_local(cpp_name);
    }
    out << ") {\n";
}

}  // namespace

// ── Helper: resolve which component a field belongs to ──────────────────────

static std::string find_comp_for_field(const std::string& field_name,
                                       const std::vector<std::string>& trait_names,
                                       const DecoratedProgram& program) {
    for (const auto& tn : trait_names) {
        const auto* trait = EnttCodegenUtils::find_trait(program, tn);
        if (trait != nullptr) {
            for (const auto& f : trait->fields) {
                if (f.name == field_name) {
                    return tn;
                }
            }
        }
    }
    return "";
}

static NumericKind const_numeric_kind(const SymbolId& symbol, const DecoratedProgram& program) {
    const auto* constant = EnttCodegenUtils::find_const(program, symbol);
    if (constant == nullptr) {
        return NumericKind::Unknown;
    }
    if (constant->type.kind == TypeKind::Int) {
        return NumericKind::Int;
    }
    return constant->type.kind == TypeKind::Float ? NumericKind::Float : NumericKind::Unknown;
}

// ── Helper: collect all field names from filter traits ───────────────────────

static std::unordered_set<std::string> collect_trait_fields(const std::vector<std::string>& trait_names,
                                                            const DecoratedProgram& program) {
    std::unordered_set<std::string> fields;
    for (const auto& tn : trait_names) {
        const auto* trait = EnttCodegenUtils::find_trait(program, tn);
        if (trait != nullptr) {
            for (const auto& f : trait->fields) {
                fields.insert(f.name);
            }
        }
    }
    return fields;
}

// ── Helper: best-effort int-vs-float classification for cast insertion ──────
//
// Conservative by construction: anything it can't positively resolve comes
// back Unknown, and BinaryExpr only inserts a cast when BOTH operands
// resolve (one Int, one Float) — a missed cast opportunity is safe, a wrong
// one (e.g. silently turning an all-int `%`/`/` computation into float
// arithmetic because the other operand's type was merely unresolved) is not.
static NumericKind infer_numeric_kind(const ExprNode& expr,
                                      const std::vector<std::string>& trait_names,
                                      const DecoratedProgram& program,
                                      const LocalNumericKinds* local_kinds);

struct NumericKindResolver {
    const std::vector<std::string>* trait_names;
    const DecoratedProgram* program;
    const LocalNumericKinds* local_kinds;

    NumericKind operator()(const LiteralExpr& e) const {
        if (e.kind == LiteralExpr::Kind::Float) {
            return NumericKind::Float;
        }
        if (e.kind == LiteralExpr::Kind::Int) {
            return NumericKind::Int;
        }
        return NumericKind::Unknown;
    }

    NumericKind operator()(const IdentExpr& e) const {
        if (local_kinds != nullptr) {
            if (const auto found = local_kinds->find(e.name); found != local_kinds->end()) {
                return found->second;
            }
        }
        // Trait fields take priority, matching rewrite_expr's own IdentExpr
        // precedence (a known trait field is qualified as `comp.field`; anything
        // else, including a const, is emitted as a bare name) — checking fields
        // first here keeps this resolution order consistent with that one.
        if (e.resolved_const_id.has_value()) {
            return const_numeric_kind(*e.resolved_const_id, *program);
        }
        const auto comp = find_comp_for_field(e.name, *trait_names, *program);
        if (comp.empty()) {
            return NumericKind::Unknown;
        }
        const auto* trait = EnttCodegenUtils::find_trait(*program, comp);
        if (trait == nullptr) {
            return NumericKind::Unknown;
        }
        for (const auto& f : trait->fields) {
            if (f.name != e.name) {
                continue;
            }
            if (f.type.kind == TypeKind::Int) {
                return NumericKind::Int;
            }
            if (f.type.kind == TypeKind::Float) {
                return NumericKind::Float;
            }
            return NumericKind::Unknown;
        }
        return NumericKind::Unknown;
    }

    NumericKind operator()(const MemberExpr& e) const {
        // vec2/vec3 components are always float in this type system —
        // covers the overwhelmingly common operand shape (`.x`/`.y`/`.z`)
        // without needing to resolve the object's own declared type.
        if (e.member == "x" || e.member == "y" || e.member == "z" || e.resolved_phase_dt.has_value()) {
            return NumericKind::Float;
        }
        if (e.resolved_const_id.has_value()) {
            return const_numeric_kind(*e.resolved_const_id, *program);
        }
        return NumericKind::Unknown;
    }

    NumericKind operator()(const UnaryExpr& e) const {
        return infer_numeric_kind(*e.operand, *trait_names, *program, local_kinds);
    }

    NumericKind operator()(const BinaryExpr& e) const {
        static const std::unordered_set<std::string> kArithmeticOps{"+", "-", "*", "/", "%"};
        if (!kArithmeticOps.contains(e.op)) {
            return NumericKind::Unknown;
        }
        const auto left  = infer_numeric_kind(*e.left, *trait_names, *program, local_kinds);
        const auto right = infer_numeric_kind(*e.right, *trait_names, *program, local_kinds);
        if (left == NumericKind::Unknown || right == NumericKind::Unknown) {
            return NumericKind::Unknown;
        }
        return (left == NumericKind::Float || right == NumericKind::Float) ? NumericKind::Float : NumericKind::Int;
    }

    NumericKind operator()(const CallExpr& e) const {
        const ResolvedFunc* func = nullptr;
        if (e.resolved_callee_id.has_value()) {
            func = EnttCodegenUtils::find_func(*program, *e.resolved_callee_id);
        } else if (const auto* ident = std::get_if<IdentExpr>(&e.callee->expr)) {
            if (const auto found = program->funcs.find(ident->name); found != program->funcs.end()) {
                func = &found->second;
            }
        }
        if (func == nullptr || !func->return_type.has_value()) {
            return NumericKind::Unknown;
        }
        if (func->return_type->kind == TypeKind::Int) {
            return NumericKind::Int;
        }
        if (func->return_type->kind == TypeKind::Float) {
            return NumericKind::Float;
        }
        return NumericKind::Unknown;
    }

    NumericKind operator()(const IfExpr& e) const {
        return infer_numeric_kind(*e.then_expr, *trait_names, *program, local_kinds);
    }

    NumericKind operator()(const MatchExpr& e) const {
        return e.arms.empty() ? NumericKind::Unknown
                              : infer_numeric_kind(*e.arms.front().body, *trait_names, *program, local_kinds);
    }

    NumericKind operator()(const auto& /*expression*/) const {
        return NumericKind::Unknown;
    }
};

static NumericKind infer_numeric_kind(const ExprNode& expr,
                                      const std::vector<std::string>& trait_names,
                                      const DecoratedProgram& program,
                                      const LocalNumericKinds* local_kinds) {
    return std::visit(NumericKindResolver{.trait_names = &trait_names, .program = &program, .local_kinds = local_kinds},
                      expr.expr);
}

static std::string rewrite_expr(const ExprNode& expr,
                                const std::vector<std::string>& trait_names,
                                const DecoratedProgram& program,
                                const std::unordered_set<std::string>& pointer_aliases            = {},
                                const std::unordered_map<std::string, std::string>& cpp_overrides = {},
                                const PairCodegenScope* pair_scope                                = nullptr,
                                const LocalNumericKinds* local_kinds                              = nullptr);

// One collider argument's descriptor: from the pass cache inside a reduction
// fold, otherwise built fresh from the registry.
static std::string collider_shape_cpp(const PairCodegenBinding& binding, const std::string& entity) {
    if (binding.collider_shapes_cached) {
        return "cactus_shape_of_" + binding.binding_name + "(" + entity + ")";
    }
    return binding.collider_shape_builder + "(registry, " + entity + ")";
}

// physics.sweep / touching / push_out over two rule bindings, which semantic
// analysis guarantees.
static std::string lower_collider_query(ColliderQueryKind kind,
                                        const CallExpr& call,
                                        const PairCodegenScope* pair_scope,
                                        const std::function<std::string(const ExprNode&)>& rewrite) {
    const auto [subject_arg, target_arg] = collider_query_entity_args(kind);
    const auto entity_shape              = [&](std::size_t index) {
        const auto entity   = rewrite(*call.args[index]);
        const auto* ident   = std::get_if<IdentExpr>(&call.args[index]->expr);
        const auto* binding = pair_scope == nullptr || ident == nullptr ? nullptr : pair_scope->find(ident->name);
        return std::pair{entity,
                         binding == nullptr ? EnttCodegenUtils::collider_shape_builder() + "(registry, " + entity + ")"
                                            : collider_shape_cpp(*binding, entity)};
    };
    const auto [subject, subject_shape] = entity_shape(subject_arg);
    const auto [target, target_shape]   = entity_shape(target_arg);
    if (kind == ColliderQueryKind::Touching) {
        return "cactus_collider_touching(" + subject_shape + ", " + target_shape + ", " + subject + ", " + target + ")";
    }
    if (kind == ColliderQueryKind::PushOut) {
        return "cactus_collider_push_out(registry, " + subject_shape + ", " + target_shape + ", " + subject + ", " +
               target + ")";
    }
    return "cactus_collider_sweep(" + subject_shape + ", " + rewrite(*call.args[1]) + ", " + target_shape + ", " +
           subject + ", " + target + ")";
}

// Which component pool `registry.sort<T>()` physically permutes, and which
// element the sorted view is then pinned to drive iteration from. Any
// positively-filtered trait works: the comparator reads whatever traits the
// sort-key expressions name via registry.get<>, independently of which pool is
// being reordered, so this choice is arbitrary and carries no meaning beyond
// picking one pool. It is load-bearing only in that the same trait must be
// used for both the sort and the view's use<> pin — an unpinned multi-trait
// view is free to iterate from a different (unsorted) pool and would silently
// ignore the sort.
std::string primary_sort_trait(const RuleNode& sys, const DecoratedProgram& program) {
    const auto cpp_types = filter_cpp_type_names(sys.filter, program);
    return cpp_types.empty() ? std::string{} : cpp_types.front();
}

// One `[&](entt::entity) { ... }` key extractor per sort key, binding the
// rule's filter components off the passed entity exactly as a handler body
// would, so the sort-key expression lowers through the ordinary expression
// emitter (rewrite_expr) with the same names in scope it would see in the
// handler. Returns the emitted lambda names, positionally matching
// sys.order_by.
std::vector<std::string> emit_sort_key_extractors(std::ostringstream& out,
                                                  const RuleNode& sys,
                                                  const std::vector<FilterBinding>& bindings,
                                                  const std::vector<std::string>& trait_names,
                                                  const DecoratedProgram& program,
                                                  const std::unordered_map<std::string, std::string>& cpp_overrides,
                                                  int indent,
                                                  const FilterClause* filter = nullptr) {
    const std::string ind(static_cast<size_t>(indent) * 4, ' ');
    std::vector<std::string> names;
    names.reserve(sys.order_by.size());
    for (const auto& key : sys.order_by) {
        auto name = gen_temp_name("sort_key", key.location);
        out << ind << "auto " << name << " = [&](entt::entity entity) {\n";
        out << ind << "    (void)entity;\n";
        emit_component_bindings_from_entity(out, bindings, "entity", indent + 1, program);
        emit_filter_alias_bindings(out, filter != nullptr ? *filter : sys.filter, program, indent + 1);
        out << ind << "    return "
            << rewrite_expr(*key.expression, trait_names, program, {}, cpp_overrides) << ";\n";
        out << ind << "};\n";
        names.push_back(std::move(name));
    }
    return names;
}

// Stable-sorts the vector `rows` by keys evaluated once per row, using the
// runtime's total key order: later keys break earlier ties, and with
// `by_creation` rows equal on every key keep creation order. `row_keys[i]`
// lowers key i for the row named `cactus_row`, an entity when `by_creation`.
void emit_keyed_sort(std::ostringstream& out,
                     const RuleNode& sys,
                     const std::string& rows,
                     const std::vector<std::string>& row_keys,
                     int indent,
                     bool by_creation                 = false,
                     const std::string& entity_member = {}) {
    const std::string ind(static_cast<size_t>(indent) * 4, ' ');
    out << ind << "{\n";
    out << ind << "    cactus::runtime::entt_backend::count_key_sort();\n";
    for (std::size_t i = 0; i < row_keys.size(); ++i) {
        const auto key_of = "cactus_key_of_" + std::to_string(i);
        const auto keys   = "cactus_keys_" + std::to_string(i);
        out << ind << "    auto " << key_of << " = [&](const auto& cactus_row) { return " << row_keys[i] << "; };\n";
        out << ind << "    std::vector<std::decay_t<decltype(" << key_of << "(" << rows << ".front()))>> " << keys
            << ";\n";
        out << ind << "    " << keys << ".reserve(" << rows << ".size());\n";
        out << ind << "    for (const auto& cactus_row : " << rows << ") {\n";
        out << ind << "        " << keys << ".push_back(" << key_of << "(cactus_row));\n";
        out << ind << "    }\n";
    }
    if (by_creation) {
        out << ind
            << "    const auto& cactus_ordinals = registry.storage<cactus::runtime::entt_backend::CreationOrdinal>();\n";
        out << ind << "    std::vector<std::uint64_t> cactus_ties;\n";
        out << ind << "    cactus_ties.reserve(" << rows << ".size());\n";
        out << ind << "    for (const auto& cactus_row : " << rows << ") {\n";
        out << ind << "        cactus_ties.push_back(cactus_ordinals.get(cactus_row" << entity_member << ").value);\n";
        out << ind << "    }\n";
    }
    out << ind << "    std::vector<std::size_t> cactus_order(" << rows << ".size());\n";
    out << ind << "    for (std::size_t cactus_i = 0; cactus_i < cactus_order.size(); ++cactus_i) {\n";
    out << ind << "        cactus_order[cactus_i] = cactus_i;\n";
    out << ind << "    }\n";
    out << ind << "    std::ranges::stable_sort(cactus_order, [&](std::size_t cactus_lhs, std::size_t cactus_rhs) {\n";
    for (std::size_t i = 0; i < row_keys.size(); ++i) {
        const auto keys = "cactus_keys_" + std::to_string(i);
        out << ind << "        if (const int cactus_cmp = cactus::num::key_order(" << keys << "[cactus_lhs], " << keys
            << "[cactus_rhs], " << (sys.order_by[i].descending ? "true" : "false") << ");\n";
        out << ind << "            cactus_cmp != 0) {\n";
        out << ind << "            return cactus_cmp < 0;\n";
        out << ind << "        }\n";
    }
    out << ind << "        return " << (by_creation ? "cactus_ties[cactus_lhs] < cactus_ties[cactus_rhs]" : "false")
        << ";\n";
    out << ind << "    });\n";
    out << ind << "    auto cactus_sorted = " << rows << ";\n";
    out << ind << "    for (std::size_t cactus_i = 0; cactus_i < cactus_order.size(); ++cactus_i) {\n";
    out << ind << "        cactus_sorted[cactus_i] = " << rows << "[cactus_order[cactus_i]];\n";
    out << ind << "    }\n";
    out << ind << "    " << rows << " = std::move(cactus_sorted);\n";
    out << ind << "}\n";
}

struct SortedRows {
    std::string anchor;
    std::string snapshot;
};

// Returns the anchor trait it sorted by (see primary_sort_trait) and the sorted
// snapshot, or empty when the rule isn't ordered — the caller reuses the anchor to
// pin the matching view's drive_from instead of re-deriving it a second time.
//
// The key extractors read every filter trait unconditionally (see
// emit_sort_key_extractors), so they are only safe to call on an entity that
// satisfies the rule's *full* filter/exclude — not merely one that belongs to
// the anchor trait's own pool. registry.sort<Anchor>(comparator) sorts the
// anchor's raw pool, which can contain entities missing one of the other
// filter traits (e.g. an anchor-pool entity with Ranked but not Marker), so
// calling the extractor from inside that comparator would call registry.get<>
// on a component the entity doesn't have. Instead, snapshot exactly the
// entities the real handler view will visit, sort that snapshot with the
// extractors (safe: every entity in it has every filter trait), and use
// EnTT storage's sort_as(first, last) to permute the anchor pool to match —
// it reorders entities present in both the pool and the given range to agree
// with that range's order, skipping anything else in the pool, without
// invoking a comparator over the pool's other entities.
SortedRows emit_sort_call(std::ostringstream& out,
                          const RuleNode& sys,
                          const std::vector<FilterBinding>& bindings,
                          const std::vector<std::string>& trait_names,
                          const DecoratedProgram& program,
                          const std::unordered_map<std::string, std::string>& cpp_overrides,
                          int indent          = 1,
                          bool permute_anchor = true) {
    auto anchor = primary_sort_trait(sys, program);
    if (sys.order_by.empty() || anchor.empty()) {
        return {};
    }

    const std::string ind(static_cast<size_t>(indent) * 4, ' ');
    const auto key_names = emit_sort_key_extractors(out, sys, bindings, trait_names, program, cpp_overrides, indent);

    const auto filter_cpp_types  = filter_cpp_type_names(sys.filter, program);
    const auto exclude_cpp_types = filter_cpp_type_names(sys.exclude, program);
    const auto snapshot_name     = gen_temp_name("sort_entities", sys.location);
    out << ind << "std::vector<entt::entity> " << snapshot_name << ";\n";
    out << ind << "for (auto entity : registry.view<";
    for (size_t i = 0; i < filter_cpp_types.size(); ++i) {
        out << (i == 0 ? "" : ", ") << filter_cpp_types[i];
    }
    out << ">(";
    if (!exclude_cpp_types.empty()) {
        out << "entt::exclude<";
        for (size_t i = 0; i < exclude_cpp_types.size(); ++i) {
            out << (i == 0 ? "" : ", ") << exclude_cpp_types[i];
        }
        out << ">";
    }
    out << ")) {\n";
    out << ind << "    " << snapshot_name << ".push_back(entity);\n";
    out << ind << "}\n";
    std::vector<std::string> row_keys;
    row_keys.reserve(key_names.size());
    for (const auto& key_name : key_names) {
        row_keys.push_back(key_name + "(cactus_row)");
    }
    // The snapshot is in pool order, so equal keys fall back to creation order.
    emit_keyed_sort(out, sys, snapshot_name, row_keys, indent, true);
    if (permute_anchor) {
        out << ind << "registry.storage<" << anchor << ">().sort_as(" << snapshot_name << ".begin(), "
            << snapshot_name << ".end());\n";
    }
    return {.anchor = anchor, .snapshot = snapshot_name};
}

// Rewrites a vec2/vec3 constructor argument, promoting an `int`-kind result
// to `float` via the same infer_numeric_kind machinery mixed int/float binary
// arithmetic already uses (dsl-vector-expressions). Shared by the generic
// CallExpr fallback (in rewrite_expr below) and the VarAssign-specific vec2
// pretty-printer (in rewrite_stmt) — the two codegen sites that construct
// vec2/vec3 argument lists.
static std::string rewrite_vec_arg(const ExprNode& arg,
                                   const std::vector<std::string>& trait_names,
                                   const DecoratedProgram& program,
                                   const std::unordered_set<std::string>& pointer_aliases,
                                   const std::unordered_map<std::string, std::string>& cpp_overrides,
                                   const PairCodegenScope* pair_scope,
                                   const LocalNumericKinds* local_kinds) {
    auto text = rewrite_expr(arg, trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds);
    if (infer_numeric_kind(arg, trait_names, program, local_kinds) == NumericKind::Int) {
        return "static_cast<float>(" + text + ")";
    }
    return text;
}

// ── Rewrite expression: replace bare field names with comp.field ─────────────

// Comma-joined rewrite_expr(*args[i], ...) for a call/list argument list.
static std::string join_rewritten_args(const std::vector<std::unique_ptr<ExprNode>>& args,
                                       const std::vector<std::string>& trait_names,
                                       const DecoratedProgram& program,
                                       const std::unordered_set<std::string>& pointer_aliases,
                                       const std::unordered_map<std::string, std::string>& cpp_overrides,
                                       const PairCodegenScope* pair_scope,
                                       const LocalNumericKinds* local_kinds = nullptr) {
    std::string result;
    for (size_t i = 0; i < args.size(); ++i) {
        if (i > 0) {
            result += ", ";
        }
        result += rewrite_expr(*args[i], trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds);
    }
    return result;
}

static const std::vector<ResolvedField>* reference_fields(const TypeInfo& type, const DecoratedProgram& program) {
    if (type.kind == TypeKind::TraitRef) {
        const auto* trait = EnttCodegenUtils::find_trait(program, make_canonical_id(*type.symbol_id));
        return trait == nullptr ? nullptr : &trait->fields;
    }
    const auto event = std::ranges::find_if(program.events, [&](const auto& entry) {
        return entry.second.symbol_id == type.symbol_id;
    });
    return event == program.events.end() ? nullptr : &event->second.fields;
}

// The object an inline `arg.field` read reads, so the callee sees the same storage with no copy.
static std::string lower_reference_argument(const ExprNode& arg,
                                            const ResolvedParam& param,
                                            const DecoratedProgram& program,
                                            const std::function<std::string(const ExprNode&)>& lower) {
    const auto* fields = reference_fields(param.type, program);
    const auto read    = fields == nullptr || fields->empty() ? nullptr : reference_field_read(arg, fields->front().name);
    if (read == nullptr) {
        return lower(arg);
    }
    const auto lowered = lower(*read);
    const auto& field  = fields->front().name;
    for (const auto& member : {"." + cpp_escaped(field), "." + field}) {
        if (lowered.ends_with(member)) {
            return lowered.substr(0, lowered.size() - member.size());
        }
    }
    if (const auto arrow = "->" + field; lowered.ends_with(arrow)) {
        return "(*" + lowered.substr(0, lowered.size() - arrow.size()) + ")";
    }
    throw std::runtime_error("cpp-entt backend: cannot pass '" + lowered + "' to parameter '" + param.name + "'");
}

static std::string join_func_args(const std::vector<std::unique_ptr<ExprNode>>& args,
                                  const ResolvedFunc& func,
                                  const DecoratedProgram& program,
                                  const std::function<std::string(const ExprNode&)>& lower) {
    std::string result;
    for (std::size_t index = 0; index < args.size(); ++index) {
        result += index != 0U ? ", " : "";
        const auto* param = index < func.params.size() ? &func.params[index] : nullptr;
        result += param != nullptr && is_reference_type(param->type)
                      ? lower_reference_argument(*args[index], *param, program, lower)
                      : lower(*args[index]);
    }
    return result;
}

static std::string rewrite_stmt(const StmtNode& stmt,
                                int indent,
                                const std::vector<std::string>& trait_names,
                                const DecoratedProgram& program,
                                const std::unordered_set<std::string>& pointer_aliases            = {},
                                bool dispatcher_available                                         = false,
                                const std::unordered_map<std::string, std::string>& cpp_overrides = {},
                                const PairCodegenScope* pair_scope                                = nullptr,
                                LexicalLocalBindings* lexical_locals                              = nullptr,
                                LocalNumericKinds* local_kinds                                    = nullptr);

static std::string rewrite_stmt_block(const std::vector<std::unique_ptr<StmtNode>>& stmts,
                                      int indent,
                                      const std::vector<std::string>& trait_names,
                                      const DecoratedProgram& program,
                                      const std::unordered_set<std::string>& pointer_aliases,
                                      bool dispatcher_available,
                                      const std::unordered_map<std::string, std::string>& cpp_overrides,
                                      const PairCodegenScope* pair_scope,
                                      LexicalLocalBindings& lexical_locals,
                                      LocalNumericKinds& local_kinds);

static std::string trait_cpp_from_entry(const ArchetypeTraitEntry& entry, const DecoratedProgram& program) {
    return EnttCodegenUtils::trait_cpp_name(entry.resolved_trait_id, entry.trait_name, program);
}

static std::string deferred_field_value_name(const FieldAssignment& assignment) {
    return gen_temp_name("field", assignment.location);
}

// Deferred field blocks take their values when the statement runs, so a
// registry-reading call sees the same moment as a trait read.
static void emit_deferred_field_values(std::ostringstream& out,
                                       const std::string& ind,
                                       const std::string& cpp_name,
                                       const std::vector<FieldAssignment>& assignments,
                                       const std::vector<std::string>& trait_names,
                                       const DecoratedProgram& program,
                                       const std::unordered_set<std::string>& pointer_aliases,
                                       const std::unordered_map<std::string, std::string>& cpp_overrides,
                                       const PairCodegenScope* pair_scope) {
    for (const auto& assignment : assignments) {
        out << ind << "decltype(" << cpp_name << "::" << assignment.name << ") "
            << deferred_field_value_name(assignment);
        const auto* literal = std::get_if<LiteralExpr>(&assignment.value->expr);
        if (literal != nullptr && literal->kind == LiteralExpr::Kind::String && literal->value.empty()) {
            out << "{};\n";
        } else {
            out << " = "
                << rewrite_expr(*assignment.value, trait_names, program, pointer_aliases, cpp_overrides, pair_scope)
                << ";\n";
        }
    }
}

static void emit_deferred_override_values(std::ostringstream& out,
                                          const std::string& ind,
                                          const std::vector<ArchetypeTraitEntry>& overrides,
                                          const std::vector<ChildOverrideNode>& child_overrides,
                                          const std::vector<std::string>& trait_names,
                                          const DecoratedProgram& program,
                                          const std::unordered_set<std::string>& pointer_aliases,
                                          const PairCodegenScope* pair_scope) {
    for (const auto& entry : overrides) {
        emit_deferred_field_values(out,
                                   ind,
                                   trait_cpp_from_entry(entry, program),
                                   entry.assignments,
                                   trait_names,
                                   program,
                                   pointer_aliases,
                                   {},
                                   pair_scope);
    }
    for (const auto& child : child_overrides) {
        emit_deferred_override_values(
            out, ind, child.traits, child.children, trait_names, program, pointer_aliases, pair_scope);
    }
}

static const TemplateNode* find_template_definition(const DecoratedProgram& program, const SymbolId& template_id) {
    if (program.ast == nullptr) {
        return nullptr;
    }
    for (const auto& decl : program.ast->declarations) {
        const auto* tmpl = std::get_if<TemplateNode>(&decl);
        if (tmpl != nullptr && tmpl->resolved_template_id == template_id) {
            return tmpl;
        }
    }
    return nullptr;
}

// The arguments of `tmpl`'s range value functions, by its slots in scope at a spawn.
static std::string range_value_arguments(const TemplateNode& tmpl) {
    std::string arguments;
    for (const auto& slot : tmpl.initializers) {
        if (slot.value == nullptr) {
            arguments += (arguments.empty() ? "" : ", ") + initializer_slot_name(slot.index);
        }
    }
    return arguments;
}

// The template's value of an overridden trait before its clamped fields moved into their bounds, when the
// override changes a bound; else empty, and the stored value serves.
static std::string emit_unclamped_node_value(const ArchetypeNodeId& node,
                                             const ArchetypeTraitEntry& override_entry,
                                             const DecoratedProgram& program) {
    const auto* trait = find_ranged_trait(program, override_entry.resolved_trait_id, override_entry.trait_name);
    const auto* tmpl  = find_template_definition(program, node.archetype);
    if (trait == nullptr || tmpl == nullptr) {
        return {};
    }
    const auto moves = [&](const std::optional<ResolvedClampBound>& bound) {
        return bound.has_value() && !bound->let_field.empty() &&
               std::ranges::contains(override_entry.assignments, bound->let_field, &FieldAssignment::name);
    };
    const bool moves_bound = std::ranges::any_of(trait->fields, [&](const ResolvedField& field) {
        return field.clamp.has_value() && (moves(field.clamp->min) || moves(field.clamp->max));
    });
    const auto* carried    = archetype_node_traits(*program.ast, node);
    const bool carries     = carried != nullptr && std::ranges::any_of(*carried, [&](const auto& entry) {
        return find_ranged_trait(program, entry.resolved_trait_id, entry.trait_name) == trait;
    });
    if (!moves_bound || !carries) {
        return {};
    }
    const auto& module = template_creation_module(node.archetype, program);
    return range_value_function_name(module, node.archetype.local_name, node.role_path, trait->name).ref() + "(" +
           range_value_arguments(*tmpl) + ")";
}

// An override is evaluated once at construction, so when the spawned node's
// creation path retains provenance the override belongs to the construction
// data rather than counting as a later mutation. `deferred` overrides read the
// values emit_deferred_override_values hoisted before the command was queued.
static std::string emit_spawn_overrides(const std::string& entity_name,
                                        const std::vector<ArchetypeTraitEntry>& overrides,
                                        int indent,
                                        const std::vector<std::string>& trait_names,
                                        const DecoratedProgram& program,
                                        const std::unordered_set<std::string>& pointer_aliases,
                                        const PairCodegenScope* pair_scope,
                                        const ArchetypeNodeId& node,
                                        bool deferred) {
    const std::string ind(static_cast<std::size_t>(indent) * 4U, ' ');
    const auto origin = EnttPersistenceEmitter::archetype_origin_index(program, node.archetype, node.role_path);
    std::ostringstream out;
    for (const auto& override_entry : overrides) {
        if (override_entry.assignments.empty()) {
            continue;
        }

        const std::string cpp_name      = trait_cpp_from_entry(override_entry, program);
        const std::string existing_name = gen_temp_name("existing", override_entry.location);
        const std::string value_name    = gen_temp_name("override_value", override_entry.location);
        out << ind << "{\n";
        if (const auto unclamped = emit_unclamped_node_value(node, override_entry, program); !unclamped.empty()) {
            out << ind << "    auto " << value_name << " = " << unclamped << ";\n";
        } else {
            out << ind << "    auto* " << existing_name << " = registry.try_get<" << cpp_name << ">(" << entity_name
                << ");\n";
            out << ind << "    auto " << value_name << " = " << existing_name << " ? *" << existing_name << " : "
                << cpp_name << "{};\n";
        }
        for (const auto& assignment : override_entry.assignments) {
            out << ind << "    " << value_name << "." << assignment.name << " = "
                << (deferred ? deferred_field_value_name(assignment)
                             : rewrite_expr(*assignment.value, trait_names, program, pointer_aliases, {}, pair_scope))
                << ";\n";
        }
        out << ind << "    registry.emplace_or_replace<" << cpp_name << ">(" << entity_name << ", " << value_name
            << ");\n";
        if (EnttPersistenceEmitter::node_keeps_construction_copy(
                program, origin, override_entry.resolved_trait_id, override_entry.trait_name)) {
            out << EnttPersistenceEmitter::emit_retain_construction(cpp_name, entity_name, ind + "    ");
        }
        out << ind << "}\n";
    }
    return out.str();
}

// ── Range pre-checks of a spawn ─────────────────────────────────────────────

// The text an override assigns to a field at the check: its hoisted value, or the expression itself.
using OverrideValue = std::function<std::string(const FieldAssignment&)>;

struct NodeRangeChecks {
    std::string module;
    std::string archetype;
    std::string arguments;
    std::string ind;
    const OverrideValue* override_value = nullptr;
    const DecoratedProgram* program     = nullptr;
    std::vector<std::string> conditions;  // one passes_range_check call per checked value
};

static void emit_node_range_check(std::ostringstream& out,
                                  NodeRangeChecks& context,
                                  const std::vector<std::string>& role_path,
                                  const ResolvedTrait& trait,
                                  const ArchetypeTraitEntry& entry,
                                  bool carried,
                                  const ArchetypeTraitEntry* override_entry) {
    const auto cpp = EnttCodegenUtils::trait_cpp_name(entry.resolved_trait_id, entry.trait_name, *context.program);
    const auto initial =
        carried ? range_value_function_name(context.module, context.archetype, role_path, trait.name).ref() + "(" +
                      context.arguments + ")"
                : cpp + "{}";
    const auto value = "cactus_gen_range_value_" + std::to_string(context.conditions.size());
    out << context.ind << "    auto " << value << " = " << initial << ";\n";
    if (override_entry != nullptr) {
        for (const auto& assignment : override_entry->assignments) {
            out << context.ind << "    " << value << "." << cpp_escaped(assignment.name) << " = "
                << (*context.override_value)(assignment) << ";\n";
        }
    }
    context.conditions.push_back(emit_range_check_passes(trait, value));
}

// NOLINTNEXTLINE(misc-no-recursion) -- walks the spawned template's child tree
static void emit_node_range_checks(std::ostringstream& out,
                                   NodeRangeChecks& context,
                                   const std::vector<ArchetypeTraitEntry>& traits,
                                   const std::vector<ChildArchetypeNode>& children,
                                   const std::vector<ArchetypeTraitEntry>& overrides,
                                   const std::vector<ChildOverrideNode>& child_overrides,
                                   std::vector<std::string>& role_path) {
    const auto ranged = [&](const ArchetypeTraitEntry& entry) {
        return find_ranged_trait(*context.program, entry.resolved_trait_id, entry.trait_name);
    };
    const auto override_of = [&](const ResolvedTrait* trait) -> const ArchetypeTraitEntry* {
        const auto found = std::ranges::find_if(overrides, [&](const auto& entry) { return ranged(entry) == trait; });
        return found == overrides.end() ? nullptr : &*found;
    };
    std::vector<const ResolvedTrait*> carried;
    for (const auto& entry : traits) {
        if (const auto* trait = ranged(entry)) {
            carried.push_back(trait);
            emit_node_range_check(out, context, role_path, *trait, entry, true, override_of(trait));
        }
    }
    for (const auto& entry : overrides) {
        if (const auto* trait = ranged(entry); trait != nullptr && !std::ranges::contains(carried, trait)) {
            emit_node_range_check(out, context, role_path, *trait, entry, false, &entry);
        }
    }
    static const std::vector<ArchetypeTraitEntry> NO_TRAITS;
    static const std::vector<ChildOverrideNode> NO_CHILDREN;
    for (const auto& child : children) {
        const auto found = std::ranges::find(child_overrides, child.role, &ChildOverrideNode::role);
        const bool has   = found != child_overrides.end();
        role_path.push_back(child.role);
        emit_node_range_checks(out,
                               context,
                               child.traits,
                               child.children,
                               has ? found->traits : NO_TRAITS,
                               has ? found->children : NO_CHILDREN,
                               role_path);
        role_path.pop_back();
    }
}

// `const bool <ok> = ...;`: whether every ranged trait the spawned tree would carry, with the
// site's overrides applied, passes its check. Empty when the spawn makes no ranged value.
static std::string emit_spawn_range_precheck(const SymbolId& template_id,
                                             const std::vector<ArchetypeTraitEntry>& root_overrides,
                                             const std::vector<ChildOverrideNode>& child_overrides,
                                             const std::string& ok_name,
                                             const std::string& ind,
                                             const OverrideValue& override_value,
                                             const DecoratedProgram& program) {
    const auto* tmpl = find_template_definition(program, template_id);
    if (tmpl == nullptr) {
        return {};
    }
    NodeRangeChecks context{.module         = template_creation_module(template_id, program),
                            .archetype      = template_id.local_name,
                            .arguments      = range_value_arguments(*tmpl),
                            .ind            = ind,
                            .override_value = &override_value,
                            .program        = &program,
                            .conditions     = {}};
    std::ostringstream values;
    std::vector<std::string> role_path;
    emit_node_range_checks(values, context, tmpl->traits, tmpl->children, root_overrides, child_overrides, role_path);
    if (context.conditions.empty()) {
        return {};
    }
    // `&&` stops at the first failure, so one spawn reports one fault.
    return ind + "const bool " + ok_name + " = [&]() {\n" + values.str() + ind + "    return " +
           join_strings(context.conditions, " && ") + ";\n" + ind + "}();\n";
}

// `precheck`, then `on_fail` when it failed. Empty when the spawn makes no ranged value.
static std::string emit_spawn_range_guard(const std::string& precheck,
                                          const std::string& ok_name,
                                          const std::string& ind,
                                          const std::string& on_fail) {
    if (precheck.empty()) {
        return {};
    }
    return precheck + ind + "if (!" + ok_name + ") { " + on_fail + " }\n";
}

static const FieldAssignment* find_parent_value(const std::vector<FieldAssignment>& assignments) {
    const auto parent = std::ranges::find(assignments, "parent", &FieldAssignment::name);
    return parent == assignments.end() ? nullptr : &*parent;
}

static const FieldAssignment* find_parent_value(const std::vector<ArchetypeTraitEntry>& traits) {
    const auto entry = std::ranges::find_if(traits, [](const ArchetypeTraitEntry& trait) {
        return trait.resolved_trait_id.has_value() && is_hierarchy_trait(*trait.resolved_trait_id);
    });
    return entry == traits.end() ? nullptr : find_parent_value(entry->assignments);
}

// The owner comes from the override, or from the template, whose parameters the spawn has bound to slots.
// A spawn that a check may refuse tells nothing: the round then counts the carrier as staying.
static std::string spawn_effect(const DecoratedProgram& program,
                                const SymbolId& template_id,
                                const std::vector<ArchetypeTraitEntry>& overrides,
                                const std::string& spawned,
                                const std::vector<std::string>& trait_names,
                                bool range_checked) {
    if (range_checked || !EnttCodegenUtils::single_traits_of(program, template_id).empty()) {
        return "";
    }
    std::string owner = "entt::null";
    if (const auto* given = find_parent_value(overrides); given != nullptr) {
        owner = deferred_field_value_name(*given);
    } else if (const auto* node = find_template_definition(program, template_id); node != nullptr) {
        if (const auto* fixed = find_parent_value(node->traits); fixed != nullptr) {
            owner = rewrite_expr(*fixed->value, trait_names, program, {}, {}, nullptr);
        }
    }
    return EnttCodegenUtils::command_effect(program, std::format(".subject = {}, .parent = {}", spawned, owner));
}

static const ResolvedTrait* find_single_trait(const DecoratedProgram& program,
                                              const std::optional<SymbolId>& resolved,
                                              const std::string& spelling) {
    const auto* trait = EnttCodegenUtils::find_trait(program, resolved, spelling);
    return trait != nullptr && trait->is_single ? trait : nullptr;
}

// For a change that applies at once: one check per trait that `receiver` may get it.
static std::vector<std::string> single_now_checks(const std::vector<const ResolvedTrait*>& singles,
                                                  const std::string& receiver) {
    std::vector<std::string> admits;
    admits.reserve(singles.size());
    for (const auto* trait : singles) {
        admits.push_back(std::format("cactus::runtime::entt_backend::admits_single_now<{}>(registry, {}, \"{}\")",
                                     EnttCodegenUtils::trait_cpp_name(*trait->symbol_id),
                                     receiver,
                                     trait->name));
    }
    return admits;
}

// Skips an immediate spawn of `template_id` that would make a second carrier.
static std::string emit_single_spawn_now_guard(const SymbolId& template_id,
                                               const std::string& ind,
                                               const std::string& on_fail,
                                               const DecoratedProgram& program) {
    const auto admits =
        single_now_checks(EnttCodegenUtils::single_traits_of(program, template_id), "entt::entity{entt::null}");
    if (admits.empty()) {
        return {};
    }
    const auto refused = admits.size() == 1 ? "!" + admits.front() : "!(" + join_strings(admits, " && ") + ")";
    return ind + "if (" + refused + ") { " + on_fail + " }\n";
}

static OverrideValue spawn_override_value(bool deferred,
                                          const std::vector<std::string>& trait_names,
                                          const DecoratedProgram& program,
                                          const std::unordered_set<std::string>& pointer_aliases,
                                          const PairCodegenScope* pair_scope) {
    return [=, &trait_names, &program, &pointer_aliases](const FieldAssignment& assignment) {
        return deferred ? deferred_field_value_name(assignment)
                        : rewrite_expr(*assignment.value, trait_names, program, pointer_aliases, {}, pair_scope);
    };
}

// ── Hierarchical spawn expansion (dsl-hierarchical-entity-templates D9) ─────

static const TemplateNode* find_template_node(const DecoratedProgram& program,
                                                                     const SymbolId& template_id) {
    const auto* tmpl = find_template_definition(program, template_id);
    return tmpl != nullptr && !tmpl->children.empty() ? tmpl : nullptr;
}

// Spawn sites with child overrides expand the tree inline: create each node
// via its per-node helper in parent-first preorder, emplace Parent on non-root
// nodes, and apply that node's overrides in handler scope.
static void emit_spawn_child_expansion(std::ostringstream& out,
                                       const std::string& template_module,
                                       const std::string& template_local_name,
                                       const SymbolId& archetype,
                                       const std::vector<ChildArchetypeNode>& children,
                                       const std::vector<ChildOverrideNode>& overrides,
                                       const std::string& parent_var,
                                       const std::string& var_prefix,
                                       std::vector<std::string>& role_path,
                                       const std::vector<std::string>& trait_names,
                                       const DecoratedProgram& program,
                                       const std::unordered_set<std::string>& pointer_aliases,
                                       const PairCodegenScope* pair_scope,
                                       const std::string& arguments,
                                       bool deferred) {
    static const std::vector<ChildOverrideNode> NO_OVERRIDES;
    std::size_t index = 0;
    for (const auto& child : children) {
        const std::string var = var_prefix + "_" + std::to_string(index);
        role_path.push_back(child.role);
        out << "    auto " << var << " = "
            << archetype_node_create_function_name(template_module, template_local_name, role_path).ref() << "(registry"
            << arguments << ");\n";
        {
            const std::string parent_cpp = EnttCodegenUtils::trait_cpp_name("Parent", program);
            out << "    registry.emplace_or_replace<" << parent_cpp << ">(" << var << ", " << parent_cpp
                << "{.parent = " << parent_var << "});\n";
        }

        const ChildOverrideNode* override_node = nullptr;
        for (const auto& candidate : overrides) {
            if (candidate.role == child.role) {
                override_node = &candidate;
                break;
            }
        }
        if (override_node != nullptr) {
            out << emit_spawn_overrides(var,
                                        override_node->traits,
                                        1,
                                        trait_names,
                                        program,
                                        pointer_aliases,
                                        pair_scope,
                                        {.archetype = archetype, .role_path = role_path},
                                        deferred);
        }

        emit_spawn_child_expansion(out,
                                   template_module,
                                   template_local_name,
                                   archetype,
                                   child.children,
                                   override_node != nullptr ? override_node->children : NO_OVERRIDES,
                                   var,
                                   var,
                                   role_path,
                                   trait_names,
                                   program,
                                   pointer_aliases,
                                   pair_scope,
                                   arguments,
                                   deferred);
        role_path.pop_back();
        ++index;
    }
}

static std::string emit_template_bindings(std::ostringstream& out,
                                          const TemplateArguments& arguments,
                                          const std::string& indent,
                                          const std::vector<std::string>& trait_names,
                                          const DecoratedProgram& program,
                                          const std::unordered_set<std::string>& pointer_aliases,
                                          const PairCodegenScope* pair_scope);

static std::string emit_hierarchical_spawn_expansion(const SymbolId& template_id,
                                                     const std::vector<ArchetypeTraitEntry>& root_overrides,
                                                     const std::vector<ChildOverrideNode>& child_overrides,
                                                     const TemplateNode& template_node,
                                                     const TemplateArguments& bindings,
                                                     const std::vector<std::string>& trait_names,
                                                     const DecoratedProgram& program,
                                                     const std::unordered_set<std::string>& pointer_aliases,
                                                     const SourceLocation& location,
                                                     const PairCodegenScope* pair_scope = nullptr) {
    std::ostringstream out;
    std::vector<std::string> role_path;
    const bool is_local_tmpl      = program.pub_templates.contains(template_id.local_name) ||
                                    program.non_pub_templates.contains(template_id.local_name);
    const std::string tmpl_module = is_local_tmpl ? program.module_name : template_id.module.name;
    const std::string& tmpl_local = template_id.local_name;
    out << "([&]() {\n";
    emit_template_bindings(out, bindings, "    ", trait_names, program, pointer_aliases, pair_scope);
    std::string arguments;
    for (const auto& slot : template_node.initializers) {
        arguments += ", " + initializer_slot_name(slot.index);
        if (slot.value != nullptr) {
            out << "    [[maybe_unused]] " << (EnttCodegenUtils::owns_memory(slot.type) ? "" : "const ")
                << EnttCodegenUtils::value_type_to_cpp(slot.type) << " " << initializer_slot_name(slot.index) << " = "
                << rewrite_expr(*slot.value, trait_names, program, pointer_aliases, {}, pair_scope) << ";\n";
        }
    }
    const bool graph_runtime = !program.execution_graph.phases.empty();
    // "spawned"/"committed" are arbitrary-looking, ordinary-sounding names a DSL author could
    // plausibly bind via `let`; mangle them so an override expression referencing such a
    // variable can't be captured by these compiler-internal declarations (same class of bug as
    // the target/parent self-reference cases above).
    const std::string spawned_name   = gen_temp_name("spawned", location);
    const std::string committed_name = gen_temp_name("committed", location);
    const auto overrides             = [&](const std::string& entity_name, int indent) {
        return emit_spawn_overrides(entity_name,
                                    root_overrides,
                                    indent,
                                    trait_names,
                                    program,
                                    pointer_aliases,
                                    pair_scope,
                                    {.archetype = template_id, .role_path = {}},
                                    graph_runtime);
    };
    const std::string ranges_ok = gen_temp_name("ranges_ok", location);
    const auto precheck         = [&](const std::string& ind) {
        return emit_spawn_range_precheck(template_id,
                                         root_overrides,
                                         child_overrides,
                                         ranges_ok,
                                         ind,
                                         spawn_override_value(graph_runtime, trait_names, program, pointer_aliases, pair_scope),
                                         program);
    };
    const std::string checks = precheck(graph_runtime ? "            " : "    ");
    if (graph_runtime) {
        emit_deferred_override_values(
            out, "    ", root_overrides, child_overrides, trait_names, program, pointer_aliases, pair_scope);
        out << "    auto " << spawned_name << " = cactus::runtime::entt_backend::generated_reserve_entity(registry);\n";
        out << "    cactus::runtime::entt_backend::generated_queue_structural_command(\n";
        out << "        cactus::runtime::entt_backend::StructuralCommand::Kind::Spawn,\n";
        out << "        [=](entt::registry& registry) mutable {\n";
        out << emit_spawn_range_guard(checks, ranges_ok, "            ", "return;");
        out << EnttCodegenUtils::emit_single_spawn_guard(program, template_id, spawned_name, "            ");
        out << "            auto " << committed_name << " = "
            << archetype_node_create_at_function_name(tmpl_module, tmpl_local, role_path).ref() << "(registry, "
            << spawned_name << arguments << ");\n";
        out << overrides(committed_name, 3);
    } else {
        out << emit_spawn_range_guard(checks, ranges_ok, "    ", "return entt::entity{entt::null};");
        out << emit_single_spawn_now_guard(template_id, "    ", "return entt::entity{entt::null};", program);
        out << "    auto " << spawned_name << " = "
            << archetype_node_create_function_name(tmpl_module, tmpl_local, role_path).ref() << "(registry" << arguments
            << ");\n";
        out << overrides(spawned_name, 1);
    }
    emit_spawn_child_expansion(out,
                               tmpl_module,
                               tmpl_local,
                               template_id,
                               template_node.children,
                               child_overrides,
                               graph_runtime ? committed_name : spawned_name,
                               "child",
                               role_path,
                               trait_names,
                               program,
                               pointer_aliases,
                               pair_scope,
                               arguments,
                               graph_runtime);
    if (graph_runtime) {
        out << "        }"
            << spawn_effect(program, template_id, root_overrides, spawned_name, trait_names, !checks.empty()) << ");\n";
    }
    out << "    return " << spawned_name << ";\n";
    out << "})()";
    return out.str();
}

static std::string emit_template_bindings(std::ostringstream& out,
                                          const TemplateArguments& arguments,
                                          const std::string& indent,
                                          const std::vector<std::string>& trait_names,
                                          const DecoratedProgram& program,
                                          const std::unordered_set<std::string>& pointer_aliases,
                                          const PairCodegenScope* pair_scope) {
    for (const auto& binding : arguments.bindings) {
        // A command captures the slot; a const string there would be copied when the command moves.
        out << indent << (EnttCodegenUtils::owns_memory(binding.type) ? "" : "const ")
            << EnttCodegenUtils::value_type_to_cpp(binding.type) << " " << initializer_slot_name(binding.index) << " = "
            << rewrite_expr(*binding.value, trait_names, program, pointer_aliases, {}, pair_scope) << ";\n";
    }
    // Bindings are written in evaluation order (explicit arguments first, then
    // defaults); the callee declares its slots in parameter order, so the call
    // must pass them sorted by slot index rather than by binding position.
    std::vector<std::size_t> indices;
    indices.reserve(arguments.bindings.size());
    for (const auto& binding : arguments.bindings) {
        indices.push_back(binding.index);
    }
    std::ranges::sort(indices);
    std::string values;
    for (const auto index : indices) {
        values += ", " + initializer_slot_name(index);
    }
    return values;
}

static std::string emit_spawn_expression(const SpawnExpr& spawn,
                                         const std::vector<std::string>& trait_names,
                                         const DecoratedProgram& program,
                                         const std::unordered_set<std::string>& pointer_aliases,
                                         const PairCodegenScope* pair_scope = nullptr) {
    const SymbolId tmpl_id = spawn.resolved_template_id.has_value()
                                 ? *spawn.resolved_template_id
                                 : make_symbol_id(SymbolKind::Template, program.module_name, spawn.template_name);
    if (!spawn.child_overrides.empty()) {
        if (const auto* node = find_template_node(program, tmpl_id)) {
            return emit_hierarchical_spawn_expansion(tmpl_id,
                                                     spawn.overrides,
                                                     spawn.child_overrides,
                                                     *node,
                                                     spawn.arguments,
                                                     trait_names,
                                                     program,
                                                     pointer_aliases,
                                                     spawn.location,
                                                     pair_scope);
        }
    }
    std::ostringstream out;
    const std::string spawned_name = gen_temp_name("spawned", spawn.location);
    out << "([&]() {\n";
    const auto arguments =
        emit_template_bindings(out, spawn.arguments, "    ", trait_names, program, pointer_aliases, pair_scope);
    const bool graph_runtime = !program.execution_graph.phases.empty();
    const auto overrides     = [&](int indent) {
        return emit_spawn_overrides(spawned_name,
                                    spawn.overrides,
                                    indent,
                                    trait_names,
                                    program,
                                    pointer_aliases,
                                    pair_scope,
                                    {.archetype = tmpl_id, .role_path = {}},
                                    graph_runtime);
    };
    const std::string ranges_ok = gen_temp_name("ranges_ok", spawn.location);
    const auto precheck         = [&](const std::string& ind) {
        return emit_spawn_range_precheck(tmpl_id,
                                         spawn.overrides,
                                         {},
                                         ranges_ok,
                                         ind,
                                         spawn_override_value(graph_runtime, trait_names, program, pointer_aliases, pair_scope),
                                         program);
    };
    if (graph_runtime) {
        emit_deferred_override_values(
            out, "    ", spawn.overrides, {}, trait_names, program, pointer_aliases, pair_scope);
        out << "    auto " << spawned_name << " = cactus::runtime::entt_backend::generated_reserve_entity(registry);\n";
        out << "    cactus::runtime::entt_backend::generated_queue_structural_command(\n";
        out << "        cactus::runtime::entt_backend::StructuralCommand::Kind::Spawn,\n";
        out << "        [=](entt::registry& registry) mutable {\n";
        const auto checks = precheck("            ");
        out << emit_spawn_range_guard(checks, ranges_ok, "            ", "return;");
        out << EnttCodegenUtils::emit_single_spawn_guard(program, tmpl_id, spawned_name, "            ");
        out << "            " << template_create_at_ref(tmpl_id, program) << "(registry, " << spawned_name << arguments
            << ");\n";
        out << overrides(3);
        out << "        }"
            << spawn_effect(program, tmpl_id, spawn.overrides, spawned_name, trait_names, !checks.empty()) << ");\n";
    } else {
        out << emit_spawn_range_guard(precheck("    "), ranges_ok, "    ", "return entt::entity{entt::null};");
        out << emit_single_spawn_now_guard(tmpl_id, "    ", "return entt::entity{entt::null};", program);
        out << "    auto " << spawned_name << " = " << template_create_ref(tmpl_id, program) << "(registry" << arguments
            << ");\n";
        out << overrides(1);
    }
    out << "    return " << spawned_name << ";\n";
    out << "})()";
    return out.str();
}

// ── Query call lowering ─────────────────────────────────────────────────────

// Build "<T1, T2>(entt::exclude<N1, N2>)" from filter predicates.
// prepend_include must already be the canonical C++ name; predicate names are
// resolved to canonical C++ names when program is provided.
static std::string build_view_suffix(const std::vector<QueryFilterPredicate>& filters,
                                     const std::string& prepend_include = {},
                                     const DecoratedProgram* program    = nullptr) {
    auto to_cpp = [&](const QueryFilterPredicate& f) -> std::string {
        if (program != nullptr) {
            return EnttCodegenUtils::trait_cpp_name(f.resolved_trait_id, f.trait_name, *program);
        }
        if (f.resolved_trait_id.has_value()) {
            return EnttCodegenUtils::trait_cpp_name(*f.resolved_trait_id);
        }
        return f.trait_name;
    };
    std::string include_list = prepend_include;
    std::string exclude_list;
    for (const auto& f : filters) {
        const std::string cpp_name = to_cpp(f);
        if (f.negated) {
            if (!exclude_list.empty()) {
                exclude_list += ", ";
            }
            exclude_list += cpp_name;
        } else if (cpp_name != prepend_include) {
            if (!include_list.empty()) {
                include_list += ", ";
            }
            include_list += cpp_name;
        }
    }
    std::string result = "<" + include_list + ">(";
    if (!exclude_list.empty()) {
        result += "entt::exclude<" + exclude_list + ">";
    }
    result += ")";
    return result;
}

static std::string find_named_arg_value(const std::vector<FieldAssignment>& named_args,
                                        const std::string& name,
                                        const auto& emit_arg) {
    for (const auto& a : named_args) {
        if (a.name == name) {
            return emit_arg(*a.value);
        }
    }
    return "/* missing:" + name + " */";
}

// The view of the children a query.children call can yield.
static std::string hierarchy_child_view(const QueryCallExpr& qcall, const DecoratedProgram& program) {
    return "registry.view" +
           build_view_suffix(qcall.filters, EnttCodegenUtils::trait_cpp_name("Parent", program), &program);
}

// The arguments a hierarchy_preorder or hierarchy_postorder call passes to hierarchy_order.
static std::string hierarchy_order_args(const QueryCallExpr& qcall,
                                        const std::string& func_name,
                                        const DecoratedProgram& program) {
    return "registry, " + EnttCodegenUtils::hierarchy_index_expr(program) + ", registry.view" +
           build_view_suffix(qcall.filters, {}, &program) + ", " +
           (func_name == "hierarchy_postorder" ? "true" : "false");
}

static std::string lower_ecs_query_call(const QueryCallExpr& qcall,
                                        const std::string& func_name,
                                        const auto& emit_arg,
                                        const DecoratedProgram& program) {
    if (func_name == "children") {
        const std::string of_expr = find_named_arg_value(qcall.named_args, "of", emit_arg);
        return "cactus::runtime::entt_backend::hierarchy_children(registry, " +
               EnttCodegenUtils::hierarchy_index_expr(program) + ", " + of_expr + ", " +
               hierarchy_child_view(qcall, program) + ")";
    }
    if (func_name == "hierarchy_preorder" || func_name == "hierarchy_postorder") {
        return "cactus::runtime::entt_backend::hierarchy_order(" + hierarchy_order_args(qcall, func_name, program) +
               ")";
    }
    if (func_name == "parent") {
        // of_expr is arbitrary rewritten DSL text (very plausibly the bare identifier `parent`,
        // given the traversal this query performs) — the Parent-component pointer must be bound
        // to a name that cannot collide with it, or the declaration below becomes
        // self-referential.
        const std::string of_expr     = find_named_arg_value(qcall.named_args, "of", emit_arg);
        const std::string parent_cpp  = EnttCodegenUtils::trait_cpp_name("Parent", program);
        const std::string parent_comp = gen_temp_name("parent_component", qcall.location);
        return "[&]{ if (auto* " + parent_comp + " = registry.try_get<" + parent_cpp + ">(" + of_expr + "); " +
               parent_comp + " != nullptr) { return " + parent_comp + "->parent; } return entt::entity{entt::null}; }()";
    }
    return "/* unsupported std.query func: " + func_name + " */";
}

// The sibling-local (z_index, creation ordinal) stacking order behind
// ComputedLayout.draw_order. It is a std.ui function, not a sortable std.query,
// so std.query stays free of widget z-index policy.
static std::string lower_ui_query_call(const QueryCallExpr& qcall,
                                       const std::string& func_name,
                                       const auto& emit_arg,
                                       const DecoratedProgram& program) {
    if (func_name == "stacking_order") {
        const std::string of_expr  = find_named_arg_value(qcall.named_args, "of", emit_arg);
        const std::string node_cpp = EnttCodegenUtils::trait_cpp_name("std.ui.Node", program);
        const std::string callee   = reads_paint_order_cache()
                                         ? "cactus_paint_order.order_of("
                                         : "cactus::runtime::entt_backend::hierarchy_stacking_order(";
        return callee + "registry, " + EnttCodegenUtils::hierarchy_index_expr(program) + ", registry.view<" +
               node_cpp + ">(), " + of_expr + ", [&](entt::entity e) { return registry.get<" + node_cpp +
               ">(e).z_index; })";
    }
    return "/* unsupported std.ui func: " + func_name + " */";
}

struct QueryTarget {
    std::string module;
    std::string function;
};

// Without a resolved callee, the modules whose `use` the call's qualifier matches, in declaration order.
static std::vector<QueryTarget> unresolved_query_targets(const QueryCallExpr& qcall, const DecoratedProgram& program) {
    std::vector<QueryTarget> targets;
    const auto* member = qcall.callee == nullptr ? nullptr : std::get_if<MemberExpr>(&qcall.callee->expr);
    if (member == nullptr || program.ast == nullptr) {
        return targets;
    }
    for (const auto& decl : program.ast->declarations) {
        const auto* use_node = std::get_if<UseNode>(&decl);
        if (use_node == nullptr) {
            continue;
        }
        const auto* ident  = std::get_if<IdentExpr>(&member->object->expr);
        const bool matches = use_node->alias.has_value() ? ident != nullptr && ident->name == *use_node->alias
                                                         : dotted_name_of(*member->object) == use_node->module_name;
        if (matches) {
            targets.push_back({.module = use_node->module_name, .function = member->member});
        }
    }
    return targets;
}

// The std.query function a call names, if it names one.
static std::optional<std::string> std_query_function(const QueryCallExpr& qcall, const DecoratedProgram& program) {
    if (qcall.resolved_callee_id.has_value()) {
        return qcall.resolved_callee_id->module.name == "std.query"
                   ? std::optional{qcall.resolved_callee_id->local_name}
                   : std::nullopt;
    }
    for (const auto& target : unresolved_query_targets(qcall, program)) {
        if (target.module == "std.query") {
            return target.function;
        }
    }
    return std::nullopt;
}

static std::string lower_query_by_module(const auto& qcall,
                                         const DecoratedProgram& program,
                                         const auto& emit_arg,
                                         const std::string& module,
                                         const std::string& func_name) {
    if (module == "std.query") {
        return lower_ecs_query_call(qcall, func_name, emit_arg, program);
    }
    if (module == "std.ui") {
        return lower_ui_query_call(qcall, func_name, emit_arg, program);
    }
    return {};
}

static std::string lower_query_call_expr(const QueryCallExpr& qcall,
                                         const DecoratedProgram& program,
                                         const auto& emit_arg) {
    if (!qcall.resolved_callee_id.has_value()) {
        for (const auto& target : unresolved_query_targets(qcall, program)) {
            auto result = lower_query_by_module(qcall, program, emit_arg, target.module, target.function);
            if (!result.empty()) {
                return result;
            }
        }
        return "/* unresolved query call */";
    }
    const std::string& module    = qcall.resolved_callee_id->module.name;
    const std::string& func_name = qcall.resolved_callee_id->local_name;
    auto result                  = lower_query_by_module(qcall, program, emit_arg, module, func_name);
    if (!result.empty()) {
        return result;
    }
    return "/* unrecognized query module: " + module + " */";
}

// A relation test argument that is the same for every tuple of the pass.
static bool fixed_relation_end(const ExprNode& argument) {
    if (std::holds_alternative<LiteralExpr>(argument.expr)) {
        return true;
    }
    const auto* ident = std::get_if<IdentExpr>(&argument.expr);
    return ident != nullptr && (ident->resolved_entity_id.has_value() || ident->resolved_const_id.has_value());
}

static bool outer_relation_end(const ExprNode& argument, const PairCodegenScope* pair_scope) {
    const auto* ident = std::get_if<IdentExpr>(&argument.expr);
    return ident != nullptr && pair_scope != nullptr && !pair_scope->bindings.empty() &&
           ident->name == pair_scope->bindings.front().binding_name;
}

// A keyed derived relation caches one search per key, so the key is the end
// that changes least often: a fixed value, then the outer binding, else `to`.
static bool keys_by_from(const RelationTestExpr& test, const PairCodegenScope* pair_scope) {
    if (fixed_relation_end(*test.from) || fixed_relation_end(*test.to)) {
        return fixed_relation_end(*test.from);
    }
    return outer_relation_end(*test.from, pair_scope);
}

// `R(x, y)` is a pair lookup; `R(x, _)` and `R(_, y)` look up one end's index.
static std::string lower_relation_test(const RelationTestExpr& test,
                                       const DecoratedProgram& program,
                                       const PairCodegenScope* pair_scope,
                                       const std::function<std::string(const ExprNode&)>& rewrite) {
    const auto store = EnttCodegenUtils::relation_reader_cpp(program, test.relation);
    if (test.from == nullptr) {
        return store + ".has_to(" + rewrite(*test.to) + ")";
    }
    if (test.to == nullptr) {
        return store + ".has_from(" + rewrite(*test.from) + ")";
    }
    const auto* declaration = EnttCodegenUtils::find_relation(program, test.relation);
    const bool keyed        = declaration != nullptr && declaration->derived_by_key();
    const auto lookup       = !keyed ? ".contains(" : keys_by_from(test, pair_scope) ? ".contains_by_from(" : ".contains_by_to(";
    return store + lookup + rewrite(*test.from) + ", " + rewrite(*test.to) + ")";
}

// An immediately invoked lambda evaluates the subject once and only the selected arm.
// Semantic analysis guarantees exhaustiveness, so the last arm needs no test.
static std::string lower_match_expr(const MatchExpr& match_expr,
                                    const std::function<std::string(const ExprNode&)>& rewrite) {
    const auto subject = gen_temp_name("match_subject", match_expr.location);
    const auto subject_value = rewrite(*match_expr.subject) + (match_expr.on_state_slot ? ".index" : "");
    std::string lowered = std::string("[&]()") + (has_literal_string_result(match_expr) ? " -> std::string" : "") +
                          " { const auto " + subject + " = " + subject_value + "; ";
    if (match_expr.on_state_slot) {
        lowered += "switch (" + subject + ") { ";
    }
    for (std::size_t index = 0; index < match_expr.arms.size(); ++index) {
        const auto& arm      = match_expr.arms[index];
        const auto selected = "return " + rewrite(*arm.body) + "; ";
        const bool last     = index + 1 == match_expr.arms.size() || is_wildcard_pattern(*arm.pattern);
        if (match_expr.on_state_slot) {
            lowered += last ? "default: { " : "case " + std::to_string(*arm.state_variant) + ": { ";
            lowered += selected;
            lowered += "} ";
        } else if (last) {
            lowered += selected;
        } else {
            lowered += "if (" + subject + " == " + rewrite(*arm.pattern) + ") { ";
            lowered += selected;
            lowered += "} ";
        }
        if (last) {
            break;
        }
    }
    return lowered + (match_expr.on_state_slot ? "} }()" : "}()");
}

// `X[T].a.b`: the named slot reference or the pair binding's component, then
// the field path. A color field's channel reads as a normalized float.
// `x.f[T].a` reads the link target's T, which a holder a pass sees always carries.
static std::string lower_trait_field_path(const TraitAccessExpr& access,
                                          const std::vector<std::string>& fields,
                                          const DecoratedProgram& program,
                                          const PairCodegenScope* pair_scope,
                                          const std::function<std::string(const ExprNode&)>& rewrite) {
    const auto& resolved = access.link_target.has_value() ? access.link_target : access.resolved_trait_id;
    if (!resolved.has_value()) {
        throw CodegenError(access.location, "unresolved trait access '" + access.trait_name + "' reached code generation");
    }
    const auto& trait_id = *resolved;
    std::string base;
    if (access.link_target.has_value()) {
        const auto* plan    = AccumulationScope::active();
        const bool settles  = !fields.empty() && plan != nullptr && plan->buffered({.trait = trait_id, .field = fields.front()});
        base = "registry.get<" + std::string(settles ? "" : "const ") + EnttCodegenUtils::trait_cpp_name(trait_id) + ">(" +
               rewrite(*access.object) + ")";
    } else if (const auto named = access.named_ref(); named.has_value()) {
        base = EnttCodegenUtils::named_trait_ref_name(*named);
    } else {
        const auto* ident   = std::get_if<IdentExpr>(&access.object->expr);
        const auto* binding = ident != nullptr && pair_scope != nullptr ? pair_scope->find(ident->name) : nullptr;
        if (binding == nullptr) {
            throw CodegenError(access.location, "trait access '" + access.trait_name + "' has no named entity or pair binding");
        }
        const auto* plan = AccumulationScope::active();
        const bool settles =
            !fields.empty() && plan != nullptr && plan->buffered({.trait = trait_id, .field = fields.front()});
        const auto hoisted = std::ranges::find(binding->hoisted, trait_id);
        if (!binding->writable && !settles && hoisted != binding->hoisted.end()) {
            base = hoisted_read_name(*binding, static_cast<std::size_t>(hoisted - binding->hoisted.begin()));
        } else {
            base = "registry.get<" + std::string(binding->writable || settles ? "" : "const ") +
                   EnttCodegenUtils::trait_cpp_name(trait_id, access.trait_name, program) + ">(" + ident->name + ")";
        }
    }
    for (const auto& field : fields) {
        base += "." + cpp_escaped(field);
    }
    return base;
}

// ── Cells of dimensioned traits ─────────────────────────────────────────────

// The trait a cell access names, when it is a dimensioned trait of the program.
static const ResolvedTrait* cell_trait(const TraitAccessExpr& access, const DecoratedProgram& program) {
    if (!access.cell || !access.resolved_trait_id.has_value()) {
        return nullptr;
    }
    const auto* trait = EnttCodegenUtils::find_trait(program, make_canonical_id(*access.resolved_trait_id));
    return trait != nullptr && trait->is_dimensioned() ? trait : nullptr;
}

// A pointer to the table a cell access reaches, null when its carrier lacks it.
static std::string cell_table_pointer(const TraitAccessExpr& access,
                                      const DecoratedProgram& program,
                                      const std::function<std::string(const ExprNode&)>& rewrite) {
    const auto cpp = EnttCodegenUtils::trait_cpp_name(*access.resolved_trait_id, access.trait_name, program);
    if (access.short_form) {
        return "cactus::runtime::entt_backend::single_table<" + cpp + ">(registry)";
    }
    if (const auto named = access.named_ref(); named.has_value()) {
        return "&" + EnttCodegenUtils::named_trait_ref_name(*named);
    }
    const auto entity = access.carrier_self ? std::string("entity") : rewrite(*access.object);
    return "registry.try_get<" + cpp + ">(" + entity + ")";
}

// `T::field`: the column of a cell access.
static std::string cell_column(const TraitAccessExpr& access, const std::string& field, const DecoratedProgram& program) {
    return EnttCodegenUtils::trait_cpp_name(*access.resolved_trait_id, access.trait_name, program) +
           "::" + cpp_escaped(field);
}

// `, key...`: the cell of a cell access, one key per dimension.
static std::string cell_keys(const TraitAccessExpr& access,
                             const ResolvedTrait& trait,
                             const std::function<std::string(const ExprNode&)>& rewrite) {
    std::string text;
    for (std::size_t index = 0; index < access.cell_keys.size() && index < trait.dimensions.size(); ++index) {
        text += ", " + cell_codegen::key_cpp(trait.dimensions[index], rewrite(*access.cell_keys[index]));
    }
    return text;
}

// The path after the first field (`.x` of `c.v.x`), if any.
static std::string component_suffix(const std::vector<std::string>& fields) {
    std::string suffix;
    for (std::size_t index = 1; index < fields.size(); ++index) {
        suffix += "." + cpp_escaped(fields[index]);
    }
    return suffix;
}

// `c.carrier`, `c.<dimension>` or `c.<cell field>` of a row's cell alias.
// Each alias names its carrier through its own variable, so `there.carrier == here.carrier` is no self-comparison.
static std::string cell_carrier_variable(const std::string& alias) {
    return "cactus_carrier_" + alias;
}

static std::optional<std::string> lower_cell_alias_read(const MemberExpr& member,
                                                        const cell_codegen::CellScope& scope,
                                                        const cell_codegen::CellAliasCodegen& alias) {
    const auto& trait = *scope.trait;
    if (member.member == "carrier") {
        return cell_carrier_variable(alias.alias);
    }
    if (const auto* dimension = trait.find_dimension(member.member); dimension != nullptr) {
        const auto index = static_cast<std::size_t>(dimension - trait.dimensions.data());
        return cell_codegen::dimension_value_cpp(*dimension, index, "cactus_shape", alias.cell);
    }
    if (trait.find_cell_field(member.member) != nullptr) {
        return alias.alias + "." + cpp_escaped(member.member) + ".get(" + alias.cell + ")";
    }
    return std::nullopt;
}

// A read of a row's cell through its alias, or of any cell through `e[T][...]` or `T[...]`.
static std::optional<std::string> lower_cell_read(const ExprNode& expr,
                                                  const DecoratedProgram& program,
                                                  const std::function<std::string(const ExprNode&)>& rewrite) {
    const auto* member = std::get_if<MemberExpr>(&expr.expr);
    if (member == nullptr) {
        return std::nullopt;
    }
    const auto* scope = cell_codegen::ActiveCellScope::active();
    const auto* owner = std::get_if<IdentExpr>(&member->object->expr);
    const auto* alias = scope == nullptr || owner == nullptr ? nullptr : scope->find(owner->name);
    if (alias != nullptr) {
        return lower_cell_alias_read(*member, *scope, *alias);
    }
    const auto path = trait_field_path(expr);
    if (!path.has_value() || path->second.empty()) {
        return std::nullopt;
    }
    const auto& [access, fields] = *path;
    const auto* trait            = cell_trait(*access, program);
    if (trait == nullptr && access->carrier_self) {
        return "registry.get<const " +
               EnttCodegenUtils::trait_cpp_name(*access->resolved_trait_id, access->trait_name, program) + ">(entity)." +
               cpp_escaped(fields.front()) + component_suffix(fields);
    }
    if (trait == nullptr) {
        return std::nullopt;
    }
    return "cactus::runtime::cell_read(" + cell_table_pointer(*access, program, rewrite) + ", &" +
           cell_column(*access, fields.front(), program) + cell_keys(*access, *trait, rewrite) + ")" +
           component_suffix(fields);
}

// `{ value = column.get(cell); <assign>; column.set(cell, value); }`, or one exact `+=` of a whole field.
static std::string assign_cell_through_alias(const VarAssign& assign,
                                             const cell_codegen::CellAliasCodegen& alias,
                                             const std::string& ind,
                                             const std::string& value) {
    const auto column = alias.alias + "." + cpp_escaped(assign.path.front());
    if (assign.accumulation.has_value() && assign.path.size() == 1 && (assign.op == "+=" || assign.op == "-=")) {
        return ind + column + (assign.op == "-=" ? ".subtract(" : ".accumulate(") + alias.cell + ", " + value + ");\n";
    }
    return ind + "{\n" + ind + "    auto cactus_cell_value = " + column + ".get(" + alias.cell + ");\n" + ind + "    " +
           EnttCodegenUtils::emit_compound_assignment(assign, "cactus_cell_value" + component_suffix(assign.path), value) +
           ";\n" + ind + "    " + column + ".set(" + alias.cell + ", cactus_cell_value);\n" + ind + "}\n";
}

// A write of a cell: through a row's alias, or through `e[T][...]` or `T[...]`.
static std::optional<std::string> lower_cell_assign(const VarAssign& assign,
                                                    const std::string& ind,
                                                    const DecoratedProgram& program,
                                                    const std::function<std::string(const ExprNode&)>& rewrite) {
    const auto* scope = cell_codegen::ActiveCellScope::active();
    const auto* alias = scope == nullptr || assign.target != nullptr ? nullptr : scope->find(assign.name);
    if (alias != nullptr && !assign.path.empty()) {
        if (scope->trait->find_cell_field(assign.path.front()) == nullptr) {
            return std::nullopt;
        }
        return assign_cell_through_alias(assign, *alias, ind, rewrite(*assign.value));
    }
    const auto path = assign.target == nullptr ? std::nullopt : trait_field_path(std::as_const(*assign.target));
    const auto* trait = path.has_value() && !path->second.empty() ? cell_trait(*path->first, program) : nullptr;
    if (trait == nullptr) {
        return std::nullopt;
    }
    const auto& [access, fields] = *path;
    const auto value             = rewrite(*assign.value);
    const auto table             = cell_table_pointer(*access, program, rewrite);
    const auto column            = "&" + cell_column(*access, fields.front(), program);
    const auto keys              = cell_keys(*access, *trait, rewrite);
    if (assign.accumulation.has_value() && fields.size() == 1 && (assign.op == "+=" || assign.op == "-=")) {
        return ind + "cactus::runtime::cell_accumulate(" + table + ", " + column + ", " +
               (assign.op == "-=" ? "true" : "false") + ", " + value + keys + ");\n";
    }
    return ind + "cactus::runtime::cell_update(" + table + ", " + column + ", [&](auto cactus_cell_value) {\n" + ind +
           "    " + EnttCodegenUtils::emit_compound_assignment(assign, "cactus_cell_value" + component_suffix(fields), value) +
           ";\n" + ind + "    return cactus_cell_value;\n" + ind + "}" + keys + ");\n";
}

static std::string rewrite_expr_node(  // NOLINT(readability-function-cognitive-complexity) -- still 250 after
                                       // table-driving the input/camera/transform builtin dispatch (task 5.4);
                                       // this is the full expression-rewrite dispatch, dozens of unrelated arms remain
    const ExprNode& expr,
    const std::vector<std::string>& trait_names,
    const DecoratedProgram& program,
    const std::unordered_set<std::string>& pointer_aliases,
    const std::unordered_map<std::string, std::string>& cpp_overrides,
    const PairCodegenScope* pair_scope,
    const LocalNumericKinds* local_kinds) {
    auto known_fields        = collect_trait_fields(trait_names, program);
    const auto rewrite_child = [&](const ExprNode& child) {
        return rewrite_expr(child, trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds);
    };

    return std::visit(
        [&](auto& e) -> std::string {  // NOLINT(readability-function-cognitive-complexity) -- still 198, same reason
            using E = std::decay_t<decltype(e)>;
            if constexpr (std::is_same_v<E, LiteralExpr>) {
                if (e.kind == LiteralExpr::Kind::String) {
                    return "\"" + e.value + "\"";
                }
                if (e.kind == LiteralExpr::Kind::Float) {
                    return EnttCodegenUtils::float_literal_cpp(e.value);
                }
                if (e.kind == LiteralExpr::Kind::Duration) {
                    return EnttCodegenUtils::duration_literal_cpp(e.value);
                }
                if (e.kind == LiteralExpr::Kind::HexColor) {
                    return EnttCodegenUtils::hex_color_literal_cpp(e.value);
                }
                return e.value;
            } else if constexpr (std::is_same_v<E, SelfExpr>) {
                return "entity";
            } else if constexpr (std::is_same_v<E, IdentExpr>) {
                if (e.template_slot.has_value()) {
                    return initializer_slot_name(*e.template_slot);
                }
                if (e.resolved_entity_id.has_value()) {
                    return EnttCodegenUtils::named_slot_name(*e.resolved_entity_id);
                }
                if (e.resolved_const_id.has_value()) {
                    return EnttCodegenUtils::const_reference_cpp(program, *e.resolved_const_id);
                }
                if (auto lowered = lowered_trigger_reference(expr)) {
                    return *std::move(lowered);
                }
                if (e.resolved_input_id.has_value()) {
                    return EnttCodegenUtils::input_action_cpp(*e.resolved_input_id);
                }
                // If it's a known trait field, qualify it with the canonical variable name
                if (known_fields.contains(e.name) && (local_kinds == nullptr || !local_kinds->contains(e.name))) {
                    auto comp = find_comp_for_field(e.name, trait_names, program);
                    if (!comp.empty()) {
                        const auto ovr = cpp_overrides.find(comp);
                        const auto& cpp =
                            ovr != cpp_overrides.end() ? ovr->second : EnttCodegenUtils::trait_cpp_name(comp, program);
                        return component_local(cpp) + "." + cpp_escaped(e.name);
                    }
                }
                return e.name;
            } else if constexpr (std::is_same_v<E, BinaryExpr>) {
                return EnttCodegenUtils::emit_binary(
                    e,
                    rewrite_expr(*e.left, trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds),
                    rewrite_expr(
                        *e.right, trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds));
            } else if constexpr (std::is_same_v<E, UnaryExpr>) {
                return EnttCodegenUtils::emit_unary(
                    e,
                    rewrite_expr(
                        *e.operand, trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds));
            } else if constexpr (std::is_same_v<E, CallExpr>) {
                if (e.resolved_struct_id.has_value()) {
                    return EnttCodegenUtils::emit_struct_construction(e, program, [&](const ExprNode& argument) {
                        return rewrite_expr(
                            argument, trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds);
                    });
                }
                if (const auto kind = collider_query_kind(e); kind.has_value()) {
                    return lower_collider_query(*kind, e, pair_scope, [&](const ExprNode& arg) {
                        return rewrite_expr(
                            arg, trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds);
                    });
                }
                if (auto* ident = std::get_if<IdentExpr>(&e.callee->expr);
                    ident != nullptr && ident->name == "exists" && e.args.size() == 1) {
                    return "registry.valid(" +
                           rewrite_expr(*e.args[0],
                                        trait_names,
                                        program,
                                        pointer_aliases,
                                        cpp_overrides,
                                        pair_scope,
                                        local_kinds) +
                           ")";
                }
                // The resolved callee is the preferred path: a DSL body first, then a runtime function.
                if (e.resolved_callee_id.has_value()) {
                    if (const auto* func = EnttCodegenUtils::find_func(program, *e.resolved_callee_id);
                        func != nullptr && !func->is_extern) {
                        return cpp_type_ref(*e.resolved_callee_id) + "(" +
                               join_func_args(e.args, *func, program, [&](const ExprNode& arg) {
                                   return rewrite_expr(
                                       arg, trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds);
                               }) +
                               ")";
                    }
                    auto lowered =
                        lower_resolved_stdlib_call(*e.resolved_callee_id, e.args, [&](const ExprNode& arg) {
                            return rewrite_expr(
                                arg, trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds);
                        });
                    if (!lowered.empty()) {
                        return lowered;
                    }
                }
                // Bare ident call — check program.funcs module identity, then scan unaliased UseNodes.
                if (const auto* ident = std::get_if<IdentExpr>(&e.callee->expr)) {
                    auto emit_stdlib = [&](const std::string& module_name) -> std::string {
                        // Value constructors are lowered below, never through a module's prefix.
                        if (module_name.empty() || is_builtin_value_constructor(e)) {
                            return {};
                        }
                        const auto func_id =
                            make_symbol_id(SymbolKind::Func, ModuleId{.name = module_name}, ident->name);
                        return lower_resolved_stdlib_call(func_id, e.args, [&](const ExprNode& arg) {
                            return rewrite_expr(
                                arg, trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds);
                        });
                    };
                    const auto func_it = program.funcs.find(ident->name);
                    if (func_it != program.funcs.end()) {
                        const auto lowered = emit_stdlib(func_it->second.module_name);
                        if (!lowered.empty()) {
                            return lowered;
                        }
                    }
                    if (program.ast != nullptr) {
                        for (const auto& decl : program.ast->declarations) {
                            if (const auto* use_node = std::get_if<UseNode>(&decl);
                                use_node != nullptr && !use_node->alias.has_value()) {
                                const auto lowered = emit_stdlib(use_node->module_name);
                                if (!lowered.empty()) {
                                    return lowered;
                                }
                            }
                        }
                    }
                }
                // Disambiguate module-alias.func() when the alias shadows a known field name
                // (e.g. `text.format(...)` where `text` is both a UseNode alias and a trait field).
                if (const auto* member_callee = std::get_if<MemberExpr>(&e.callee->expr)) {
                    if (const auto* alias_ident = std::get_if<IdentExpr>(&member_callee->object->expr)) {
                        if (program.ast != nullptr) {
                            for (const auto& decl : program.ast->declarations) {
                                if (const auto* use_node = std::get_if<UseNode>(&decl)) {
                                    if (use_node->alias.has_value() && *use_node->alias == alias_ident->name) {
                                        const auto func_id = make_symbol_id(SymbolKind::Func,
                                                                            ModuleId{.name = use_node->module_name},
                                                                            member_callee->member);
                                        const auto lowered = lower_resolved_stdlib_call(
                                            func_id, e.args, [&](const ExprNode& arg) {
                                                return rewrite_expr(arg,
                                                                    trait_names,
                                                                    program,
                                                                    pointer_aliases,
                                                                    cpp_overrides,
                                                                    pair_scope,
                                                                    local_kinds);
                                            });
                                        if (!lowered.empty()) {
                                            return lowered;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
                if (const auto* conversion = EnttCodegenUtils::duration_conversion_cpp(e);
                    conversion != nullptr && e.args.size() == 1) {
                    return std::string(conversion) + "(" +
                           rewrite_vec_arg(
                               *e.args[0], trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds) +
                           ")";
                }
                if (const auto* ident = std::get_if<IdentExpr>(&e.callee->expr);
                    ident != nullptr && (ident->name == "vec2" || ident->name == "vec3")) {
                    std::string args;
                    for (size_t i = 0; i < e.args.size(); ++i) {
                        if (i > 0) {
                            args += ", ";
                        }
                        args += rewrite_vec_arg(
                            *e.args[i], trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds);
                    }
                    return ident->name + "(" + args + ")";
                }
                // color(...) constructor: route through the shared runtime
                // clamp-then-quantize helper (design.md Decision 2) instead of
                // a raw `color(...)` call; reuses rewrite_vec_arg's int->float
                // promotion, same as the vec2/vec3 case above.
                if (const auto* color_ident = std::get_if<IdentExpr>(&e.callee->expr);
                    color_ident != nullptr && color_ident->name == "color") {
                    std::string args;
                    for (size_t i = 0; i < e.args.size(); ++i) {
                        if (i > 0) {
                            args += ", ";
                        }
                        args += rewrite_vec_arg(
                            *e.args[i], trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds);
                    }
                    return "color_from_components(" + args + ")";
                }
                return rewrite_expr(
                           *e.callee, trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds) +
                       "(" +
                       join_rewritten_args(
                           e.args, trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds) +
                       ")";
            } else if constexpr (std::is_same_v<E, MemberExpr>) {
                if (e.resolved_phase_dt.has_value()) {
                    return EnttCodegenUtils::phase_dt_cpp_name(*e.resolved_phase_dt, e.member);
                }
                if (auto lowered = lowered_trigger_reference(expr)) {
                    return *std::move(lowered);
                }
                if (auto lowered = lowered_trigger_reference(*e.object)) {
                    return *std::move(lowered) + "." + cpp_escaped(e.member);
                }
                if (const auto path = trait_field_path(e); path.has_value()) {
                    return lower_trait_field_path(*path->first, path->second, program, pair_scope, rewrite_child);
                }
                if (const auto* owner = std::get_if<IdentExpr>(&e.object->expr); owner != nullptr && pair_scope != nullptr) {
                    if (const auto* binding = pair_scope->find(owner->name); binding != nullptr && binding->row) {
                        const bool end = e.member == "from" || e.member == "to";
                        return owner->name + (end ? "." : ".row.") + cpp_escaped(e.member);
                    }
                }
                if (auto named = EnttCodegenUtils::named_member_cpp(e)) {
                    return *std::move(named);
                }
                if (e.resolved_const_id.has_value()) {
                    return EnttCodegenUtils::const_reference_cpp(program, *e.resolved_const_id);
                }
                if (e.resolved_asset_id.has_value()) {
                    return e.resolved_asset_id->local_name;
                }
                if (e.resolved_input_id.has_value()) {
                    return EnttCodegenUtils::input_action_cpp(*e.resolved_input_id);
                }
                // Three-level access module.EnumName.Variant: emit CanonicalEnum::Variant.
                if (const auto* enum_member = std::get_if<MemberExpr>(&e.object->expr)) {
                    if (std::get_if<IdentExpr>(&enum_member->object->expr) != nullptr &&
                        EnttCodegenUtils::find_enum(program, enum_member->member) != nullptr) {
                        return EnttCodegenUtils::enum_cpp_name(enum_member->member, program) +
                               "::" + cpp_escaped(e.member);
                    }
                }
                if (auto* ident = std::get_if<IdentExpr>(&e.object->expr)) {
                    // Enum names — use :: notation with canonical C++ name
                    if (EnttCodegenUtils::find_enum(program, ident->name) != nullptr) {
                        return EnttCodegenUtils::enum_cpp_name(ident->name, program) + "::" + cpp_escaped(e.member);
                    }
                }
                if (auto* ident = std::get_if<IdentExpr>(&e.object->expr)) {
                    if (pointer_aliases.contains(ident->name)) {
                        return ident->name + "->" + e.member;
                    }
                }
                return rewrite_expr(*e.object, trait_names, program, pointer_aliases, cpp_overrides, pair_scope) + "." +
                       e.member;
            } else if constexpr (std::is_same_v<E, SpawnExpr>) {
                return emit_spawn_expression(e, trait_names, program, pointer_aliases, pair_scope);
            } else if constexpr (std::is_same_v<E, ListExpr>) {
                std::string result = "std::vector{";
                for (size_t i = 0; i < e.elements.size(); ++i) {
                    if (i > 0) {
                        result += ", ";
                    }
                    result +=
                        rewrite_expr(*e.elements[i], trait_names, program, pointer_aliases, cpp_overrides, pair_scope);
                }
                result += "}";
                return result;
            } else if constexpr (std::is_same_v<E, QueryCallExpr>) {
                return lower_query_call_expr(e, program, [&](const ExprNode& arg) {
                    return rewrite_expr(arg, trait_names, program, pointer_aliases, cpp_overrides, pair_scope);
                });
            } else if constexpr (std::is_same_v<E, IfExpr>) {
                return EnttCodegenUtils::emit_if_ternary(e, rewrite_child);
            } else if constexpr (std::is_same_v<E, TraitAccessExpr>) {
                return lower_trait_field_path(e, {}, program, pair_scope, rewrite_child);
            } else if constexpr (std::is_same_v<E, RelationTestExpr>) {
                return lower_relation_test(e, program, pair_scope, rewrite_child);
            } else {
                static_assert(std::is_same_v<E, MatchExpr>, "every expression form needs a C++ lowering");
                return lower_match_expr(e, rewrite_child);
            }
        },
        expr.expr);
}

// A non-accumulating access of a buffered field first applies that cell's pending deltas.
static std::string settled_access(const std::optional<TraitFieldRef>& access,
                                  std::string lowered,
                                  const DecoratedProgram& program) {
    const auto* plan = AccumulationScope::active();
    if (!access.has_value() || plan == nullptr || !plan->buffered(*access)) {
        return lowered;
    }
    return AccumulationPlan::table_name(access->trait, *access->field, program) + "().settle(" + lowered + ")";
}

static std::string rewrite_expr(const ExprNode& expr,
                                const std::vector<std::string>& trait_names,
                                const DecoratedProgram& program,
                                const std::unordered_set<std::string>& pointer_aliases,
                                const std::unordered_map<std::string, std::string>& cpp_overrides,
                                const PairCodegenScope* pair_scope,
                                const LocalNumericKinds* local_kinds) {
    const auto rewrite_child = [&](const ExprNode& child) {
        return rewrite_expr(child, trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds);
    };
    if (auto cell = lower_cell_read(expr, program, rewrite_child); cell.has_value()) {
        return contract_audit::audited_expr(expr, std::move(*cell), program);
    }
    return contract_audit::audited_expr(
        expr,
        settled_access(
            expr.field_read,
            rewrite_expr_node(expr, trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds),
            program),
        program);
}

// The link field an assignment writes: the holder trait and the field's declaration.
static std::optional<std::pair<SymbolId, const ResolvedField*>> written_link(const VarAssign& assign,
                                                                            const DecoratedProgram& program) {
    if (!assign.field_write.has_value() || !assign.field_write->field.has_value()) {
        return std::nullopt;
    }
    const auto* holder = EnttCodegenUtils::find_trait(program, make_canonical_id(assign.field_write->trait));
    if (holder == nullptr) {
        return std::nullopt;
    }
    const auto field = std::ranges::find(holder->fields, *assign.field_write->field, &ResolvedField::name);
    if (field == holder->fields.end() || !is_link_type(field->type)) {
        return std::nullopt;
    }
    return std::pair{assign.field_write->trait, &*field};
}

// A new link value takes effect only when it names a live target; an indexed link moves its holder.
static std::string emit_link_write(const VarAssign& assign,
                                   const std::pair<SymbolId, const ResolvedField*>& link,
                                   const std::string& lhs,
                                   const std::string& value,
                                   const std::string& entity,
                                   const std::string& ind,
                                   const DecoratedProgram& program) {
    const auto& [holder, field] = link;
    const auto name             = gen_temp_name("link_value", assign.location);
    std::string out = ind + "{\n" + ind + "    const entt::entity " + name + " = " + value + ";\n";
    out += ind + "    if (cactus::runtime::entt_backend::link_target_live<" +
           EnttCodegenUtils::trait_cpp_name(*field->type.symbol_id) + ">(registry, " + name + ", \"" +
           holder.local_name + "\", \"" + field->name + "\")) {\n";
    out += ind + "        " + lhs + " = " + name + ";\n";
    if (EnttCodegenUtils::link_index_ref(program, lost_marker_symbol(holder, field->name)).has_value()) {
        out += ind + "        registry.patch<" + EnttCodegenUtils::trait_cpp_name(holder) + ">(" + entity + ");\n";
    }
    out += ind + "    }\n" + ind + "}\n";
    return out;
}

// The entity an accumulating assignment adds to: a named or pair-bound trait's owner, else the row.
static std::string accumulation_entity(const VarAssign& assign,
                                       const std::vector<std::string>& trait_names,
                                       const DecoratedProgram& program,
                                       const PairCodegenScope* pair_scope) {
    const ExprNode* cursor = assign.target.get();
    while (cursor != nullptr) {
        if (const auto* access = std::get_if<TraitAccessExpr>(&cursor->expr)) {
            if (access->short_form && access->resolved_trait_id.has_value()) {
                return "cactus::runtime::entt_backend::single_carrier<" +
                       EnttCodegenUtils::trait_cpp_name(*access->resolved_trait_id, access->trait_name, program) +
                       ">(registry)";
            }
            if (access->carrier_self) {
                return "entity";
            }
            return access->resolved_entity_id.has_value()
                       ? EnttCodegenUtils::named_slot_name(*access->resolved_entity_id)
                       : rewrite_expr(*access->object, trait_names, program, {}, {}, pair_scope);
        }
        const auto* member = std::get_if<MemberExpr>(&cursor->expr);
        cursor             = member == nullptr ? nullptr : member->object.get();
    }
    for (const auto* arm = active_scope<MatchArmEntity>(); assign.target == nullptr && arm != nullptr; arm = arm->outer) {
        if (arm->alias == assign.name) {
            return arm->entity;
        }
    }
    return "entity";
}

// `, 1` or `, 2` when the assignment targets the y or z component of a vector field.
static std::string accumulation_component(const VarAssign& assign, const AccumulationTarget& target) {
    std::string last = assign.path.empty() ? assign.name : assign.path.back();
    if (const auto* member = assign.target == nullptr ? nullptr : std::get_if<MemberExpr>(&assign.target->expr)) {
        last = member->member;
    }
    if (last == target.field) {
        return {};
    }
    if (last == "y") {
        return ", 1";
    }
    return last == "z" ? ", 2" : std::string{};
}

// ── Rewrite statement: replace field[i] = with comp.field = ─────────────────

static std::string rejects(const std::string& condition, std::string_view predicate = "cactus_admitted");

static std::pair<std::size_t, std::string> leading_trait_returns(const MatchStmt& match_stmt,
                                                                 const DecoratedProgram& program,
                                                                 const std::string& match_entity) {
    std::size_t leading_returns = 0;
    std::string return_guard;
    for (const auto& arm : match_stmt.arms) {
        const auto* returned = arm.body.size() == 1 ? std::get_if<ReturnStmt>(&arm.body.front()->stmt) : nullptr;
        if (arm.is_wildcard() || arm.alias.has_value() || returned == nullptr || returned->value.has_value()) {
            break;
        }
        return_guard += (leading_returns == 0 ? "" : " || ") + std::string("registry.all_of<") +
                        EnttCodegenUtils::trait_cpp_name(arm.resolved_trait_id, arm.trait_name(), program) + ">(" +
                        match_entity + ")";
        ++leading_returns;
    }
    return {leading_returns, return_guard};
}

static std::string emit_trait_match_stmt(const MatchStmt& match_stmt,
                                         int indent,
                                         const std::vector<std::string>& trait_names,
                                         const DecoratedProgram& program,
                                         const std::unordered_set<std::string>& pointer_aliases,
                                         bool dispatcher_available,
                                         const std::unordered_map<std::string, std::string>& cpp_overrides,
                                         const PairCodegenScope* pair_scope,
                                         const LexicalLocalBindings& lexical_locals,
                                         const LocalNumericKinds& local_kinds) {
    std::string ind(static_cast<size_t>(indent) * 4, ' ');
    std::ostringstream out;

    // A user's DSL identifiers can never contain the "cactus_gen_" namespace prefix used by
    // gen_temp_name, so the entity temporary below cannot collide with a subject expression that
    // happens to be a bare identifier (see the target/parent self-reference class of bug).
    const std::string match_entity = gen_temp_name("match_entity", match_stmt.location);

    out << ind << "{\n";
    out << ind << "    auto " << match_entity << " = "
        << rewrite_expr(
               *match_stmt.subject, trait_names, program, pointer_aliases, cpp_overrides, pair_scope, &local_kinds)
        << ";\n";
    out << ind << "    if (registry.valid(" << match_entity << ")) {\n";

    const auto [leading_returns, return_guard] = leading_trait_returns(match_stmt, program, match_entity);
    if (leading_returns != 0) {
        out << ind << "        if (" << return_guard << ") { return; }\n";
    }
    bool first = true;
    std::size_t arm_index = 0;
    for (const auto& arm : match_stmt.arms) {
        if (arm_index++ < leading_returns) {
            continue;
        }
        if (arm.is_wildcard()) {
            out << ind << "        " << (first ? "" : "else ") << "{\n";
            auto wildcard_locals = lexical_locals;
            auto wildcard_kinds  = local_kinds;
            out << rewrite_stmt_block(arm.body,
                                      indent + 3,
                                      trait_names,
                                      program,
                                      pointer_aliases,
                                      dispatcher_available,
                                      cpp_overrides,
                                      pair_scope,
                                      wildcard_locals,
                                      wildcard_kinds);
            out << ind << "        }\n";
            break;
        }
        const auto trait_name     = arm.trait_name();
        const std::string cpp_arm = EnttCodegenUtils::trait_cpp_name(arm.resolved_trait_id, trait_name, program);
        const auto simple_name    = trait_name.rfind('.') != std::string::npos
                                        ? trait_name.substr(trait_name.rfind('.') + 1)
                                        : trait_name;
        const auto* TRAIT_INFO    = EnttCodegenUtils::find_trait(
            program, arm.resolved_trait_id.has_value() ? make_canonical_id(*arm.resolved_trait_id) : simple_name);
        const bool IS_MARKER                        = TRAIT_INFO == nullptr || TRAIT_INFO->fields.empty();
        std::unordered_set<std::string> arm_aliases = pointer_aliases;
        auto arm_locals                             = lexical_locals;
        auto arm_kinds                              = local_kinds;

        out << ind << "        " << (first ? "if" : "else if") << " (";
        if (IS_MARKER || !arm.alias.has_value()) {
            out << "registry.all_of<" << cpp_arm << ">(" << match_entity << ")) {\n";
        } else {
            arm_aliases.insert(*arm.alias);
            arm_locals.insert(*arm.alias);
            out << "auto* " << *arm.alias << " = registry.try_get<" << cpp_arm << ">(" << match_entity << ")) {\n";
        }

        MatchArmEntity arm_entity{.alias  = arm.alias.value_or(""),
                                  .entity = match_entity,
                                  .outer  = active_scope<MatchArmEntity>()};
        const ActiveScope<MatchArmEntity> arm_scope(arm_entity);
        out << rewrite_stmt_block(arm.body,
                                  indent + 3,
                                  trait_names,
                                  program,
                                  arm_aliases,
                                  dispatcher_available,
                                  cpp_overrides,
                                  pair_scope,
                                  arm_locals,
                                  arm_kinds);
        out << ind << "        }";
        first = false;
        if (!first || arm.location.line >= 0) {
            out << "\n";
        }
    }

    out << ind << "    }\n";
    out << ind << "}\n";
    return out.str();
}

// A `switch` on the slot index; an arm alias binds the entity's own variant component.
static std::string emit_state_match_stmt(const MatchStmt& match_stmt,
                                         int indent,
                                         const std::vector<std::string>& trait_names,
                                         const DecoratedProgram& program,
                                         const std::unordered_set<std::string>& pointer_aliases,
                                         bool dispatcher_available,
                                         const std::unordered_map<std::string, std::string>& cpp_overrides,
                                         const PairCodegenScope* pair_scope,
                                         const LexicalLocalBindings& lexical_locals,
                                         const LocalNumericKinds& local_kinds) {
    const std::string ind(static_cast<size_t>(indent) * 4, ' ');
    std::ostringstream out;
    out << ind << "switch ("
        << rewrite_expr(
               *match_stmt.subject, trait_names, program, pointer_aliases, cpp_overrides, pair_scope, &local_kinds)
        << ".index) {\n";
    for (const auto& arm : match_stmt.arms) {
        out << ind << "    "
            << (arm.state_variant.has_value() ? "case " + std::to_string(*arm.state_variant) + ":" : "default:")
            << " {\n";
        auto arm_locals = lexical_locals;
        auto arm_kinds  = local_kinds;
        if (arm.alias.has_value()) {
            out << ind << "        auto& " << *arm.alias << " = registry.get<"
                << EnttCodegenUtils::trait_cpp_name(arm.resolved_trait_id, arm.trait_name(), program) << ">(entity);\n";
            arm_locals.insert(*arm.alias);
        }
        out << rewrite_stmt_block(arm.body,
                                  indent + 2,
                                  trait_names,
                                  program,
                                  pointer_aliases,
                                  dispatcher_available,
                                  cpp_overrides,
                                  pair_scope,
                                  arm_locals,
                                  arm_kinds);
        out << ind << "        break;\n";
        out << ind << "    }\n";
    }
    out << ind << "}\n";
    return out.str();
}

// Semantic analysis guarantees exhaustiveness, so the last arm is a plain `else`.
static std::string emit_value_match_stmt(const MatchStmt& match_stmt,
                                         int indent,
                                         const std::vector<std::string>& trait_names,
                                         const DecoratedProgram& program,
                                         const std::unordered_set<std::string>& pointer_aliases,
                                         bool dispatcher_available,
                                         const std::unordered_map<std::string, std::string>& cpp_overrides,
                                         const PairCodegenScope* pair_scope,
                                         const LexicalLocalBindings& lexical_locals,
                                         const LocalNumericKinds& local_kinds) {
    const std::string ind(static_cast<size_t>(indent) * 4, ' ');
    const auto subject = gen_temp_name("match_subject", match_stmt.location);
    const auto rewrite = [&](const ExprNode& expr) {
        return rewrite_expr(expr, trait_names, program, pointer_aliases, cpp_overrides, pair_scope, &local_kinds);
    };
    std::ostringstream out;
    out << ind << "{\n";
    out << ind << "    [[maybe_unused]] const auto " << subject << " = " << rewrite(*match_stmt.subject) << ";\n";
    for (std::size_t index = 0; index < match_stmt.arms.size(); ++index) {
        const auto& arm = match_stmt.arms[index];
        const bool last = index + 1 == match_stmt.arms.size() || arm.is_wildcard();
        out << ind << "    ";
        if (!last) {
            out << (index == 0 ? "if (" : "else if (") << subject << " == " << rewrite(*arm.pattern) << ") ";
        } else if (index > 0) {
            out << "else ";
        }
        out << "{\n";
        auto arm_locals = lexical_locals;
        auto arm_kinds  = local_kinds;
        out << rewrite_stmt_block(arm.body,
                                  indent + 2,
                                  trait_names,
                                  program,
                                  pointer_aliases,
                                  dispatcher_available,
                                  cpp_overrides,
                                  pair_scope,
                                  arm_locals,
                                  arm_kinds);
        out << ind << "    }\n";
        if (last) {
            break;
        }
    }
    out << ind << "}\n";
    return out.str();
}

static std::string emit_emit_stmt(const EmitStmt& s,
                                  int indent,
                                  const std::vector<std::string>& trait_names,
                                  const DecoratedProgram& program,
                                  const std::unordered_set<std::string>& pointer_aliases,
                                  bool dispatcher_available,
                                  const std::unordered_map<std::string, std::string>& cpp_overrides,
                                  const PairCodegenScope* pair_scope) {
    std::string ind(static_cast<size_t>(indent) * 4, ' ');
    const bool graph_runtime = !program.execution_graph.phases.empty();
    // event_name is now dotted for cross-module events (e.g. "std.debug.DrawDebugLine2D"),
    // so the resolved symbol must drive the lookup — the string overload only matches a
    // bare declared name and would silently fall through to an invalid C++ type name.
    const auto event_type = s.resolved_event_id.has_value() ? event_cpp_type(*s.resolved_event_id, program)
                                                            : event_cpp_type(s.event_name, program);
    std::string payload;
    for (size_t i = 0; i < s.payload.size(); ++i) {
        if (i > 0) {
            payload += ", ";
        }
        payload += "." + s.payload[i].name + " = " +
                   rewrite_expr(*s.payload[i].value, trait_names, program, pointer_aliases, cpp_overrides, pair_scope);
    }

    if (!s.target.has_value()) {
        std::string emit_call;
        if (graph_runtime) {
            emit_call = "cactus::runtime::entt_backend::generated_emit_event(" + event_type + "{";
        } else if (dispatcher_available) {
            emit_call = "dispatcher.trigger(" + event_type + "{";
        } else {
            // event_type (already computed above) is a valid, collision-resistant C++
            // identifier; event_name may be dotted for cross-module events and cannot be
            // used directly to build an identifier.
            emit_call = event_type + "_buffer.push_back({";
        }
        return ind + emit_call + payload + "});\n";
    }

    // Targeted emit: evaluate the target exactly once and, on the
    // graph-runtime path, carry its identity into the queued
    // occurrence (targeted-event-delivery) rather than lowering to
    // a validity guard around broadcast dispatch. The legacy
    // dispatcher/buffer paths (unused by the modern runtime) keep
    // their existing validity-guarded shape, since they have no
    // recipient-aware delivery mechanism to carry a target through.
    const std::string TARGET =
        rewrite_expr(**s.target, trait_names, program, pointer_aliases, cpp_overrides, pair_scope);
    if (graph_runtime) {
        // TARGET is arbitrary, rewritten DSL text (e.g. a bare identifier such as
        // `target`) — the recipient temporary must use a name that can never collide
        // with it, or the declaration below becomes self-referential.
        const std::string RECIPIENT = gen_temp_name("emit_target", s.location);
        const auto no_match =
            s.resolved_event_id.has_value()
                ? rule_trace::hook(program,
                                   "rule_trace_no_match(" +
                                       EnttCodegenUtils::string_literal_cpp(make_canonical_id(*s.resolved_event_id)) +
                                       ", " + RECIPIENT + ")",
                                   ind + "        ")
                : std::string{};
        return ind + "{\n" + ind + "    const auto " + RECIPIENT + " = " + TARGET + ";\n" + ind +
               "    if (registry.valid(" + RECIPIENT + ")) {\n" + ind +
               "        cactus::runtime::entt_backend::generated_emit_targeted_event(" + event_type + "{" + payload +
               "}, " + RECIPIENT + ");\n" + ind + "    }" + (no_match.empty() ? "" : " else {\n" + no_match + ind + "    }") +
               "\n" + ind + "}\n";
    }
    std::string emit_call =
        dispatcher_available ? "dispatcher.trigger(" + event_type + "{" : event_type + "_buffer.push_back({";
    return ind + "if (registry.valid(" + TARGET + ")) {\n" + ind + "    " + emit_call + payload + "});\n" + ind + "}\n";
}

static std::string emit_spawn_stmt(const SpawnStmt& s,
                                   int indent,
                                   const std::vector<std::string>& trait_names,
                                   const DecoratedProgram& program,
                                   const std::unordered_set<std::string>& pointer_aliases,
                                   const PairCodegenScope* pair_scope) {
    std::string ind(static_cast<size_t>(indent) * 4, ' ');
    const SymbolId tmpl_id = s.resolved_template_id.has_value()
                                 ? *s.resolved_template_id
                                 : make_symbol_id(SymbolKind::Template, program.module_name, s.template_name);
    if (!s.child_overrides.empty()) {
        if (const auto* node = find_template_node(program, tmpl_id)) {
            return ind +
                   emit_hierarchical_spawn_expansion(tmpl_id,
                                                     s.overrides,
                                                     s.child_overrides,
                                                     *node,
                                                     s.arguments,
                                                     trait_names,
                                                     program,
                                                     pointer_aliases,
                                                     s.location,
                                                     pair_scope) +
                   ";\n";
        }
    }
    std::ostringstream result;
    const std::string spawned_name = gen_temp_name("spawned", s.location);
    result << ind << "{\n";
    const auto arguments =
        emit_template_bindings(result, s.arguments, ind + "    ", trait_names, program, pointer_aliases, pair_scope);
    const bool graph_runtime = !program.execution_graph.phases.empty();
    const auto overrides     = [&](int override_indent) {
        return emit_spawn_overrides(spawned_name,
                                    s.overrides,
                                    override_indent,
                                    trait_names,
                                    program,
                                    pointer_aliases,
                                    pair_scope,
                                    {.archetype = tmpl_id, .role_path = {}},
                                    graph_runtime);
    };
    const std::string ranges_ok = gen_temp_name("ranges_ok", s.location);
    const auto precheck         = [&](const std::string& check_indent) {
        return emit_spawn_range_precheck(tmpl_id,
                                         s.overrides,
                                         {},
                                         ranges_ok,
                                         check_indent,
                                         spawn_override_value(graph_runtime, trait_names, program, pointer_aliases, pair_scope),
                                         program);
    };
    if (graph_runtime) {
        emit_deferred_override_values(
            result, ind + "    ", s.overrides, {}, trait_names, program, pointer_aliases, pair_scope);
        result << ind << "    auto " << spawned_name
               << " = cactus::runtime::entt_backend::generated_reserve_entity(registry);\n";
        result << ind << "    cactus::runtime::entt_backend::generated_queue_structural_command(\n";
        result << ind << "        cactus::runtime::entt_backend::StructuralCommand::Kind::Spawn,\n";
        result << ind << "        [=](entt::registry& registry) mutable {\n";
        const auto checks = precheck(ind + "            ");
        result << emit_spawn_range_guard(checks, ranges_ok, ind + "            ", "return;");
        result << EnttCodegenUtils::emit_single_spawn_guard(program, tmpl_id, spawned_name, ind + "            ");
        result << ind << "            " << template_create_at_ref(tmpl_id, program) << "(registry, " << spawned_name
               << arguments << ");\n";
        result << overrides(indent + 3);
        result << ind << "        }"
               << spawn_effect(program, tmpl_id, s.overrides, spawned_name, trait_names, !checks.empty()) << ");\n";
    } else {
        const auto check = precheck(ind + "    ");
        result << check;
        auto passes =
            single_now_checks(EnttCodegenUtils::single_traits_of(program, tmpl_id), "entt::entity{entt::null}");
        if (!check.empty()) {
            passes.insert(passes.begin(), ranges_ok);
        }
        if (!passes.empty()) {
            result << ind << "    if (" << join_strings(passes, " && ") << ") {\n";
        }
        result << ind << "    [[maybe_unused]] auto " << spawned_name << " = " << template_create_ref(tmpl_id, program) << "(registry"
               << arguments << ");\n";
        result << overrides(indent + 1);
        if (!passes.empty()) {
            result << ind << "    }\n";
        }
    }
    result << ind << "}\n";
    return result.str();
}

// Attaches or replaces a trait; a state variant goes through enter_state, which swaps out the
// entity's current variant. An empty `value` writes the trait's defaults.
static std::string emit_trait_write(const std::string& cpp,
                                    const std::optional<EnttCodegenUtils::StateVariant>& variant,
                                    const std::string& entity_expr,
                                    const std::string& value) {
    if (variant.has_value()) {
        return EnttCodegenUtils::enter_state_call(*variant, entity_expr, value.empty() ? cpp + "{}" : value);
    }
    std::string write = "registry.emplace_or_replace<" + cpp + ">(" + entity_expr;
    if (!value.empty()) {
        write += ", " + value;
    }
    return write + ");\n";
}

// The `parent` value of an `add Parent` the commit must check for a cycle.
static const FieldAssignment* reparent_value(const AddTraitStmt& add, const DecoratedProgram& program) {
    if (!add.resolved_trait_id.has_value() || !is_hierarchy_trait(*add.resolved_trait_id) ||
        !EnttCodegenUtils::checks_reparent(program)) {
        return nullptr;
    }
    return find_parent_value(add.args);
}

static std::string add_effect(const AddTraitStmt& add, const std::string& target, const DecoratedProgram& program) {
    if (!add.resolved_trait_id.has_value() || !is_hierarchy_trait(*add.resolved_trait_id)) {
        return "";
    }
    const auto* parent = find_parent_value(add.args);
    return EnttCodegenUtils::command_effect(
        program,
        std::format(".subject = {}, .parent = {}, .changes_parent = true",
                    target,
                    parent != nullptr ? deferred_field_value_name(*parent) : "entt::null"));
}

// `<value>`: a default `cpp` with `args` written over it.
static void emit_whole_value(std::ostringstream& out,
                             const std::string& cpp,
                             const std::string& value_name,
                             const std::vector<FieldAssignment>& args,
                             const OverrideValue& value_of,
                             const std::string& ind) {
    out << ind << (args.empty() ? "const auto " : "auto ") << value_name << " = " << cpp << "{};\n";
    for (const auto& arg : args) {
        out << ind << value_name << "." << cpp_escaped(arg.name) << " = " << value_of(arg) << ";\n";
    }
}

// A deferred `add` at commit: the value from the hoisted args, its range check, then the write.
static std::string emit_deferred_add_write(const AddTraitStmt& s,
                                           const std::string& cpp,
                                           const std::optional<EnttCodegenUtils::StateVariant>& variant,
                                           const ResolvedTrait* ranged,
                                           const ResolvedTrait* single,
                                           const std::string& target_name,
                                           const std::string& ind,
                                           const DecoratedProgram& program) {
    const std::string value_name = gen_temp_name("value", s.location);
    std::ostringstream result;
    if (!s.args.empty()) {
        emit_whole_value(
            result, cpp, value_name, s.args, [](const FieldAssignment& arg) { return deferred_field_value_name(arg); }, ind);
    }
    const auto value = s.args.empty() ? std::string{} : value_name;
    if (ranged != nullptr) {
        result << emit_range_check_statement(*ranged, value.empty() ? cpp + "{}" : value, "return;", ind);
    }
    if (single != nullptr) {
        result << EnttCodegenUtils::emit_single_add_guard(program, *single, target_name, ind);
    }
    result << ind << emit_trait_write(cpp, variant, target_name, value);
    return result.str();
}

// `<value>`: the target's current `cpp` value, or a default one, with `args` written over it.
static void emit_candidate_value(std::ostringstream& out,
                                 const std::string& cpp,
                                 const std::string& target,
                                 const std::string& existing_name,
                                 const std::string& value_name,
                                 const std::vector<FieldAssignment>& args,
                                 const OverrideValue& value_of,
                                 const std::string& ind) {
    out << ind << "const auto* " << existing_name << " = registry.try_get<" << cpp << ">(" << target << ");\n";
    out << ind << "auto " << value_name << " = " << existing_name << " != nullptr ? *" << existing_name << " : "
        << cpp << "{};\n";
    for (const auto& arg : args) {
        out << ind << value_name << "." << cpp_escaped(arg.name) << " = " << value_of(arg) << ";\n";
    }
}

// An immediate `add` of a trait with ranged fields: the value is built first and written only when it passes.
static std::string emit_immediate_ranged_add(const AddTraitStmt& s,
                                             const ResolvedTrait& ranged,
                                             const std::string& target,
                                             const std::string& cpp,
                                             const std::string& retain,
                                             const std::string& ind,
                                             const OverrideValue& value_of) {
    const std::string value_name = gen_temp_name("value", s.location);
    std::ostringstream result;
    result << ind << "if (registry.valid(" << target << ")) {\n";
    emit_whole_value(result, cpp, value_name, s.args, value_of, ind + "    ");
    result << ind << "    if (" << emit_range_check_passes(ranged, value_name) << ") {\n";
    result << ind << "        registry.emplace_or_replace<" << cpp << ">(" << target << ", " << value_name << ");\n";
    result << retain;
    result << ind << "    }\n";
    result << ind << "}\n";
    return result.str();
}

static std::string emit_add_trait_body(const AddTraitStmt& s,
                                       int indent,
                                       const std::vector<std::string>& trait_names,
                                       const DecoratedProgram& program,
                                       const std::unordered_set<std::string>& pointer_aliases,
                                       const std::unordered_map<std::string, std::string>& cpp_overrides,
                                       const PairCodegenScope* pair_scope) {
    std::string ind(static_cast<size_t>(indent) * 4, ' ');
    std::string target =
        s.target_expr.has_value()
            ? rewrite_expr(**s.target_expr, trait_names, program, pointer_aliases, cpp_overrides, pair_scope)
            : "entity";
    const bool GUARDED    = s.target_expr.has_value();
    const std::string cpp = EnttCodegenUtils::trait_cpp_name(s.resolved_trait_id, s.trait_name, program);
    // `target` above is arbitrary rewritten DSL text; the generated temporaries must
    // use names that cannot collide with it or with each other (same class of bug as
    // the reserved-double-underscore names these replace).
    const std::string target_name = gen_temp_name("target", s.location);
    const std::string value_name  = gen_temp_name("value", s.location);
    // An add can land on an entity that is (or becomes) eligible, and the added
    // trait's initialization is the incarnation a save has to rebuild.
    const bool retain =
        EnttPersistenceEmitter::structural_site_tracks_construction(program, s.resolved_trait_id, s.trait_name);
    const auto retain_line = [&](const std::string& entity_expr, const std::string& indentation) {
        return retain ? EnttPersistenceEmitter::emit_retain_construction(cpp, entity_expr, indentation) : std::string{};
    };
    const auto variant     = EnttCodegenUtils::state_variant(program, s.resolved_trait_id);
    const auto write_trait = [&](const std::string& entity_expr, const std::string& value) {
        return emit_trait_write(cpp, variant, entity_expr, value);
    };
    const auto* ranged = find_ranged_trait(program, s.resolved_trait_id, s.trait_name);
    if (!program.execution_graph.phases.empty()) {
        std::ostringstream result;
        result << ind << "{\n";
        result << ind << "    const auto " << target_name << " = " << target << ";\n";
        emit_deferred_field_values(
            result, ind + "    ", cpp, s.args, trait_names, program, pointer_aliases, cpp_overrides, pair_scope);
        result << ind << "    cactus::runtime::entt_backend::generated_queue_structural_command(\n";
        result << ind << "        cactus::runtime::entt_backend::StructuralCommand::Kind::Add,\n";
        result << ind << "        [=](entt::registry& registry) mutable {\n";
        result << ind << "            if (!registry.valid(" << target_name << ")) { return; }\n";
        if (const auto* parent = reparent_value(s, program); parent != nullptr) {
            result << ind << "            if (cactus::runtime::entt_backend::reparent_would_cycle("
                   << EnttCodegenUtils::hierarchy_index_expr(program) << ", " << target_name << ", "
                   << deferred_field_value_name(*parent) << ")) { return; }\n";
        }
        result << emit_deferred_add_write(
            s, cpp, variant, ranged, find_single_trait(program, s.resolved_trait_id, s.trait_name), target_name, ind + "            ", program);
        result << retain_line(target_name, ind + "            ");
        result << ind << "        }" << add_effect(s, target_name, program) << ");\n";
        result << ind << "}\n";
        return result.str();
    }
    if (ranged != nullptr) {
        return emit_immediate_ranged_add(s, *ranged, target, cpp, retain_line(target, ind + "        "), ind, [&](const FieldAssignment& arg) {
            return rewrite_expr(*arg.value, trait_names, program, pointer_aliases, cpp_overrides, pair_scope);
        });
    }
    if (s.args.empty()) {
        if (GUARDED) {
            return ind + "if (registry.valid(" + target + ")) {\n" + ind + "    " + write_trait(target, "") +
                   retain_line(target, ind + "    ") + ind + "}\n";
        }
        return ind + write_trait(target, "") + retain_line(target, ind);
    }

    std::ostringstream result;
    if (GUARDED) {
        result << ind << "if (registry.valid(" << target << ")) {\n";
    }
    result << ind << (GUARDED ? "    " : "") << "{\n";
    emit_whole_value(
        result,
        cpp,
        value_name,
        s.args,
        [&](const FieldAssignment& arg) {
            return rewrite_expr(*arg.value, trait_names, program, pointer_aliases, cpp_overrides, pair_scope);
        },
        ind + (GUARDED ? "        " : "    "));
    result << ind << (GUARDED ? "        " : "    ") << write_trait(target, value_name);
    result << retain_line(target, ind + (GUARDED ? "        " : "    "));
    result << ind << (GUARDED ? "    " : "") << "}\n";
    if (GUARDED) {
        result << ind << "}\n";
    }
    return result.str();
}

// Without phases an `add` applies at once, so the live registry decides whether it makes a second carrier.
static std::string emit_add_trait_stmt(const AddTraitStmt& s,
                                       int indent,
                                       const std::vector<std::string>& trait_names,
                                       const DecoratedProgram& program,
                                       const std::unordered_set<std::string>& pointer_aliases,
                                       const std::unordered_map<std::string, std::string>& cpp_overrides,
                                       const PairCodegenScope* pair_scope) {
    const auto* single = find_single_trait(program, s.resolved_trait_id, s.trait_name);
    if (single == nullptr || !program.execution_graph.phases.empty()) {
        return emit_add_trait_body(s, indent, trait_names, program, pointer_aliases, cpp_overrides, pair_scope);
    }
    const std::string ind(static_cast<size_t>(indent) * 4, ' ');
    const std::string target =
        s.target_expr.has_value()
            ? rewrite_expr(**s.target_expr, trait_names, program, pointer_aliases, cpp_overrides, pair_scope)
            : "entity";
    return ind + "if (" + single_now_checks({single}, target).front() + ") {\n" +
           emit_add_trait_body(s, indent + 1, trait_names, program, pointer_aliases, cpp_overrides, pair_scope) +
           ind + "}\n";
}

// `remove S` leaves the state through leave_state, which also removes the current variant.
static std::string emit_remove_state_stmt(const RemoveTraitStmt& s,
                                          const std::string& slot_cpp,
                                          const std::string& target,
                                          const std::string& ind,
                                          bool deferred) {
    const auto leave = [&](const std::string& entity_expr) {
        return "cactus::runtime::entt_backend::leave_state<" + slot_cpp + ">(registry, " + entity_expr + ");\n";
    };
    if (!deferred) {
        return ind + "if (registry.valid(" + target + ")) {\n" + ind + "    " + leave(target) + ind + "}\n";
    }
    const std::string target_name = gen_temp_name("target", s.location);
    return ind + "{\n" + ind + "    const auto " + target_name + " = " + target + ";\n" + ind +
           "    cactus::runtime::entt_backend::generated_queue_structural_command(\n" + ind +
           "        cactus::runtime::entt_backend::StructuralCommand::Kind::Remove,\n" + ind +
           "        [=](entt::registry& registry) {\n" + ind + "            if (!registry.valid(" + target_name +
           ")) { return; }\n" + ind + "            " + leave(target_name) + ind + "        });\n" + ind + "}\n";
}

static std::string emit_remove_trait_stmt(const RemoveTraitStmt& s,
                                          int indent,
                                          const std::vector<std::string>& trait_names,
                                          const DecoratedProgram& program,
                                          const std::unordered_set<std::string>& pointer_aliases,
                                          const std::unordered_map<std::string, std::string>& cpp_overrides,
                                          const PairCodegenScope* pair_scope) {
    std::string ind(static_cast<size_t>(indent) * 4, ' ');
    std::string target =
        s.target_expr.has_value()
            ? rewrite_expr(**s.target_expr, trait_names, program, pointer_aliases, cpp_overrides, pair_scope)
            : "entity";
    const std::string cpp = EnttCodegenUtils::trait_cpp_name(s.resolved_trait_id, s.trait_name, program);
    // A removed trait's construction copy would otherwise be mistaken for the
    // live one if the trait is added back.
    const bool discard =
        EnttPersistenceEmitter::structural_site_tracks_construction(program, s.resolved_trait_id, s.trait_name);
    const auto discard_line = [&](const std::string& entity_expr, const std::string& indentation) {
        return discard ? EnttPersistenceEmitter::emit_discard_construction(cpp, entity_expr, indentation)
                       : std::string{};
    };
    const auto* trait = EnttCodegenUtils::find_trait(program, s.resolved_trait_id, s.trait_name);
    if (trait != nullptr && trait->is_state_slot()) {
        return emit_remove_state_stmt(s, cpp, target, ind, !program.execution_graph.phases.empty());
    }
    if (!program.execution_graph.phases.empty()) {
        const std::string target_name = gen_temp_name("target", s.location);
        std::string effect;
        if (trait != nullptr && trait->is_single) {
            effect = EnttCodegenUtils::command_effect(
                program, std::format(".subject = {}, .removed = entt::type_hash<{}>::value()", target_name, cpp));
        } else if (s.resolved_trait_id.has_value() && is_hierarchy_trait(*s.resolved_trait_id)) {
            effect = EnttCodegenUtils::command_effect(
                program, std::format(".subject = {}, .changes_parent = true", target_name));
        }
        return ind + "{\n" + ind + "    const auto " + target_name + " = " + target + ";\n" + ind +
               "    cactus::runtime::entt_backend::generated_queue_structural_command(\n" + ind +
               "        cactus::runtime::entt_backend::StructuralCommand::Kind::Remove,\n" + ind +
               "        [=](entt::registry& registry) {\n" + ind + "            if (!registry.valid(" + target_name +
               ")) { return; }\n" + ind + "            if (registry.all_of<" + cpp + ">(" + target_name + ")) {\n" +
               ind + "                registry.remove<" + cpp + ">(" + target_name + ");\n" +
               discard_line(target_name, ind + "                ") + ind + "            }\n" + ind + "        }" +
               effect + ");\n" + ind + "}\n";
    }
    if (s.target_expr.has_value()) {
        return ind + "if (registry.valid(" + target + ")) {\n" + ind + "    if (registry.all_of<" + cpp + ">(" + target + ")) {\n" + ind +
               "        registry.remove<" + cpp + ">(" + target + ");\n" + discard_line(target, ind + "        ") +
               ind + "    }\n" + ind + "}\n";
    }
    return ind + "if (registry.all_of<" + cpp + ">(" + target + ")) {\n" + ind + "    registry.remove<" + cpp + ">(" +
           target + ");\n" + discard_line(target, ind + "    ") + ind + "}\n";
}

// `add R(x, y)[: ...]`: ends and field values are taken in the handler; the
// row is created or replaced at the commit, if both ends still carry their traits.
static std::string emit_add_relation_stmt(const AddRelationStmt& s,
                                          int indent,
                                          const std::function<std::string(const ExprNode&)>& rewrite) {
    const std::string ind(static_cast<size_t>(indent) * 4, ' ');
    const auto row        = EnttCodegenUtils::relation_cpp_name(*s.resolved_relation_id);
    const auto from_name  = gen_temp_name("row_from", s.location);
    const auto to_name    = gen_temp_name("row_to", s.location);
    const auto value_name = gen_temp_name("row_value", s.location);
    std::ostringstream result;
    result << ind << "{\n";
    result << ind << "    const auto " << from_name << " = " << rewrite(*s.from) << ";\n";
    result << ind << "    const auto " << to_name << " = " << rewrite(*s.to) << ";\n";
    result << ind << "    " << row << " " << value_name << "{};\n";
    for (const auto& field : s.args) {
        result << ind << "    " << value_name << "." << cpp_escaped(field.name) << " = " << rewrite(*field.value)
               << ";\n";
    }
    result << ind << "    cactus::runtime::entt_backend::generated_queue_structural_command(\n";
    result << ind << "        cactus::runtime::entt_backend::StructuralCommand::Kind::Add,\n";
    result << ind << "        [=](entt::registry& registry) {\n";
    result << ind << "            cactus::runtime::entt_backend::add_relation_row<" << row << ">(registry, " << from_name
           << ", " << to_name << ", " << value_name << ");\n";
    result << ind << "        });\n";
    result << ind << "}\n";
    return result.str();
}

// `remove R(x, y)`: a `_` end matches every row through the other end's index.
static std::string emit_remove_relation_stmt(const RemoveRelationStmt& s,
                                             int indent,
                                             const std::function<std::string(const ExprNode&)>& rewrite) {
    const std::string ind(static_cast<size_t>(indent) * 4, ' ');
    const bool any_from  = is_wildcard_pattern(*s.from);
    const bool any_to    = is_wildcard_pattern(*s.to);
    const auto from_name = gen_temp_name("row_from", s.location);
    const auto to_name   = gen_temp_name("row_to", s.location);
    std::string call;
    std::string captures;
    if (any_from && any_to) {
        call = "clear()";
    } else if (any_to) {
        call     = "erase_from(" + from_name + ")";
        captures = from_name;
    } else if (any_from) {
        call     = "erase_to(" + to_name + ")";
        captures = to_name;
    } else {
        call     = "erase(" + from_name + ", " + to_name + ")";
        captures = from_name + ", " + to_name;
    }
    std::ostringstream result;
    result << ind << "{\n";
    if (!any_from) {
        result << ind << "    const auto " << from_name << " = " << rewrite(*s.from) << ";\n";
    }
    if (!any_to) {
        result << ind << "    const auto " << to_name << " = " << rewrite(*s.to) << ";\n";
    }
    result << ind << "    cactus::runtime::entt_backend::generated_queue_structural_command(\n";
    result << ind << "        cactus::runtime::entt_backend::StructuralCommand::Kind::Remove,\n";
    result << ind << "        [" << captures << "](entt::registry& registry) {\n";
    result << ind << "            " << EnttCodegenUtils::uncompacted_relation_store_cpp(*s.resolved_relation_id) << "." << call
           << ";\n";
    result << ind << "        });\n";
    result << ind << "}\n";
    return result.str();
}

// The keep input slots one assignment changes.
static std::vector<std::uint32_t> assignment_keep_slots(const KeepSlotPlan& plan, const VarAssign& assign) {
    if (assign.accumulation.has_value()) {
        return plan.write_slots(assign.accumulation->trait, assign.accumulation->field);
    }
    if (assign.field_write.has_value()) {
        return plan.write_slots(assign.field_write->trait, assign.field_write->field);
    }
    return {};
}

static std::vector<std::uint32_t> set_keep_slots(const KeepSlotPlan& plan, const SetTraitStmt& set) {
    std::vector<std::uint32_t> slots;
    if (!set.resolved_trait_id.has_value()) {
        return slots;
    }
    for (const auto& arg : set.args) {
        std::ranges::copy(plan.write_slots(*set.resolved_trait_id, arg.name), std::back_inserter(slots));
    }
    return slots;
}

// The unit of the delta or full handler being emitted: its own writes leave it clean.
static std::optional<std::uint32_t> writing_unit() {
    const auto* body = active_scope<HandlerBodyCodegen>();
    return body == nullptr || body->handler_plan == nullptr ? std::nullopt : std::optional{body->handler_plan->index};
}

// A fold member's write: the fold reports the net change once the field's last writer ran.
static bool folded_write(const VarAssign& assign) {
    const auto* body = active_scope<HandlerBodyCodegen>();
    return body != nullptr && body->fold != nullptr && assign.field_write.has_value() &&
           std::ranges::contains(body->fold->fields, *assign.field_write);
}

// Right after a field assignment: the keep inputs it changed.
static std::string keep_write_touches(const StmtNode& stmt,
                                      const std::string& ind,
                                      const std::vector<std::string>& trait_names,
                                      const DecoratedProgram& program,
                                      const PairCodegenScope* pair_scope) {
    const auto* plan   = KeepSlotScope::active();
    const auto* assign = std::get_if<VarAssign>(&stmt.stmt);
    if (plan == nullptr || assign == nullptr || folded_write(*assign)) {
        return {};
    }
    const auto slots = assignment_keep_slots(*plan, *assign);
    if (slots.empty()) {
        return {};
    }
    return KeepSlotPlan::touches(
        slots, ind, accumulation_entity(*assign, trait_names, program, pair_scope), writing_unit());
}

// A plain write of a field a handler watches stores and touches only a changed value; empty for any other write.
static std::string compared_write(const VarAssign& assign,
                                  const std::string& lhs,
                                  const std::string& value,
                                  const std::string& entity,
                                  const std::string& ind) {
    if (folded_write(assign)) {
        return ind + lhs + " = " + value + ";\n";
    }
    const auto* plan = KeepSlotScope::active();
    if (plan == nullptr || active_scope<HandlerBodyCodegen>() == nullptr || assign.op != "=" ||
        !assign.field_write.has_value() ||
        !assign.field_write->field.has_value()) {
        return {};
    }
    const auto slots = assignment_keep_slots(*plan, assign);
    if (slots.empty() || !std::ranges::any_of(slots, [&](std::uint32_t slot) { return plan->watched_by_handlers(slot); })) {
        return {};
    }
    return changed_write(lhs, value, slots, "cactus::runtime::entt_backend::generated_change_feeds(registry)", entity,
                         writing_unit(), assign.field_write->trait.local_name + "." + *assign.field_write->field, ind);
}

// A pure patch: no attach, no projection cancel, no construction baseline.
static std::string emit_set_trait_stmt(const SetTraitStmt& s,
                                       int indent,
                                       const std::vector<std::string>& trait_names,
                                       const DecoratedProgram& program,
                                       const std::unordered_set<std::string>& pointer_aliases,
                                       const std::unordered_map<std::string, std::string>& cpp_overrides,
                                       const PairCodegenScope* pair_scope) {
    if (program.execution_graph.phases.empty()) {
        throw std::runtime_error("cpp-entt backend: `set` requires the graph-driven phase scheduler");
    }
    const std::string ind(static_cast<size_t>(indent) * 4, ' ');
    const std::string cpp         = EnttCodegenUtils::trait_cpp_name(s.resolved_trait_id, s.trait_name, program);
    const std::string target_name = gen_temp_name("target", s.location);
    const std::string value_name  = gen_temp_name("value", s.location);
    std::ostringstream result;
    result << ind << "{\n";
    result << ind << "    const auto " << target_name << " = "
           << rewrite_expr(*s.target_expr, trait_names, program, pointer_aliases, cpp_overrides, pair_scope) << ";\n";
    emit_deferred_field_values(
        result, ind + "    ", cpp, s.args, trait_names, program, pointer_aliases, cpp_overrides, pair_scope);
    result << ind << "    cactus::runtime::entt_backend::generated_queue_structural_command(\n";
    result << ind << "        cactus::runtime::entt_backend::StructuralCommand::Kind::Set,\n";
    result << ind << "        [=](entt::registry& registry) {\n";
    result << ind << "            auto* " << value_name << " = registry.valid(" << target_name
           << ") ? registry.try_get<" << cpp << ">(" << target_name << ") : nullptr;\n";
    result << ind << "            if (" << value_name << " == nullptr) { return; }\n";
    for (const auto& arg : s.args) {
        result << ind << "            " << value_name << "->" << arg.name << " = " << deferred_field_value_name(arg)
               << ";\n";
    }
    if (const auto* trait = find_ranged_trait(program, s.resolved_trait_id, s.trait_name)) {
        result << emit_clamp_projections(*trait, "(*" + value_name + ")", ind + "            ", program);
    }
    if (const auto* plan = KeepSlotScope::active()) {
        result << KeepSlotPlan::touches(set_keep_slots(*plan, s), ind + "            ", target_name);
    }
    result << ind << "        });\n";
    result << ind << "}\n";
    return result.str();
}

static std::string emit_project_trait_stmt(const ProjectTraitStmt& s,
                                           int indent,
                                           const std::vector<std::string>& trait_names,
                                           const DecoratedProgram& program,
                                           const std::unordered_set<std::string>& pointer_aliases,
                                           const std::unordered_map<std::string, std::string>& cpp_overrides,
                                           const PairCodegenScope* pair_scope) {
    std::string ind(static_cast<size_t>(indent) * 4, ' ');
    const std::string target =
        s.target_expr.has_value()
            ? rewrite_expr(**s.target_expr, trait_names, program, pointer_aliases, cpp_overrides, pair_scope)
            : "entity";
    const std::string cpp = EnttCodegenUtils::trait_cpp_name(s.resolved_trait_id, s.trait_name, program);
    const auto simple =
        s.trait_name.rfind('.') != std::string::npos ? s.trait_name.substr(s.trait_name.rfind('.') + 1) : s.trait_name;
    const auto* resolved_pt = s.resolved_trait_id.has_value()
                                  ? EnttCodegenUtils::find_trait(program, make_canonical_id(*s.resolved_trait_id))
                                  : EnttCodegenUtils::find_trait(program, simple);
    const bool is_marker    = resolved_pt == nullptr || resolved_pt->fields.empty();
    std::ostringstream result;
    result << ind << "if (registry.valid(" << target << ")) {\n";
    const auto* ranged = find_ranged_trait(program, s.resolved_trait_id, s.trait_name);
    if (ranged != nullptr) {
        const std::string existing_name  = gen_temp_name("existing", s.location);
        const std::string candidate_name = gen_temp_name("candidate", s.location);
        emit_candidate_value(result,
                             cpp,
                             target,
                             existing_name,
                             candidate_name,
                             s.args,
                             [&](const FieldAssignment& arg) {
                                 return rewrite_expr(
                                     *arg.value, trait_names, program, pointer_aliases, cpp_overrides, pair_scope);
                             },
                             ind + "    ");
        result << ind << "    if (" << emit_range_check_passes(*ranged, candidate_name) << ") {\n";
        result << emit_clamp_projections(*ranged, candidate_name, ind + "        ", program);
        result << ind << "        ::cactus::runtime::entt_backend::project_trait<" << cpp << ">(registry, " << target
               << ") = " << candidate_name << ";\n";
        result << ind << "    }\n";
    } else if (is_marker) {
        result << ind << "    ::cactus::runtime::entt_backend::project_trait<" << cpp << ">(registry, " << target << ");\n";
    } else {
        const std::string projected_name = gen_temp_name("projected", s.location);
        result << ind << "    [[maybe_unused]] auto& " << projected_name << " = ::cactus::runtime::entt_backend::project_trait<" << cpp
               << ">(registry, " << target << ");\n";
        for (const auto& arg : s.args) {
            result << ind << "    " << projected_name << "." << cpp_escaped(arg.name) << " = "
                   << rewrite_expr(*arg.value, trait_names, program, pointer_aliases, cpp_overrides, pair_scope)
                   << ";\n";
        }
    }
    result << ind << "}\n";
    return result.str();
}

// range(begin, end, step=1): the sole sanctioned counted-iteration form
// (dsl-bounded-foreach). Lowers to a native counting loop instead of the
// generic ForeachStmt path's `auto temp = <iterable>; for (const auto& v :
// temp)` — no list[T]/std::vector snapshot is constructed. begin/end/step are
// each emitted into a `const` local exactly once, giving "evaluated once" for
// free from ordinary C++ scoping. The `if (step > 0) {...} else if (step < 0)
// {...}` shape (no unconditional trailing branch) makes a runtime step of 0
// total: it falls through both arms and the loop body runs zero times,
// regardless of begin/end, rather than hanging or needing a separate
// zero-step check. The index counts in int64, so the step past the last value cannot overflow `int`.
static std::string emit_range_foreach_stmt(const ForeachStmt& s,
                                           const CallExpr& range_call,
                                           int indent,
                                           const std::vector<std::string>& trait_names,
                                           const DecoratedProgram& program,
                                           const std::unordered_set<std::string>& pointer_aliases,
                                           bool dispatcher_available,
                                           const std::unordered_map<std::string, std::string>& cpp_overrides,
                                           const PairCodegenScope* pair_scope,
                                           LexicalLocalBindings* lexical_locals,
                                           LocalNumericKinds* local_kinds) {
    const std::string ind(static_cast<size_t>(indent) * 4, ' ');
    const std::string ind1(static_cast<size_t>(indent + 1) * 4, ' ');
    const std::string ind2(static_cast<size_t>(indent + 2) * 4, ' ');

    const auto begin_name = gen_temp_name("range_begin", s.location);
    const auto end_name   = gen_temp_name("range_end", s.location);
    const auto step_name  = gen_temp_name("range_step", s.location);
    const auto begin_text = rewrite_expr(
        *range_call.args[0], trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds);
    const auto end_text = rewrite_expr(
        *range_call.args[1], trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds);
    const auto step_text =
        range_call.args.size() == 3
            ? rewrite_expr(
                  *range_call.args[2], trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds)
            : "1";

    std::string result = ind + "{\n";
    result += ind1 + "const int " + begin_name + " = " + begin_text + ";\n";
    result += ind1 + "const int " + end_name + " = " + end_text + ";\n";
    result += ind1 + "const int " + step_name + " = " + step_text + ";\n";

    const auto index_name = gen_temp_name("range_index", s.location);
    const std::string ind3(static_cast<size_t>(indent + 3) * 4, ' ');
    const auto emit_direction = [&](const std::string& compare_op) {
        auto range_locals = clone_or_empty(lexical_locals);
        auto range_kinds  = clone_or_empty(local_kinds);
        range_locals.insert(s.var_name);
        range_kinds[s.var_name] = NumericKind::Int;
        std::string branch = ind2 + "for (std::int64_t " + index_name + " = " + begin_name + "; " + index_name + " " +
                             compare_op + " " + end_name + "; " + index_name + " += " + step_name + ") {\n";
        branch += ind3 + "[[maybe_unused]] const int " + s.var_name + " = static_cast<int>(" + index_name + ");\n";
        branch += rewrite_stmt_block(s.body,
                                     indent + 3,
                                     trait_names,
                                     program,
                                     pointer_aliases,
                                     dispatcher_available,
                                     cpp_overrides,
                                     pair_scope,
                                     range_locals,
                                     range_kinds);
        branch += ind2 + "}\n";
        return branch;
    };

    result += ind1 + "if (" + step_name + " > 0) {\n";
    result += emit_direction("<");
    result += ind1 + "} else if (" + step_name + " < 0) {\n";
    result += emit_direction(">");
    result += ind1 + "}\n";
    result += ind + "}\n";
    return result;
}

// The loop header for a std.query hierarchy iterable that needs no fresh
// snapshot: a child walk over the sibling links, or a traversal into storage
// the call site keeps. Nullopt for any other iterable.
static std::optional<std::string> hierarchy_loop_header(const ForeachStmt& s,
                                                        const std::string& ind,
                                                        const DecoratedProgram& program,
                                                        const std::function<std::string(const ExprNode&)>& rewrite) {
    const auto* qcall = std::get_if<QueryCallExpr>(&s.iterable->expr);
    const auto function = qcall == nullptr ? std::nullopt : std_query_function(*qcall, program);
    if (!function.has_value()) {
        return std::nullopt;
    }
    const auto& func_name = *function;
    if (func_name == "children" && walks_child_links(*qcall)) {
        return ind + "for ([[maybe_unused]] const auto " + s.var_name +
               " : cactus::runtime::entt_backend::HierarchyChildren(registry, " +
               EnttCodegenUtils::hierarchy_index_expr(program) + ", " +
               find_named_arg_value(qcall->named_args, "of", rewrite) + ", " + hierarchy_child_view(*qcall, program) +
               ")) {\n";
    }
    if ((func_name != "hierarchy_preorder" && func_name != "hierarchy_postorder") ||
        active_scope<HandlerBodyCodegen>() == nullptr) {
        return std::nullopt;
    }
    const auto buffer    = foreach_temp_name(s, "buffer");
    const auto traversal = foreach_temp_name(s);
    return ind + "static thread_local cactus::runtime::entt_backend::HierarchyTraversalBuffer " + buffer + ";\n" + ind +
           "const auto " + traversal + " = cactus::runtime::entt_backend::hierarchy_order(" +
           hierarchy_order_args(*qcall, func_name, program) + ", " + buffer + ");\n" + ind +
           "for ([[maybe_unused]] const auto& " + s.var_name + " : " + traversal + ") {\n";
}

// Still 73 after extracting emit_emit_stmt/emit_spawn_stmt/emit_add_trait_stmt/
// emit_remove_trait_stmt/emit_project_trait_stmt (task 6.7); the visit lambda's
// own nesting is counted into the enclosing function too.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static std::string rewrite_stmt(const StmtNode& stmt,
                                int indent,
                                const std::vector<std::string>& trait_names,
                                const DecoratedProgram& program,
                                const std::unordered_set<std::string>& pointer_aliases,
                                bool dispatcher_available,
                                const std::unordered_map<std::string, std::string>& cpp_overrides,
                                const PairCodegenScope* pair_scope,
                                LexicalLocalBindings* lexical_locals,
                                LocalNumericKinds* local_kinds) {
    auto known_fields = collect_trait_fields(trait_names, program);
    std::string ind(static_cast<size_t>(indent) * 4, ' ');

    auto checks       = contract_audit::statement_checks(stmt, ind, program);
    bool write_touched = false;
    auto emitted      = std::visit(
        // Still 57 after task 6.7's extraction; remaining branches (LetStmt/VarAssign/
        // DestroyStmt/ReturnStmt/ExprStmt/IfStmt/MatchStmt/ForeachStmt) are the
        // exhaustive AST-dispatch arms, an inherent shape.
        // NOLINTNEXTLINE(readability-function-cognitive-complexity)
        [&](auto& s) -> std::string {
            using S = std::decay_t<decltype(s)>;
            if constexpr (std::is_same_v<S, LetStmt>) {
                const auto result =
                    ind + "[[maybe_unused]] " + (has_literal_string_result(*s.value) ? "std::string " : "auto ") +
                    s.name + " = " +
                    rewrite_expr(
                        *s.value, trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds) +
                    ";\n";
                if (lexical_locals != nullptr) {
                    lexical_locals->insert(s.name);
                }
                if (local_kinds != nullptr) {
                    (*local_kinds)[s.name] = infer_numeric_kind(*s.value, trait_names, program, local_kinds);
                }
                return result;
            } else if constexpr (std::is_same_v<S, VarAssign>) {
                const auto rewrite_part = [&](const ExprNode& part) {
                    return rewrite_expr(
                        part, trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds);
                };
                if (auto cell = lower_cell_assign(s, ind, program, rewrite_part); cell.has_value()) {
                    return *cell;
                }
                std::string lhs;
                if (s.target != nullptr) {
                    lhs = rewrite_expr(
                        *s.target, trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds);
                } else if (!s.path.empty()) {
                    // Dotted assignment target (`alias.field...`): reconstruct the
                    // equivalent member-access chain and lower it through the same
                    // path ordinary reads use, so `hp.health = x` resolves `hp` as
                    // the already-in-scope filter-alias/field reference.
                    ExprNode chain(ExprNode::Variant{IdentExpr{s.name, s.location}}, s.location);
                    for (const auto& segment : s.path) {
                        chain = ExprNode(
                            ExprNode::Variant{MemberExpr{
                                std::make_unique<ExprNode>(std::move(chain)), segment, std::nullopt, s.location}},
                            s.location);
                    }
                    lhs = rewrite_expr(
                        chain, trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds);
                } else {
                    const bool is_field = known_fields.contains(s.name) &&
                                          (lexical_locals == nullptr || !lexical_locals->contains(s.name));
                    const auto comp     = is_field ? find_comp_for_field(s.name, trait_names, program) : std::string{};
                    if (comp.empty()) {
                        lhs = s.name;
                    } else {
                        const auto ovr = cpp_overrides.find(comp);
                        const auto& cpp =
                            ovr != cpp_overrides.end() ? ovr->second : EnttCodegenUtils::trait_cpp_name(comp, program);
                        lhs = component_local(cpp) + "." + cpp_escaped(s.name);
                    }
                }
                if (const auto* clamped = clamped_write_target(s, program)) {
                    return emit_clamped_write(s,
                                              *clamped,
                                              ClampedWrite{.lhs    = lhs,
                                                           .value  = rewrite_part(*s.value),
                                                           .entity = accumulation_entity(s, trait_names, program, pair_scope),
                                                           .indent = ind},
                                              program);
                }
                if (s.accumulation.has_value() && s.accumulation->buffered) {
                    return ind + AccumulationPlan::table_name(s.accumulation->trait, s.accumulation->field, program) +
                           "()." + (s.op == "-=" ? "subtract(" : "add(") +
                           accumulation_entity(s, trait_names, program, pair_scope) + ", " + lhs + ", " +
                           rewrite_expr(*s.value,
                                        trait_names,
                                        program,
                                        pointer_aliases,
                                        cpp_overrides,
                                        pair_scope,
                                        local_kinds) +
                           accumulation_component(s, *s.accumulation) + ");\n";
                }
                lhs              = settled_access(s.field_write, std::move(lhs), program);
                const auto rhs   = rewrite_part(*s.value);
                const auto owner = accumulation_entity(s, trait_names, program, pair_scope);
                if (const auto link = written_link(s, program); link.has_value()) {
                    return emit_link_write(s, *link, lhs, rhs, owner, ind, program);
                }
                if (auto compared = compared_write(s, lhs, rhs, owner, ind); !compared.empty()) {
                    write_touched = true;
                    return compared;
                }
                if (const auto* call = std::get_if<CallExpr>(&s.value->expr)) {
                    if (const auto* ident = std::get_if<IdentExpr>(&call->callee->expr);
                        ident != nullptr && ident->name == "vec2" && call->args.size() == 2) {
                        const std::string prefix = ind + lhs + " " + s.op + " vec2(";
                        const std::string continuation(prefix.size(), ' ');
                        return prefix +
                               rewrite_vec_arg(*call->args[0],
                                               trait_names,
                                               program,
                                               pointer_aliases,
                                               cpp_overrides,
                                               pair_scope,
                                               local_kinds) +
                               ",\n" + continuation +
                               rewrite_vec_arg(*call->args[1],
                                               trait_names,
                                               program,
                                               pointer_aliases,
                                               cpp_overrides,
                                               pair_scope,
                                               local_kinds) +
                               ");\n";
                    }
                }
                return ind + EnttCodegenUtils::emit_compound_assignment(s, lhs, rhs) + ";\n";
            } else if constexpr (std::is_same_v<S, EmitStmt>) {
                return emit_emit_stmt(
                    s, indent, trait_names, program, pointer_aliases, dispatcher_available, cpp_overrides, pair_scope);
            } else if constexpr (std::is_same_v<S, SpawnStmt>) {
                return emit_spawn_stmt(s, indent, trait_names, program, pointer_aliases, pair_scope);
            } else if constexpr (std::is_same_v<S, AddTraitStmt>) {
                return emit_add_trait_stmt(s, indent, trait_names, program, pointer_aliases, cpp_overrides, pair_scope);
            } else if constexpr (std::is_same_v<S, RemoveTraitStmt>) {
                return emit_remove_trait_stmt(
                    s, indent, trait_names, program, pointer_aliases, cpp_overrides, pair_scope);
            } else if constexpr (std::is_same_v<S, SetTraitStmt>) {
                return emit_set_trait_stmt(s, indent, trait_names, program, pointer_aliases, cpp_overrides, pair_scope);
            } else if constexpr (std::is_same_v<S, AddRelationStmt> || std::is_same_v<S, RemoveRelationStmt>) {
                const auto rewrite = [&](const ExprNode& expr) {
                    return rewrite_expr(
                        expr, trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds);
                };
                if constexpr (std::is_same_v<S, AddRelationStmt>) {
                    return emit_add_relation_stmt(s, indent, rewrite);
                } else {
                    return emit_remove_relation_stmt(s, indent, rewrite);
                }
            } else if constexpr (std::is_same_v<S, ProjectTraitStmt>) {
                return emit_project_trait_stmt(
                    s, indent, trait_names, program, pointer_aliases, cpp_overrides, pair_scope);
            } else if constexpr (std::is_same_v<S, DestroyStmt>) {
                if (!program.execution_graph.phases.empty()) {
                    const std::string target      = s.target_expr.has_value() ? rewrite_expr(**s.target_expr,
                                                                                             trait_names,
                                                                                             program,
                                                                                             pointer_aliases,
                                                                                             cpp_overrides,
                                                                                             pair_scope,
                                                                                             local_kinds)
                                                                              : "entity";
                    const std::string target_name = gen_temp_name("target", s.location);
                    return ind + "{\n" + ind + "    const auto " + target_name + " = " + target + ";\n" + ind +
                           "    cactus::runtime::entt_backend::generated_queue_structural_command(\n" + ind +
                           "        cactus::runtime::entt_backend::StructuralCommand::Kind::Destroy,\n" + ind +
                           "        [=](entt::registry& registry) {\n" + ind + "            if (registry.valid(" +
                           target_name + ")) {\n" + ind +
                           "                ::cactus_gen::detail::cactus_destroy_entity_recursive(registry, " +
                           target_name + ");\n" + ind + "            }\n" + ind + "        }" +
                           EnttCodegenUtils::command_effect(program, ".subject = " + target_name) + ");\n" + ind +
                           "}\n";
                }
                if (s.target_expr.has_value()) {
                    std::string target = rewrite_expr(
                        **s.target_expr, trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds);
                    return ind + "if (registry.valid(" + target + ")) {\n" + ind +
                           "    ::cactus_gen::detail::cactus_destroy_entity_recursive(registry, " + target + ");\n" +
                           ind + "}\n";
                }
                return ind + "::cactus_gen::detail::cactus_destroy_entity_recursive(registry, entity);\n";
            } else if constexpr (std::is_same_v<S, ReturnStmt>) {
                if (s.value) {
                    return ind + "return " +
                           rewrite_expr(**s.value,
                                        trait_names,
                                        program,
                                        pointer_aliases,
                                        cpp_overrides,
                                        pair_scope,
                                        local_kinds) +
                           ";\n";
                }
                return ind + "return;\n";
            } else if constexpr (std::is_same_v<S, ExprStmt>) {
                return ind +
                       rewrite_expr(
                           *s.expr, trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds) +
                       ";\n";
            } else if constexpr (std::is_same_v<S, IfStmt>) {
                const auto parenthesize_condition = [](const std::string& condition) {
                    if (!condition.empty() && condition.front() == '(' && condition.back() == ')') {
                        return condition;
                    }
                    return "(" + condition + ")";
                };
                auto condition = rewrite_expr(
                    *s.condition, trait_names, program, pointer_aliases, cpp_overrides, pair_scope, local_kinds);
                if (const auto* unary = std::get_if<UnaryExpr>(&s.condition->expr);
                    unary != nullptr && unary->op == "not" &&
                    std::holds_alternative<BinaryExpr>(unary->operand->expr)) {
                    condition = rejects(rewrite_expr(*unary->operand,
                                                     trait_names,
                                                     program,
                                                     pointer_aliases,
                                                     cpp_overrides,
                                                     pair_scope,
                                                     local_kinds),
                                        gen_temp_name("admitted", s.location));
                }
                std::string result = ind + "if " + parenthesize_condition(condition) + " {\n";
                auto then_locals   = clone_or_empty(lexical_locals);
                auto then_kinds    = clone_or_empty(local_kinds);
                result += rewrite_stmt_block(s.then_body,
                                             indent + 1,
                                             trait_names,
                                             program,
                                             pointer_aliases,
                                             dispatcher_available,
                                             cpp_overrides,
                                             pair_scope,
                                             then_locals,
                                             then_kinds);
                result += ind + "}";
                for (const auto& branch : s.else_if_branches) {
                    const auto branch_condition = rewrite_expr(*branch.condition,
                                                               trait_names,
                                                               program,
                                                               pointer_aliases,
                                                               cpp_overrides,
                                                               pair_scope,
                                                               local_kinds);
                    result += " else if " + parenthesize_condition(branch_condition) + " {\n";
                    auto branch_locals = clone_or_empty(lexical_locals);
                    auto branch_kinds  = clone_or_empty(local_kinds);
                    result += rewrite_stmt_block(branch.body,
                                                 indent + 1,
                                                 trait_names,
                                                 program,
                                                 pointer_aliases,
                                                 dispatcher_available,
                                                 cpp_overrides,
                                                 pair_scope,
                                                 branch_locals,
                                                 branch_kinds);
                    result += ind + "}";
                }
                if (!s.else_body.empty()) {
                    result += " else {\n";
                    auto else_locals = clone_or_empty(lexical_locals);
                    auto else_kinds  = clone_or_empty(local_kinds);
                    result += rewrite_stmt_block(s.else_body,
                                                 indent + 1,
                                                 trait_names,
                                                 program,
                                                 pointer_aliases,
                                                 dispatcher_available,
                                                 cpp_overrides,
                                                 pair_scope,
                                                 else_locals,
                                                 else_kinds);
                    result += ind + "}";
                }
                return result + "\n";
            } else if constexpr (std::is_same_v<S, MatchStmt>) {
                const auto emit_match = [&] {
                    switch (s.kind) {
                        case MatchKind::Value:
                            return emit_value_match_stmt;
                        case MatchKind::State:
                            return emit_state_match_stmt;
                        case MatchKind::Trait:
                            return emit_trait_match_stmt;
                    }
                    std::unreachable();
                }();
                return emit_match(s,
                                  indent,
                                  trait_names,
                                  program,
                                  pointer_aliases,
                                  dispatcher_available,
                                  cpp_overrides,
                                  pair_scope,
                                  clone_or_empty(lexical_locals),
                                  clone_or_empty(local_kinds));
            } else if constexpr (std::is_same_v<S, ForeachStmt>) {
                if (const auto* range_call = std::get_if<CallExpr>(&s.iterable->expr)) {
                    const auto* range_ident = std::get_if<IdentExpr>(&range_call->callee->expr);
                    if (range_ident != nullptr && range_ident->name == "range" &&
                        (range_call->args.size() == 2 || range_call->args.size() == 3)) {
                        return emit_range_foreach_stmt(s,
                                                       *range_call,
                                                       indent,
                                                       trait_names,
                                                       program,
                                                       pointer_aliases,
                                                       dispatcher_available,
                                                       cpp_overrides,
                                                       pair_scope,
                                                       lexical_locals,
                                                       local_kinds);
                    }
                }
                const auto rewrite_arg = [&](const ExprNode& arg) {
                    return rewrite_expr(arg, trait_names, program, pointer_aliases, cpp_overrides, pair_scope);
                };
                auto result = hierarchy_loop_header(s, ind, program, rewrite_arg).value_or("");
                if (result.empty()) {
                    const auto temp = foreach_temp_name(s);
                    const bool constant_iterable =
                        std::visit([](const auto& node) {
                            if constexpr (requires { node.resolved_const_id; }) {
                                return node.resolved_const_id.has_value();
                            } else {
                                return false;
                            }
                        }, s.iterable->expr);
                    result = ind + (constant_iterable ? "const auto& " : "auto ") + temp + " = " +
                             rewrite_expr(*s.iterable,
                                          trait_names,
                                          program,
                                          pointer_aliases,
                                          cpp_overrides,
                                          pair_scope,
                                          local_kinds) +
                             ";\n";
                    result += ind + "for ([[maybe_unused]] const auto& " + s.var_name + " : " + temp + ") {\n";
                }
                auto loop_locals = clone_or_empty(lexical_locals);
                auto loop_kinds  = clone_or_empty(local_kinds);
                loop_locals.insert(s.var_name);
                result += rewrite_stmt_block(s.body,
                                             indent + 1,
                                             trait_names,
                                             program,
                                             pointer_aliases,
                                             dispatcher_available,
                                             cpp_overrides,
                                             pair_scope,
                                             loop_locals,
                                             loop_kinds);
                result += ind + "}\n";
                return result;
            } else {
                return ind + "/* unsupported stmt */\n";
            }
        },
        stmt.stmt);
    return checks + emitted + (write_touched ? std::string{} : keep_write_touches(stmt, ind, trait_names, program, pair_scope));
}

static std::string rewrite_stmt_block(const std::vector<std::unique_ptr<StmtNode>>& stmts,
                                      int indent,
                                      const std::vector<std::string>& trait_names,
                                      const DecoratedProgram& program,
                                      const std::unordered_set<std::string>& pointer_aliases,
                                      bool dispatcher_available,
                                      const std::unordered_map<std::string, std::string>& cpp_overrides,
                                      const PairCodegenScope* pair_scope,
                                      LexicalLocalBindings& lexical_locals,
                                      LocalNumericKinds& local_kinds) {
    std::string result;
    for (const auto& stmt : stmts) {
        result += rewrite_stmt(*stmt,
                               indent,
                               trait_names,
                               program,
                               pointer_aliases,
                               dispatcher_available,
                               cpp_overrides,
                               pair_scope,
                               &lexical_locals,
                               &local_kinds);
    }
    return result;
}

static std::string func_signature(const FuncNode& func, const ResolvedFunc& resolved) {
    std::string signature =
        (resolved.return_type.has_value() ? EnttCodegenUtils::value_type_to_cpp(*resolved.return_type) : "void") + " " +
        cpp_decl_name(*func.resolved_func_id) + "(";
    for (std::size_t index = 0; index < resolved.params.size(); ++index) {
        const auto& param = resolved.params[index];
        const auto type   = EnttCodegenUtils::value_type_to_cpp(param.type);
        signature += index != 0U ? ", " : "";
        signature += (is_reference_type(param.type) ? "const " + type + "&" : type) + " " + param.name;
    }
    return signature + ")";
}

// Lets constants and other code before the definitions call authored funcs.
std::string EnttSystemEmitter::emit_func_declaration(const FuncNode& func,
                                                     const DecoratedProgram& program,
                                                     bool reference_params) {
    if (func.is_extern || !func.resolved_func_id.has_value()) {
        return {};
    }
    const auto* resolved = EnttCodegenUtils::find_func(program, *func.resolved_func_id);
    if (resolved == nullptr || has_reference_params(*resolved) != reference_params ||
        !resolved->fragment_only_call.empty()) {
        return {};
    }
    return namespace_block(cpp_namespace_path(func.resolved_func_id->module), func_signature(func, *resolved) + ";\n");
}

std::string EnttSystemEmitter::emit_func(const FuncNode& func, const DecoratedProgram& program) {
    if (func.is_extern || !func.resolved_func_id.has_value()) {
        return {};
    }
    const auto* resolved = EnttCodegenUtils::find_func(program, *func.resolved_func_id);
    if (resolved == nullptr) {
        throw std::runtime_error("cpp-entt backend: missing resolved authored func '" +
                                 make_canonical_id(*func.resolved_func_id) + "'");
    }
    // It samples a texture, so only a fragment shader runs it.
    if (!resolved->fragment_only_call.empty()) {
        return {};
    }

    std::ostringstream out;
    out << func_signature(func, *resolved) << " {\n";
    LexicalLocalBindings locals;
    LocalNumericKinds param_kinds;
    for (const auto& param : resolved->params) {
        locals.insert(param.name);
        if (param.type.kind == TypeKind::Int) {
            param_kinds[param.name] = NumericKind::Int;
        } else if (param.type.kind == TypeKind::Float) {
            param_kinds[param.name] = NumericKind::Float;
        }
    }
    out << rewrite_stmt_block(func.body, 1, {}, program, {}, false, {}, nullptr, locals, param_kinds);
    out << "}\n\n";
    return namespace_block(cpp_namespace_path(func.resolved_func_id->module), out.str()) + "\n";
}

// One `[&](entt::entity <left>, entt::entity <right>) { ... }` extractor per
// sort key, with both pair bindings as parameters so a cross-binding key
// expression lowers through the ordinary pair-scope expression emitter with
// exactly the names it was authored against.
static std::vector<std::string> emit_pair_sort_key_extractors(
    std::ostringstream& out,
    const RuleNode& sys,
    const std::vector<PairBindingCodegen>& pair_binding_codegens,
    const PairCodegenScope& pair_codegen_scope,
    const DecoratedProgram& program) {
    std::vector<std::string> names;
    names.reserve(sys.order_by.size());
    for (const auto& key : sys.order_by) {
        auto name = gen_temp_name("pair_sort_key", key.location);
        out << "    auto " << name << " = [&]([[maybe_unused]] entt::entity " << pair_binding_codegens[0].scope.binding_name
            << ", [[maybe_unused]] entt::entity " << pair_binding_codegens[1].scope.binding_name << ") {\n";
        out << "        return " << rewrite_expr(*key.expression, {}, program, {}, {}, &pair_codegen_scope) << ";\n";
        out << "    };\n";
        names.push_back(std::move(name));
    }
    return names;
}

// Without a contract every clause expression is row stage.
static const RuleStaging& staging_of(const HandlerContract* contract) {
    static const RuleStaging unstaged;
    return contract == nullptr ? unstaged : contract->staging;
}

// The `where:` predicates recorded at `stage`, in source order.
static std::vector<const ExprNode*> where_at(const RuleNode& sys, const HandlerContract* contract, ClauseStage stage) {
    std::vector<const ExprNode*> predicates;
    if (!sys.where_clause.has_value()) {
        return predicates;
    }
    const auto& stages = staging_of(contract).where;
    for (std::size_t i = 0; i < sys.where_clause->predicates.size(); ++i) {
        if (stage_at(stages, i) == stage) {
            predicates.push_back(sys.where_clause->predicates[i].get());
        }
    }
    return predicates;
}

static ClauseStage binding_stage(std::size_t binding_index) {
    return binding_index == 0 ? ClauseStage::BindingLeft : ClauseStage::BindingRight;
}

static bool is_binding_stage(ClauseStage stage) {
    return stage == ClauseStage::BindingLeft || stage == ClauseStage::BindingRight;
}

// `values[i]` = `call` evaluated for member i of one binding's snapshot, where
// `call` reads the member as `cactus_member` and `prototype` names its type.
static void emit_member_table(std::ostringstream& out,
                              const std::string& values,
                              const std::string& prototype,
                              const std::string& call,
                              const std::string& binding_name) {
    out << "    std::vector<std::decay_t<decltype(" << prototype << ")>> " << values << ";\n";
    out << "    " << values << ".reserve(" << binding_name << "_snapshot.size());\n";
    out << "    for (const auto cactus_member : " << binding_name << "_snapshot) {\n";
    out << "        " << values << ".push_back(" << call << ");\n";
    out << "    }\n";
}

static std::size_t matching_paren(std::string_view cpp, std::size_t open) {
    int depth = 0;
    for (std::size_t i = open; i < cpp.size(); ++i) {
        const char c = cpp[i];
        if (c == '"' || c == '\'') {
            for (++i; i < cpp.size() && cpp[i] != c; ++i) {
                i += cpp[i] == '\\' ? 1 : 0;
            }
        } else if (c == '(') {
            ++depth;
        } else if (c == ')' && --depth == 0) {
            return i;
        }
    }
    return std::string_view::npos;
}

static bool is_name(std::string_view cpp) {
    return !cpp.empty() && std::ranges::all_of(cpp, [](const char c) {
        return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '.' || c == ':';
    });
}

// Parenthesizes `cpp` only when it is not already one primary expression, so an operand of
// `&&` never gets a redundant pair.
static std::string as_operand(const std::string& cpp) {
    const bool parenthesized = cpp.starts_with('(') && matching_paren(cpp, 0) == cpp.size() - 1;
    return parenthesized || is_name(cpp) ? cpp : "(" + cpp + ")";
}

// An `if` condition that holds when `condition` does not. A compound condition is named first:
// negating it in place reads as a De Morgan candidate to clang-tidy.
static std::string rejects(const std::string& condition, std::string_view predicate) {
    if (is_name(condition)) {
        return "!" + condition;
    }
    return std::string("const bool ").append(predicate).append(" = ").append(condition).append("; !").append(predicate);
}

// `pred0 && pred1 && ...`, each predicate lowered through `rewrite`.
static std::string where_conjunction(const std::vector<const ExprNode*>& predicates,
                                     const std::function<std::string(const ExprNode&)>& rewrite) {
    if (predicates.size() == 1) {
        return rewrite(*predicates.front());
    }
    std::string conjunction;
    for (std::size_t i = 0; i < predicates.size(); ++i) {
        conjunction += (i == 0 ? "" : " && ") + as_operand(rewrite(*predicates[i]));
    }
    return conjunction;
}

static void emit_where_predicate_conjunction(std::ostringstream& out,
                                             const std::vector<const ExprNode*>& predicates,
                                             const std::function<std::string(const ExprNode&)>& rewrite) {
    out << "        return " << where_conjunction(predicates, rewrite) << ";\n";
}

// Checks `predicates` at the start of an invocation, against live values; `exit` leaves a rejected row.
static void emit_where_guard(std::ostringstream& out,
                             const std::vector<const ExprNode*>& predicates,
                             const std::function<std::string(const ExprNode&)>& rewrite,
                             std::string_view exit = "return") {
    if (predicates.empty()) {
        return;
    }
    out << "        if (" << rejects(where_conjunction(predicates, rewrite)) << ") { " << exit << "; }\n";
}

// The conjunction of `predicates`, lowered outside any entity binding.
static std::string unbound_conjunction(const std::vector<const ExprNode*>& predicates, const DecoratedProgram& program) {
    return where_conjunction(predicates, [&](const ExprNode& predicate) {
        return rewrite_expr(predicate, {}, program, {}, {}, nullptr, nullptr);
    });
}

// The conjunction of the activation-stage predicates, or empty when there are none.
static std::string activation_condition(const RuleNode& sys,
                                        const HandlerContract* contract,
                                        const DecoratedProgram& program) {
    return unbound_conjunction(where_at(sys, contract, ClauseStage::Activation), program);
}

// An unreduced pass whose activation-stage predicates fail runs no invocation.
static void emit_activation_gate(std::ostringstream& out,
                                 const RuleNode& sys,
                                 const HandlerContract* contract,
                                 const DecoratedProgram& program) {
    const auto condition = activation_condition(sys, contract, program);
    if (condition.empty()) {
        return;
    }
    out << "    if (" << rejects(condition) << ") {\n";
    out << "        return;\n";
    out << "    }\n";
}

// The snapshot position of each entity of one binding, for per-pass tables.
static void emit_snapshot_positions(std::ostringstream& out, const std::string& name) {
    out << "    const cactus::runtime::entt_backend::SnapshotPositions cactus_positions_" << name << "(" << name
        << "_snapshot);\n";
}

// Drops the members of one binding's snapshot that fail its binding-stage
// predicates, keeping snapshot order. Returns the member test's name, or empty.
static std::string emit_binding_filter(std::ostringstream& out,
                                       const RuleNode& sys,
                                       const HandlerContract* contract,
                                       std::size_t binding_index,
                                       const PairCodegenScope& pair_codegen_scope,
                                       const DecoratedProgram& program) {
    const auto predicates = where_at(sys, contract, binding_stage(binding_index));
    if (predicates.empty()) {
        return {};
    }
    const auto& name = pair_codegen_scope.bindings[binding_index].binding_name;
    auto keep        = "cactus_keep_" + name;
    out << "    auto " << keep << " = [&](entt::entity " << name << ") {\n";
    emit_where_predicate_conjunction(out, predicates, [&](const ExprNode& predicate) {
        return rewrite_expr(predicate, {}, program, {}, {}, &pair_codegen_scope);
    });
    out << "    };\n";
    out << "    std::erase_if(" << name << "_snapshot, [&](entt::entity cactus_member) { return !" << keep
        << "(cactus_member); });\n";
    return keep;
}

// One `[&](entt::entity <left>, entt::entity <right>) { return ...; }` filter
// for a limited rule's row predicates, checked at collection (dsl-rule-limit).
// Returns the lambda's name, or empty when there are none.
static std::string emit_pair_where_filter(std::ostringstream& out,
                                          const std::vector<const ExprNode*>& predicates,
                                          const PairCodegenScope& pair_codegen_scope,
                                          const DecoratedProgram& program) {
    if (predicates.empty()) {
        return {};
    }
    auto name = gen_temp_name("pair_where", predicates.front()->location);
    out << "    auto " << name << " = [&]([[maybe_unused]] entt::entity "
        << pair_codegen_scope.bindings[0].binding_name << ", [[maybe_unused]] entt::entity "
        << pair_codegen_scope.bindings[1].binding_name << ") {\n";
    emit_where_predicate_conjunction(out, predicates, [&](const ExprNode& predicate) {
        return rewrite_expr(predicate, {}, program, {}, {}, &pair_codegen_scope);
    });
    out << "    };\n";
    return name;
}

// Sorts a pair pass's tuple buffer. A binding-stage key is computed once per
// member of its binding, every other key once per buffered tuple.
static void emit_pair_sort(std::ostringstream& out,
                           const RuleNode& sys,
                           const HandlerContract* contract,
                           const std::string& tuple_buffer_name,
                           const std::vector<PairBindingCodegen>& pair_binding_codegens,
                           const PairCodegenScope& pair_codegen_scope,
                           const DecoratedProgram& program) {
    const auto key_names =
        emit_pair_sort_key_extractors(out, sys, pair_binding_codegens, pair_codegen_scope, program);
    std::vector<std::string> row_keys;
    std::array<bool, 2> positioned{};
    for (std::size_t i = 0; i < key_names.size(); ++i) {
        const auto stage = stage_at(staging_of(contract).order_by, i);
        if (!is_binding_stage(stage)) {
            row_keys.push_back(key_names[i] + "(cactus_row.first, cactus_row.second)");
            continue;
        }
        const bool left        = stage == ClauseStage::BindingLeft;
        const auto& name       = pair_codegen_scope.bindings[left ? 0 : 1].binding_name;
        const auto member_keys = "cactus_member_keys_" + std::to_string(i);
        const auto call        = key_names[i] + (left ? "(cactus_member, entt::null)" : "(entt::null, cactus_member)");
        emit_member_table(out, member_keys, key_names[i] + "(entt::null, entt::null)", call, name);
        if (!std::exchange(positioned[left ? 0 : 1], true)) {
            emit_snapshot_positions(out, name);
        }
        auto row_key = member_keys;
        row_key += "[cactus_positions_" + name;
        row_key += left ? ".find(cactus_row.first)]" : ".find(cactus_row.second)]";
        row_keys.push_back(std::move(row_key));
    }
    emit_keyed_sort(out, sys, tuple_buffer_name, row_keys, 1);
}

// The expression a spatial plan's slots are paths into: the matched `where:`
// predicate, or the input of the matched `reduce:` aggregate.
static bool is_collider_shape(SpatialShapeKind kind) {
    return kind == SpatialShapeKind::Collider || kind == SpatialShapeKind::SweptCollider;
}

static const char* sap_proxy_function(SpatialShapeKind kind, SpatialJoinDimension dimension) {
    if (kind == SpatialShapeKind::Box) {
        return "box_proxy";
    }
    if (kind == SpatialShapeKind::AlignedBox) {
        return "aligned_box_proxy";
    }
    if (kind == SpatialShapeKind::RaySegment) {
        return "segment_proxy";
    }
    if (is_collider_shape(kind)) {
        return "collider_proxy";
    }
    return dimension == SpatialJoinDimension::Flat2D ? "circle_proxy" : "sphere_proxy";
}

// C++ for one binding's broad-phase proxy, built from that binding's shape
// slots in `predicate`. A collider proxy is an std::optional (no descriptor, no
// proxy); every other kind is a plain ProxyAabb.
struct ProxyExpression {
    std::string code;
    bool optional = false;
};

static ProxyExpression sap_proxy_expression(const SpatialShape& shape,
                                            SpatialJoinDimension dimension,
                                            const std::string& binding_name,
                                            const std::string& ordinal,
                                            const ExprNode& predicate,
                                            const PairCodegenScope& pair_codegen_scope,
                                            const DecoratedProgram& program) {
    const std::string ns = "cactus::runtime::entt_backend::";
    const bool collider  = is_collider_shape(shape.kind);
    std::ostringstream proxy;
    proxy << ns << sap_proxy_function(shape.kind, dimension) << "(" << binding_name << ", " << ordinal << ", " << ns
          << "SapSide::" << (shape.binding_index == 0 ? "Left" : "Right");
    if (collider) {
        proxy << ", " << collider_shape_cpp(*pair_codegen_scope.find(binding_name), binding_name);
    }
    for (const auto& slot : shape.slots) {
        proxy << ", " << rewrite_expr(*resolve_expr_path(predicate, slot), {}, program, {}, {}, &pair_codegen_scope);
    }
    proxy << ")";
    return ProxyExpression{.code = proxy.str(), .optional = collider};
}

static bool emit_indexed_pair_activation_if_planned(std::ostringstream& out,
                                                    const ExprNode& predicate,
                                                    const std::vector<PairBindingCodegen>& pair_binding_codegens,
                                                    const PairCodegenScope& pair_codegen_scope,
                                                    const DecoratedProgram& program,
                                                    const std::array<std::string, 2>& keeps,
                                                    const std::string& dispatch_name);
static bool emit_equality_pair_activation_if_planned(std::ostringstream& out,
                                                     const std::vector<PairBindingCodegen>& pair_binding_codegens,
                                                     const PairCodegenScope& pair_codegen_scope,
                                                     const DecoratedProgram& program,
                                                     const std::string& member_keep,
                                                     const std::string& dispatch_name);
static bool emit_grid_region_pair_activation_if_planned(std::ostringstream& out,
                                                        const std::vector<PairBindingCodegen>& pair_binding_codegens,
                                                        const PairCodegenScope& pair_codegen_scope,
                                                        const DecoratedProgram& program,
                                                        const std::array<std::string, 2>& keeps,
                                                        const std::string& dispatch_name);
static void emit_grid_region_setup(std::ostringstream& out,
                                   const GridRegionPlan& plan,
                                   const PairBindingCodegen& binding,
                                   const DecoratedProgram& program);
static void emit_grid_region_visit(std::ostringstream& out,
                                   const GridRegionPlan& plan,
                                   const std::vector<PairBindingCodegen>& pair_binding_codegens,
                                   const PairCodegenScope& pair_codegen_scope,
                                   const DecoratedProgram& program,
                                   const std::string& member_keep,
                                   const std::string& dispatch_name,
                                   const std::string& indent);

// SAP-eligible pair-rule activation: builds one
// proxy per entity of each binding's snapshot from that binding's shape slots,
// syncs the runtime broad phase, and invokes `pair_body_name` for every
// candidate in (left, right) snapshot order. `pair_body_name` re-checks the
// full `where:`, since the candidates are a conservative superset.
static void emit_sap_pair_activation(std::ostringstream& out,
                                     const SpatialJoinPlan& plan,
                                     const ExprNode& predicate,
                                     const std::vector<PairBindingCodegen>& pair_binding_codegens,
                                     const PairCodegenScope& pair_codegen_scope,
                                     const DecoratedProgram& program,
                                     const std::string& pair_body_name) {
    const std::string ns   = "cactus::runtime::entt_backend::";
    const bool flat        = plan.dimension == SpatialJoinDimension::Flat2D;
    const auto& left_name  = pair_binding_codegens[0].scope.binding_name;
    const auto& right_name = pair_binding_codegens[1].scope.binding_name;

    out << "        {\n";
    out << "            std::vector<" << ns << (flat ? "ProxyAabb2D" : "ProxyAabb3D") << "> cactus_gen_sap_proxies;\n";
    out << "            cactus_gen_sap_proxies.reserve(" << left_name << "_snapshot.size() + " << right_name
        << "_snapshot.size());\n";
    for (const auto* shape : {&plan.left, &plan.right}) {
        const auto& binding_name = pair_binding_codegens[shape->binding_index].scope.binding_name;
        out << "            for (std::size_t cactus_gen_sap_i = 0; cactus_gen_sap_i < " << binding_name
            << "_snapshot.size(); ++cactus_gen_sap_i) {\n";
        out << "                const auto " << binding_name << " = " << binding_name << "_snapshot[cactus_gen_sap_i];\n";
        const auto proxy =
            sap_proxy_expression(*shape, plan.dimension, binding_name, "cactus_gen_sap_i", predicate, pair_codegen_scope, program);
        if (proxy.optional) {
            out << "                if (const auto cactus_gen_sap_proxy = " << proxy.code << ") {\n";
            out << "                    cactus_gen_sap_proxies.push_back(*cactus_gen_sap_proxy);\n";
            out << "                }\n";
        } else {
            out << "                cactus_gen_sap_proxies.push_back(" << proxy.code << ");\n";
        }
        out << "            }\n";
    }
    out << "            " << ns << (flat ? "SapBroadPhase2D" : "SapBroadPhase3D") << " cactus_gen_sap;\n";
    out << "            cactus_gen_sap.sync(cactus_gen_sap_proxies);\n";
    out << "            for (const auto& cactus_gen_sap_pair : cactus_gen_sap.candidate_pairs()) {\n";
    out << "                " << pair_body_name
        << "(cactus_gen_sap_proxies[cactus_gen_sap_pair.left].entity, cactus_gen_sap_proxies[cactus_gen_sap_pair.right].entity);\n";
    out << "            }\n";
    out << "        }\n";
}

// One `per` part's counters: a lambda computing the part's count for a binding
// value, and {taken, cap} per value, cap computed once on the value's first
// tuple: the count expression may read the binding's own trait fields, so
// re-running it every tuple would re-evaluate that read once per tuple sharing
// the value instead of once per distinct binding value.
static std::pair<std::string, std::string> emit_limit_part_counters(std::ostringstream& out,
                                                                    const LimitPart& part,
                                                                    const PairCodegenScope& pair_codegen_scope,
                                                                    const DecoratedProgram& program) {
    auto count_expr = part.constant_count.has_value()
        ? std::to_string(*part.constant_count) : rewrite_expr(*part.count, {}, program, {}, {}, &pair_codegen_scope);
    if (part.constant_count == std::numeric_limits<int>::min()) {
        count_expr = "std::numeric_limits<int>::min()";
    }
    const auto count_name  = gen_temp_name("pair_limit_of", part.location);
    const auto counts_name = gen_temp_name("pair_partition", part.location);
    out << "    auto " << count_name << " = [&]([[maybe_unused]] entt::entity " << part.binding << ") {\n";
    out << "        return " << count_expr << ";\n";
    out << "    };\n";
    out << "    std::unordered_map<std::uint32_t, std::pair<int, int>> " << counts_name << ";\n";
    return {count_name, counts_name};
}

// The `{taken, cap}` slot of `member`'s value in one part's counters.
static void emit_limit_part_slot(std::ostringstream& out,
                                 const std::pair<std::string, std::string>& counters,
                                 const std::string& member,
                                 const std::string& slot) {
    out << "        auto [" << slot << "_it, " << slot << "_new] = " << counters.second
        << ".try_emplace(static_cast<std::uint32_t>(cactus_tuple." << member << "), 0, 0);\n";
    out << "        auto& " << slot << " = " << slot << "_it->second;\n";
    out << "        if (" << slot << "_new) { " << slot << ".second = " << counters.first << "(cactus_tuple." << member
        << "); }\n";
}

static void emit_limit_admission(std::ostringstream& out,
                                 const std::vector<std::pair<std::string, std::string>>& counters,
                                 const std::vector<std::string>& members,
                                 const std::string& reject) {
    std::string full;
    for (std::size_t index = 0; index < counters.size(); ++index) {
        const auto slot = "cactus_part" + std::to_string(index);
        emit_limit_part_slot(out, counters[index], members[index], slot);
        full += full.empty() ? "" : " || ";
        full += std::format("{0}.first >= {0}.second", slot);
    }
    out << "        if (" << full << ") { " << reject << "; }\n";
    for (std::size_t index = 0; index < counters.size(); ++index) {
        out << "        ++cactus_part" << index << ".first;\n";
    }
}
// The truncation replay for a limited pair rule (dsl-rule-limit): one linear
// pass over the already-filtered (and, when `order by:` is present, sorted)
// tuple buffer. A global limit counts into a single implicit partition; a
// `per <binding>` part keys a counter on that binding's entity handle and
// evaluates its own count expression once per distinct partition value. With
// one part, partitions resolve independently of each other; with two, a tuple
// is retained only while both of its values are under their caps, which walks
// the ordered buffer as a greedy matching.
static void emit_pair_limit_replay(std::ostringstream& out,
                                   const RuleNode& sys,
                                   const std::string& tuple_buffer_name,
                                   const std::string& pair_body_name,
                                   const PairCodegenScope& pair_codegen_scope,
                                   const DecoratedProgram& program) {
    const auto& limit = *sys.limit;
    if (limit.parts.empty()) {
        const auto count_expr = rewrite_expr(*limit.count, {}, program, {}, {}, &pair_codegen_scope);
        const auto limit_name = gen_temp_name("pair_limit", limit.location);
        const auto taken_name = gen_temp_name("pair_taken", limit.location);
        out << "    const int " << limit_name << " = " << count_expr << ";\n";
        out << "    int " << taken_name << " = 0;\n";
        out << "    for (const auto& cactus_tuple : " << tuple_buffer_name << ") {\n";
        out << "        if (" << taken_name << " >= " << limit_name << ") { break; }\n";
        out << "        ++" << taken_name << ";\n";
        out << "        " << pair_body_name << "(cactus_tuple.first, cactus_tuple.second);\n";
        out << "    }\n";
        return;
    }
    const auto member_of = [&](const LimitPart& part) {
        return std::string(pair_codegen_scope.bindings[0].binding_name == part.binding ? "first" : "second");
    };
    std::vector<std::pair<std::string, std::string>> counters;
    counters.reserve(limit.parts.size());
    for (const auto& part : limit.parts) {
        counters.push_back(emit_limit_part_counters(out, part, pair_codegen_scope, program));
    }
    out << "    for (const auto& cactus_tuple : " << tuple_buffer_name << ") {\n";
    std::vector<std::string> members;
    members.reserve(limit.parts.size());
    for (const auto& part : limit.parts) {
        members.push_back(member_of(part));
    }
    emit_limit_admission(out, counters, members, "continue");
    out << "        " << pair_body_name << "(cactus_tuple.first, cactus_tuple.second);\n";
    out << "    }\n";
}

static std::string pair_member_test(const PairBindingCodegen& binding,
                                    const std::string& keep,
                                    const std::string& entity) {
    return member_test_cpp(binding, entity) + (keep.empty() ? "" : " && " + keep + "(" + entity + ")");
}

static const RelationTestExpr& relation_rows_test(const RuleNode& sys, const RelationRowsPlan& rows) {
    return std::get<RelationTestExpr>(
        resolve_expr_path(*sys.where_clause->predicates.at(rows.predicate_index), rows.test)->expr);
}

// Fills `partners` with the right-binding members `rows` links to `left`, oldest first.
static void emit_relation_partners(std::ostringstream& out,
                                   const RuleNode& sys,
                                   const RelationRowsPlan& rows,
                                   const std::string& left,
                                   const std::string& membership,
                                   const std::string& partners,
                                   const DecoratedProgram& program) {
    const auto& test = relation_rows_test(sys, rows);
    out << "            cactus::runtime::entt_backend::relation_partners<" << (rows.left_is_from ? "true" : "false")
        << ">(registry, " << EnttCodegenUtils::relation_reader_cpp(program, test.relation) << ", " << left
        << ", [&](entt::entity cactus_member) { return " << membership << "; }, " << partners << ");\n";
}

// Invokes `dispatch_name` for every tuple the relation test admits, in product
// order: the left snapshot in order, each left entity's partners oldest first.
static bool emit_relation_test_pair_activation_if_planned(std::ostringstream& out,
                                                          const RuleNode& sys,
                                                          const std::vector<PairBindingCodegen>& pair_binding_codegens,
                                                          const DecoratedProgram& program,
                                                          const std::string& member_keep,
                                                          const std::string& dispatch_name) {
    if (active_pass().join != JoinMethod::RelationRows) {
        return false;
    }
    const auto* plan = active_pass().pair_plan;
    const auto& left      = pair_binding_codegens[0].scope.binding_name;
    const auto& right     = pair_binding_codegens[1];
    const auto partners   = gen_temp_name("partners", sys.location);
    const auto membership = pair_member_test(right, member_keep, "cactus_member");
    out << "        std::vector<entt::entity> " << partners << ";\n";
    out << "        for (const auto " << left << " : " << left << "_snapshot) {\n";
    emit_relation_partners(out, sys, *plan->rows, left, membership, partners, program);
    out << "            for (const auto " << right.scope.binding_name << " : " << partners << ") {\n";
    out << "                " << dispatch_name << "(" << left << ", " << right.scope.binding_name << ");\n";
    out << "            }\n";
    out << "        }\n";
    return true;
}

// Invokes `dispatch_name` for the union of every branch's partners, in product
// order: each left entity's candidates oldest first, each once.
static bool emit_union_pair_activation_if_planned(std::ostringstream& out,
                                                  const RuleNode& sys,
                                                  const std::vector<PairBindingCodegen>& pair_binding_codegens,
                                                  const PairCodegenScope& pair_codegen_scope,
                                                  const DecoratedProgram& program,
                                                  const std::string& member_keep,
                                                  const std::string& dispatch_name) {
    if (active_pass().join != JoinMethod::Union) {
        return false;
    }
    const auto* plan = active_pass().pair_plan;
    const auto& left      = pair_binding_codegens[0].scope.binding_name;
    const auto& right     = pair_binding_codegens[1];
    const auto candidates = gen_temp_name("candidates", sys.location);
    const auto partners   = gen_temp_name("partners", sys.location);
    const auto membership = pair_member_test(right, member_keep, "cactus_member");
    out << "        std::vector<entt::entity> " << candidates << ";\n";
    out << "        std::vector<entt::entity> " << partners << ";\n";
    out << "        for (const auto " << left << " : " << left << "_snapshot) {\n";
    out << "            " << candidates << ".clear();\n";
    for (const auto& branch : plan->union_branches) {
        if (branch.rows.has_value()) {
            emit_relation_partners(out, sys, *branch.rows, left, membership, partners, program);
            out << "            " << candidates << ".insert(" << candidates << ".end(), " << partners << ".begin(), "
                << partners << ".end());\n";
            continue;
        }
        const auto& key   = *branch.identity;
        const auto* query = resolve_expr_path(*sys.where_clause->predicates.at(key.predicate_index), key.query);
        out << "            if (const entt::entity cactus_member = "
            << rewrite_expr(*query, {}, program, {}, {}, &pair_codegen_scope) << "; registry.valid(cactus_member) && "
            << membership << ") { " << candidates << ".push_back(cactus_member); }\n";
    }
    out << "            cactus::runtime::entt_backend::sort_unique_in_creation_order(registry, " << candidates << ");\n";
    out << "            for (const auto " << right.scope.binding_name << " : " << candidates << ") {\n";
    out << "                " << dispatch_name << "(" << left << ", " << right.scope.binding_name << ");\n";
    out << "            }\n";
    out << "        }\n";
    return true;
}

// Every tuple of a pass with no recipient: the pass's plan when one applies,
// else the full product.
static void emit_unrecipient_pair_activation(std::ostringstream& out,
                                             const RuleNode& sys,
                                             const HandlerContract* contract,
                                             const std::vector<PairBindingCodegen>& pair_binding_codegens,
                                             const PairCodegenScope& pair_codegen_scope,
                                             const DecoratedProgram& program,
                                             const std::array<std::string, 2>& keeps,
                                             const std::string& dispatch_name) {
    const auto& left  = pair_binding_codegens[0];
    const auto& right = pair_binding_codegens[1];
    const auto* spatial_root = spatial_join_root(sys, contract);
    if (spatial_root != nullptr) {
        if (!emit_indexed_pair_activation_if_planned(
                out, *spatial_root, pair_binding_codegens, pair_codegen_scope, program, keeps,
                dispatch_name)) {
            emit_sap_pair_activation(out,
                                     *contract->spatial_join,
                                     *spatial_root,
                                     pair_binding_codegens,
                                     pair_codegen_scope,
                                     program,
                                     dispatch_name);
        }
        return;
    }
    if (emit_equality_pair_activation_if_planned(out, pair_binding_codegens, pair_codegen_scope, program,
                                                 keeps[1], dispatch_name) ||
        emit_relation_test_pair_activation_if_planned(out, sys, pair_binding_codegens, program, keeps[1],
                                                      dispatch_name) ||
        emit_union_pair_activation_if_planned(out, sys, pair_binding_codegens, pair_codegen_scope, program,
                                              keeps[1], dispatch_name) ||
        emit_grid_region_pair_activation_if_planned(out, pair_binding_codegens, pair_codegen_scope, program,
                                                    keeps, dispatch_name)) {
        return;
    }
    out << "        for (auto " << left.scope.binding_name << " : " << left.scope.binding_name << "_snapshot) {\n";
    out << "            for (auto " << right.scope.binding_name << " : " << right.scope.binding_name << "_snapshot) {\n";
    out << "                " << dispatch_name << "(" << left.scope.binding_name << ", " << right.scope.binding_name
        << ");\n";
    out << "            }\n";
    out << "        }\n";
}

static std::optional<std::vector<const ExprNode*>> equality_residual(const RuleNode& sys,
                                                                     const HandlerContract* contract,
                                                                     const std::vector<const ExprNode*>& predicates,
                                                                     bool right_indexed);

// Reads each trait `exprs` read through `binding` once into a local, and has
// `scope` lower those reads to it. Only pure clause code is hoisted: a handler
// body may write, and a write can move a component the local refers to.
static std::string hoist_reads(PairCodegenScope& scope,
                               std::size_t binding,
                               const std::vector<const ExprNode*>& exprs,
                               const DecoratedProgram& program,
                               const std::string& indent) {
    auto& target = scope.bindings.at(binding);
    if (target.writable || target.row) {
        return {};
    }
    std::vector<std::pair<SymbolId, std::string>> traits;
    for (const auto* expr : exprs) {
        visit_expression(*expr, [&](const ExprNode& node) {
            const auto* access = std::get_if<TraitAccessExpr>(&node.expr);
            if (access == nullptr || access->pair_binding_index != binding || !access->resolved_trait_id.has_value() ||
                access->named_ref().has_value() ||
                std::ranges::contains(traits, *access->resolved_trait_id, &std::pair<SymbolId, std::string>::first)) {
                return;
            }
            traits.emplace_back(*access->resolved_trait_id, access->trait_name);
        });
    }
    std::string reads;
    for (const auto& [trait, name] : traits) {
        target.hoisted.push_back(trait);
        reads += indent + "[[maybe_unused]] const auto& " + hoisted_read_name(target, target.hoisted.size() - 1) +
                 " = registry.get<const " +
                 EnttCodegenUtils::trait_cpp_name(trait, name, program) + ">(" + target.binding_name + ");\n";
    }
    return reads;
}

// `hoist_reads` for both bindings of a pair tuple.
static std::string hoist_pair_reads(PairCodegenScope& scope,
                                    const std::vector<const ExprNode*>& exprs,
                                    const DecoratedProgram& program,
                                    const std::string& indent) {
    return hoist_reads(scope, 0, exprs, program, indent) + hoist_reads(scope, 1, exprs, program, indent);
}

// Counted in headless builds: the rows a phase handler's pass runs its body for.
// A full fold member runs its whole pass, but only the rows whose written entity is in the fold's run.
static std::string handler_row_count(const EventHandlerNode& handler, const std::string& indent) {
    const bool phase = handler.resolved_trigger.has_value() && handler.resolved_trigger->kind == HandlerTriggerKind::Phase;
    if (!phase) {
        return {};
    }
    const auto* body = active_scope<HandlerBodyCodegen>();
    const auto filter =
        body == nullptr || body->fold_target.empty()
            ? std::string{}
            : indent + "if (cactus_dirty.has_value() && !cactus_fold.contains(" + body->fold_target + ")) {\n" + indent + "    return;\n" + indent + "}\n";
    return filter + indent + "cactus::runtime::entt_backend::count_handler_row();\n";
}

// A pair handler snapshots both bindings' live memberships up
// front (deterministic, creation-ordinal order), then iterates
// their directed Cartesian product left-binding-major without
// ever materializing the full tuple list. Component access inside
// the body is read-only (const) unless a provably-one `limit: ... per`
// made one binding writable, matching what semantic analysis enforced.
static void emit_pair_handler_body(std::ostringstream& out,
                                   const RuleNode& sys,
                                   const EventHandlerNode& handler,
                                   const std::vector<PairBindingCodegen>& pair_binding_codegens,
                                   const PairCodegenScope& pair_codegen_scope,
                                   const DecoratedProgram& program,
                                   const HandlerContract* contract,
                                   const std::string* tuple_body = nullptr) {
    for (std::size_t index = 0; index < pair_binding_codegens.size(); ++index) {
        emit_pair_binding_snapshot(
            out, pair_binding_codegens[index], 1, !where_at(sys, contract, binding_stage(index)).empty());
    }
    const std::array<std::string, 2> keeps{
        emit_binding_filter(out, sys, contract, 0, pair_codegen_scope, program),
        emit_binding_filter(out, sys, contract, 1, pair_codegen_scope, program)};
    const auto& left  = pair_binding_codegens[0];
    const auto& right = pair_binding_codegens[1];
    LexicalLocalBindings pair_locals;
    for (const auto& binding : pair_binding_codegens) {
        pair_locals.insert(binding.scope.binding_name);
    }
    LocalNumericKinds pair_kinds;
    // Rendered one level deeper (5) than the innermost loop body (4) because
    // the body is wrapped in a per-invocation lambda: a bare `return`
    // spliced directly into a raw loop body would exit this whole generated
    // function on the first tuple that hits it (see dsl-pair-relations,
    // "Early return rejects only the current tuple") instead of ending just
    // that tuple's invocation.
    const auto pair_body =
        tuple_body != nullptr
            ? *tuple_body
            : rewrite_stmt_block(handler.body, 5, {}, program, {}, false, {}, &pair_codegen_scope, pair_locals, pair_kinds);
    const auto pair_body_name = gen_temp_name("pair_body", handler.location);
    const bool limited        = sys.limit.has_value();
    // dsl-rule-order-by on a pair domain: a pair pass has no backing component
    // pool for registry.sort<> to permute, so an ordered rule buffers its
    // tuples and sorts the buffer instead, with the same keyed sort the unary
    // path uses. Every dispatch site below then feeds the collector rather than
    // invoking the body directly, and the sorted buffer is replayed once at
    // the end. A rule without `order by:` pays none of this and keeps
    // streaming exactly as before.
    // dsl-rule-limit reuses that same buffer: truncation has to see the whole
    // candidate sequence in order before it can decide which tuples occupy
    // slots, so a limited rule materializes even without `order by:`.
    const bool ordered           = !sys.order_by.empty();
    const bool buffered          = ordered || limited;
    const auto tuple_buffer_name = gen_temp_name("pair_tuples", handler.location);
    const auto dispatch_name     = buffered ? gen_temp_name("pair_collect", handler.location) : pair_body_name;
    // The tuple body is defined once as a named lambda and every dispatch
    // site below (and emit_sap_pair_activation, when spatial broadphase
    // applies) calls it by name instead of re-splicing its own copy. Every
    // call site already binds the pair to locals named exactly left/right's
    // binding names, so the lambda's parameters are those same two names —
    // no per-site parameter mapping is needed.
    const auto row_predicates = where_at(sys, contract, ClauseStage::Row);
    auto guard_scope             = pair_codegen_scope;
    const auto rewrite_predicate = [&](const ExprNode& predicate) {
        return rewrite_expr(predicate, {}, program, {}, {}, &guard_scope);
    };
    const auto emit_guard = [&](const std::vector<const ExprNode*>& predicates) {
        guard_scope = pair_codegen_scope;
        out << hoist_pair_reads(guard_scope, predicates, program, "        ");
        emit_where_guard(out, predicates, rewrite_predicate);
    };
    const auto lambda_head = [&](const std::string& name) {
        out << "    auto " << name << " = [&]([[maybe_unused]] entt::entity " << left.scope.binding_name
            << ", [[maybe_unused]] entt::entity " << right.scope.binding_name << ") {\n";
    };
    // An equality lookup proves part of `where:`, so the tuples it yields check
    // only the rest; recipient tuples come from the snapshot and check it all.
    const auto residual =
        buffered ? std::nullopt : equality_residual(sys, contract, row_predicates, true);
    const bool planned      = residual.has_value() && *residual != row_predicates;
    const auto planned_name = gen_temp_name("pair_planned", handler.location);
    lambda_head(planned ? planned_name : pair_body_name);
    out << "        cactus::runtime::entt_backend::count_candidate();\n";
    if (planned) {
        emit_guard(*residual);
    } else if (!limited) {
        emit_guard(row_predicates);
    }
    out << handler_row_count(handler, "        ");
    out << pair_body;
    out << "    };\n";
    if (planned) {
        lambda_head(pair_body_name);
        emit_guard(row_predicates);
        out << "        " << planned_name << "(" << left.scope.binding_name << ", " << right.scope.binding_name
            << ");\n";
        out << "    };\n";
    }
    // A limited rule's row predicates run here, at collection, so a rejected
    // candidate never reaches the buffer and therefore can never occupy a
    // slot truncation would otherwise have given it (dsl-rule-limit).
    const auto where_filter_name =
        limited ? emit_pair_where_filter(out, row_predicates, pair_codegen_scope, program) : std::string{};
    if (buffered) {
        out << "    std::vector<std::pair<entt::entity, entt::entity>> " << tuple_buffer_name << ";\n";
        out << "    auto " << dispatch_name << " = [&](entt::entity cactus_left, entt::entity cactus_right) {\n";
        if (!where_filter_name.empty()) {
            out << "        if (!" << where_filter_name << "(cactus_left, cactus_right)) { return; }\n";
        }
        out << "        " << tuple_buffer_name << ".emplace_back(cactus_left, cactus_right);\n";
        out << "    };\n";
    }
    const auto emit_tuple_invocation = [&out, &dispatch_name, &left, &right]() {
        out << "                " << dispatch_name << "(" << left.scope.binding_name << ", "
            << right.scope.binding_name << ");\n";
    };
    // Recipient-targeted delivery: only tuples incident to the
    // recipient run (targeted-event-delivery, "Pair target routes to
    // incident tuples"). A tuple where both bindings equal the
    // recipient is covered exactly once, by the first block below.
    // Membership is tested with all_of<> against the binding's own
    // component set (an O(1) sparse-set check) rather than scanning
    // the snapshot vector, since the snapshot was built moments
    // earlier from that same view and cannot have changed since.
    const auto recipient_name = gen_temp_name("recipient", sys.location);
    out << "    if (cactus_recipient.has_value()) {\n";
    out << "        const auto " << recipient_name << " = *cactus_recipient;\n";
    out << "        if (" << pair_member_test(left, keeps[0], recipient_name) << ") {\n";
    out << "            auto " << left.scope.binding_name << " = " << recipient_name << ";\n";
    if (const auto* region = active_pass().grid; region != nullptr) {
        emit_grid_region_setup(out, *region, right, program);
        emit_grid_region_visit(out, *region, pair_binding_codegens, pair_codegen_scope, program, keeps[1], dispatch_name,
                               "            ");
    } else {
        out << "            for (auto " << right.scope.binding_name << " : " << right.scope.binding_name
            << "_snapshot) {\n";
        emit_tuple_invocation();
        out << "            }\n";
    }
    out << "        }\n";
    out << "        if (" << pair_member_test(right, keeps[1], recipient_name) << ") {\n";
    out << "            for (auto " << left.scope.binding_name << " : " << left.scope.binding_name << "_snapshot) {\n";
    out << "                if (" << left.scope.binding_name << " == " << recipient_name << ") { continue; }\n";
    out << "                auto " << right.scope.binding_name << " = " << recipient_name << ";\n";
    emit_tuple_invocation();
    out << "            }\n";
    out << "        }\n";
    out << "    } else {\n";
    emit_unrecipient_pair_activation(out, sys, contract, pair_binding_codegens, pair_codegen_scope, program, keeps,
                                     planned ? planned_name : dispatch_name);
    out << "    }\n";
    if (!buffered) {
        return;
    }
    if (ordered) {
        // Stable: tuples with equal keys keep the pass's own left-binding-major
        // collection order (dsl-rule-order-by).
        emit_pair_sort(out, sys, contract, tuple_buffer_name, pair_binding_codegens, pair_codegen_scope, program);
    }
    if (limited) {
        emit_pair_limit_replay(out, sys, tuple_buffer_name, pair_body_name, pair_codegen_scope, program);
        return;
    }
    out << "    for (const auto& cactus_tuple : " << tuple_buffer_name << ") {\n";
    out << "        " << pair_body_name << "(cactus_tuple.first, cactus_tuple.second);\n";
    out << "    }\n";
}

static void emit_selectionless_handler_body(std::ostringstream& out,
                                            const EventHandlerNode& handler,
                                            const std::vector<std::string>& filter_traits,
                                            const DecoratedProgram& program,
                                            const std::unordered_map<std::string, std::string>& filter_cpp_overrides) {
    out << "    (void)registry;\n";
    out << rule_trace::hook(program, "rule_trace_single_row()", "    ");
    auto lexical_locals = handler_lexical_locals(handler);
    LocalNumericKinds local_kinds;
    out << rewrite_stmt_block(
        handler.body, 1, filter_traits, program, {}, false, filter_cpp_overrides, nullptr, lexical_locals, local_kinds);
}

// Recipient-targeted delivery's call to the shared handler-body lambda, gated
// by whichever of the retained `where:` predicate and the domain `limit:`
// count apply (either, both, or neither) — extracted so the branching lives
// in one place instead of the enclosing function.
static void emit_recipient_handler_call(std::ostringstream& out,
                                        const std::string& handler_body_name,
                                        bool has_retained_where,
                                        bool limited,
                                        const std::string& where_filter_name,
                                        const std::string& limit_name,
                                        const std::function<void(std::ostringstream&)>& call_args) {
    const bool guarded = has_retained_where || limited;
    if (guarded) {
        out << "            if (";
        if (has_retained_where) {
            out << where_filter_name << "(entity";
            call_args(out);
            out << ")";
        }
        if (limited) {
            out << (has_retained_where ? " && " : "") << limit_name << " > 0";
        }
        out << ") {\n";
    }
    out << "            " << handler_body_name << "(entity";
    call_args(out);
    out << ");\n";
    if (guarded) {
        out << "            }\n";
    }
}

// `filter` is the rule's own clause, or its effective clause for a lifecycle
// trigger; `recipient_only` omits the broadcast pass for handlers that are only
// ever delivered to one entity; `prelude` is spliced into the body lambda.
struct HandlerDomainCodegen {
    HandlerDomainCodegen()                                                  = default;
    HandlerDomainCodegen(const HandlerDomainCodegen&)                       = default;
    HandlerDomainCodegen& operator=(const HandlerDomainCodegen&)            = default;
    HandlerDomainCodegen(HandlerDomainCodegen&&) noexcept(false)            = default;
    HandlerDomainCodegen& operator=(HandlerDomainCodegen&&) noexcept(false) = default;
    ~HandlerDomainCodegen()                                                 = default;
    FilterClause filter;
    std::vector<FilterBinding> filter_bindings_list;
    std::vector<std::string> filter_traits;
    std::vector<std::string> filter_cpp_types;
    std::vector<std::string> exclude_cpp_types;
    // lookup_name/simple_name → canonical cpp name, so rewrite_expr/rewrite_stmt
    // resolve ambiguous traits (e.g. WorldTransform in both flat and volume).
    std::unordered_map<std::string, std::string> filter_cpp_overrides;
    bool recipient_only = false;
    std::string prelude;
};

static HandlerDomainCodegen build_handler_domain(const FilterClause& filter,
                                                 const FilterClause& exclude,
                                                 const DecoratedProgram& program) {
    HandlerDomainCodegen domain;
    domain.filter               = filter;
    domain.filter_bindings_list = filter_bindings(filter, program);
    domain.filter_traits        = filter_trait_names(filter, program);
    domain.filter_cpp_types     = filter_cpp_type_names(filter, program);
    domain.exclude_cpp_types    = filter_cpp_type_names(exclude, program);
    for (const auto& binding : domain.filter_bindings_list) {
        domain.filter_cpp_overrides.emplace(binding.trait_name, binding.cpp_type_name);
        domain.filter_cpp_overrides.emplace(binding.lookup_name, binding.cpp_type_name);
    }
    return domain;
}

// Where a unary pass counts its rows for --trace-rules. A limited pass counts a
// candidate where it walks it, before the limit and its where: filter.
struct RowTraceHooks {
    std::string body_entry;
    std::string after_where;
    std::string walk;
};

static RowTraceHooks row_trace_hooks(const DecoratedProgram& program, bool limited) {
    const std::string count_row = "cactus::runtime::entt_backend::count_domain_row();\n";
    if (limited) {
        return {.body_entry  = rule_trace::hook(program, "rule_trace_run()", "        "),
                .after_where = {},
                .walk        = "            " + count_row +
                        rule_trace::hook(program, "rule_trace_candidate()", "            ")};
    }
    return {.body_entry  = "        " + count_row + rule_trace::hook(program, "rule_trace_candidate()", "        "),
            .after_where = rule_trace::hook(program, "rule_trace_run()", "        "),
            .walk        = {}};
}

// ── Fused projections (projection-fusion) ───────────────────────────────────

// A fused trait a reader reads, and the C++ local its rows bind it to.
struct FusedRead {
    const FusionPlan* plan = nullptr;
    std::string cpp;
    std::string local;
};

static std::optional<HandlerIdentity> handler_identity(const RuleNode& rule, const EventHandlerNode& handler) {
    if (!rule.resolved_rule_id.has_value() || !handler.resolved_trigger.has_value()) {
        return std::nullopt;
    }
    return HandlerIdentity{.rule = *rule.resolved_rule_id, .trigger = *handler.resolved_trigger};
}

static std::vector<FusedRead> fused_reads(const PassPlan& pass) {
    std::vector<FusedRead> reads;
    for (const auto* plan : pass.fused) {
        auto cpp = EnttCodegenUtils::trait_cpp_name(plan->trait);
        reads.push_back(FusedRead{.plan = plan, .cpp = cpp, .local = component_local(cpp)});
    }
    return reads;
}

static bool trait_has_data(const DecoratedProgram& program, const std::string& lookup_name) {
    const auto* found = EnttCodegenUtils::find_trait(program, lookup_name);
    return found != nullptr && !found->fields.empty();
}

static bool trait_has_data(const DecoratedProgram& program, const SymbolId& trait) {
    return trait_has_data(program, make_canonical_id(trait));
}

// The reader's bindings of traits it reads stored, not fused.
static std::vector<FilterBinding> stored_bindings(const std::vector<FilterBinding>& bindings,
                                                  const std::vector<FusedRead>& fused) {
    std::vector<FilterBinding> stored;
    std::ranges::copy_if(bindings, std::back_inserter(stored), [&](const FilterBinding& binding) {
        return !std::ranges::contains(fused, binding.cpp_type_name, &FusedRead::cpp);
    });
    return stored;
}

// The projector's own traits its fields read, in filter order: the fused value's parameters.
struct FusedParam {
    std::string cpp;
    std::optional<std::string> alias;
};

static std::vector<FusedParam> fused_value_params(const FusionPlan& plan, const DecoratedProgram& program) {
    const auto& handlers = program.execution_graph.handlers;
    const auto projector = std::ranges::find(handlers, plan.projector, &HandlerNode::identity);
    std::vector<FusedParam> params;
    for (const auto& entry : plan.rule->filter.entries) {
        if (!entry.resolved_trait_id.has_value() || projector == handlers.end() ||
            !projector->contract.reads.contains(*entry.resolved_trait_id) ||
            !trait_has_data(program, *entry.resolved_trait_id)) {
            continue;
        }
        auto cpp = EnttCodegenUtils::trait_cpp_name(entry.resolved_trait_id, entry.qualified_name, program);
        if (std::ranges::none_of(params, [&](const FusedParam& param) { return param.cpp == cpp; })) {
            params.push_back(FusedParam{.cpp = std::move(cpp), .alias = entry.alias});
        }
    }
    return params;
}

// The projected value of a row whose parameter components `component(type)` names.
static std::string fused_value_call(const FusionPlan& plan,
                                    const DecoratedProgram& program,
                                    const std::function<std::string(const std::string&)>& component) {
    std::vector<std::string> args;
    for (const auto& param : fused_value_params(plan, program)) {
        args.push_back(component(param.cpp));
    }
    return rule_function_name(*plan.rule, program, "fused").ref() + "(" + join_strings(args, ", ") + ")";
}

static std::string fused_value_of(const FusionPlan& plan, const DecoratedProgram& program, const std::string& entity) {
    return fused_value_call(
        plan, program, [&](const std::string& cpp) { return "registry.get<" + cpp + ">(" + entity + ")"; });
}

static std::string traits_cpp(const std::vector<SymbolId>& traits) {
    std::vector<std::string> names;
    names.reserve(traits.size());
    for (const auto& trait : traits) {
        names.push_back(EnttCodegenUtils::trait_cpp_name(trait));
    }
    return join_strings(names, ", ");
}

// Whether the live `entity` is in the fused projector's domain.
static std::string plain_domain_test(const FusionPlan& plan, const std::string& entity) {
    auto test = "registry.all_of<" + traits_cpp(plan.selection) + ">(" + entity + ")";
    if (!plan.exclusion.empty()) {
        test += " && !registry.any_of<" + traits_cpp(plan.exclusion) + ">(" + entity + ")";
    }
    return test;
}


EnttSystemEmitter::FusedEntry EnttSystemEmitter::fused_entry(const FusionPlan& plan,
                                                             const DecoratedProgram& program,
                                                             const std::string& entity) {
    const auto cpp    = EnttCodegenUtils::trait_cpp_name(plan.trait);
    const auto stored = "registry.all_of<" + cpp + ">(" + entity + ")";
    return FusedEntry{.present = stored + " || (" + plain_domain_test(plan, entity) + ")",
                      .value   = stored + " ? registry.get<" + cpp + ">(" + entity + ") : " +
                               fused_value_of(plan, program, entity)};
}

std::string EnttSystemEmitter::emit_fused_value(const FusionPlan& plan, const DecoratedProgram& program) {
    const auto domain = build_handler_domain(plan.rule->filter, plan.rule->exclude, program);
    const auto cpp    = EnttCodegenUtils::trait_cpp_name(plan.trait);
    const auto params = fused_value_params(plan, program);
    std::ostringstream out;
    out << "[[nodiscard]] inline " << cpp << " " << rule_function_name(*plan.rule, program, "fused").name << "(";
    for (std::size_t index = 0; index < params.size(); ++index) {
        out << (index == 0 ? "" : ", ") << "const " << params[index].cpp << "& " << component_local(params[index].cpp);
    }
    out << ") {\n";
    for (const auto& param : params) {
        if (param.alias.has_value()) {
            out << "    const auto& " << *param.alias << " = " << component_local(param.cpp) << ";\n";
        }
    }
    out << "    " << cpp << " value{};\n";
    for (const auto& arg : plan.statement->args) {
        out << "    value." << cpp_escaped(arg.name) << " = "
            << rewrite_expr(*arg.value, domain.filter_traits, program, {}, domain.filter_cpp_overrides) << ";\n";
    }
    out << "    return value;\n";
    out << "}\n\n";
    return out.str();
}

// One source of a fused reader's rows: for each fused read, the rows another rule stored it on,
// or the projector's domain, whose bit is set in `plain`.
struct SourceTrait {
    std::string cpp;
    bool data = false;
};

struct RowSource {
    std::vector<SourceTrait> include;
    std::vector<std::string> exclude;
    unsigned plain = 0;

    [[nodiscard]] std::string view() const {
        std::vector<std::string> types;
        types.reserve(include.size());
        for (const auto& trait : include) {
            types.push_back(trait.cpp);
        }
        return "registry.view<" + join_strings(types, ", ") + ">(" +
               (exclude.empty() ? std::string{} : "entt::exclude<" + join_strings(exclude, ", ") + ">") + ")";
    }
};

static void add_source_trait(std::vector<SourceTrait>& traits, SourceTrait trait) {
    if (!std::ranges::contains(traits, trait.cpp, &SourceTrait::cpp)) {
        traits.push_back(std::move(trait));
    }
}

// Narrows `source` to the fused projector's domain.
static void add_plain_domain(RowSource& source, const FusionPlan& plan, const DecoratedProgram& program) {
    for (const auto& trait : plan.selection) {
        add_source_trait(source.include,
                         SourceTrait{.cpp = EnttCodegenUtils::trait_cpp_name(trait), .data = trait_has_data(program, trait)});
    }
    for (const auto& trait : plan.exclusion) {
        if (auto cpp = EnttCodegenUtils::trait_cpp_name(trait); !std::ranges::contains(source.exclude, cpp)) {
            source.exclude.push_back(std::move(cpp));
        }
    }
}

static bool plain_bit(unsigned plain, std::size_t index) {
    return (plain & (1U << index)) != 0U;
}

// Only another projector can store a fused trait.
static bool stored_elsewhere(const FusionPlan& plan, const DecoratedProgram& program) {
    return std::ranges::any_of(program.execution_graph.handlers, [&](const HandlerNode& handler) {
        return handler.identity != plan.projector && handler.contract.projects.contains(plan.trait);
    });
}

static std::vector<RowSource> row_sources(const HandlerDomainCodegen& domain,
                                          const std::vector<FusedRead>& fused,
                                          const DecoratedProgram& program) {
    std::vector<SourceTrait> reader;
    for (const auto& binding : domain.filter_bindings_list) {
        add_source_trait(reader,
                         SourceTrait{.cpp = binding.cpp_type_name, .data = trait_has_data(program, binding.lookup_name)});
    }
    std::vector<RowSource> sources;
    for (unsigned plain = 0; plain < (1U << fused.size()); ++plain) {
        RowSource source{.include = {}, .exclude = domain.exclude_cpp_types, .plain = plain};
        for (const auto& trait : reader) {
            const auto read = std::ranges::find(fused, trait.cpp, &FusedRead::cpp);
            if (read == fused.end() || !plain_bit(plain, static_cast<std::size_t>(read - fused.begin()))) {
                add_source_trait(source.include, trait);
            }
        }
        bool storable = true;
        for (std::size_t index = 0; index < fused.size(); ++index) {
            if (plain_bit(plain, index)) {
                add_plain_domain(source, *fused[index].plan, program);
            } else {
                storable = storable && stored_elsewhere(*fused[index].plan, program);
            }
        }
        const bool empty = std::ranges::any_of(source.include, [&](const SourceTrait& trait) {
            return std::ranges::contains(source.exclude, trait.cpp);
        });
        if (storable && !empty && !source.include.empty()) {
            sources.push_back(std::move(source));
        }
    }
    return sources;
}

// Each source in turn, for a pass whose order no one can observe: `call` runs per row with
// every reader component bound, the fused ones computed from the row.
static void emit_fused_source_loops(std::ostringstream& out,
                                    const std::vector<RowSource>& sources,
                                    const std::vector<FusedRead>& fused,
                                    const DecoratedProgram& program,
                                    const std::string& call,
                                    const std::string& indent) {
    for (const auto& source : sources) {
        out << indent << "{\n";
        out << indent << "    auto view = " << source.view() << ";\n";
        out << indent << "    view.each([&](entt::entity entity";
        for (const auto& trait : source.include) {
            if (trait.data) {
                out << ", [[maybe_unused]] " << trait.cpp << "& " << component_local(trait.cpp);
            }
        }
        out << ") {\n";
        for (std::size_t index = 0; index < fused.size(); ++index) {
            if (plain_bit(source.plain, index) && trait_has_data(program, fused[index].plan->trait)) {
                out << indent << "        auto " << fused[index].local << " = "
                    << fused_value_call(*fused[index].plan, program, component_local) << ";\n";
            }
        }
        out << indent << "        " << call;
        out << indent << "    });\n";
        out << indent << "}\n";
    }
}

// The `order by:` key extractors of a fused reader. The keys never read a fused trait, so they
// bind only the reader's other traits.
static std::vector<std::string> emit_stored_key_extractors(std::ostringstream& out,
                                                           const RuleNode& rule,
                                                           const std::vector<FusedRead>& fused,
                                                           const DecoratedProgram& program,
                                                           int depth) {
    FilterClause keyed = rule.filter;
    std::erase_if(keyed.entries, [&](const FilterEntry& entry) {
        return std::ranges::any_of(fused, [&](const FusedRead& read) { return entry.resolved_trait_id == read.plan->trait; });
    });
    keyed.trait_names.clear();
    const auto key_domain = build_handler_domain(keyed, rule.exclude, program);
    return emit_sort_key_extractors(out, rule, key_domain.filter_bindings_list, key_domain.filter_traits, program,
                                    key_domain.filter_cpp_overrides, depth, &keyed);
}

// Collects every source's rows into `cactus_fused_rows`, with the plain bits of its source,
// in the rule's `order by:` order, else oldest first.
static void emit_fused_rows(std::ostringstream& out,
                            const RuleNode& rule,
                            const std::vector<RowSource>& sources,
                            const std::vector<FusedRead>& fused,
                            const DecoratedProgram& program,
                            const std::string& indent) {
    out << indent << "std::vector<std::pair<entt::entity, unsigned>> cactus_fused_rows;\n";
    for (const auto& source : sources) {
        out << indent << "for (const auto entity : " << source.view() << ") {\n";
        out << indent << "    cactus_fused_rows.emplace_back(entity, " << source.plain << "U);\n";
        out << indent << "}\n";
    }
    if (rule.order_by.empty()) {
        out << indent << "cactus::runtime::entt_backend::sort_in_creation_order(registry, cactus_fused_rows);\n";
        return;
    }
    const int depth      = static_cast<int>(indent.size() / 4);
    const auto key_names = emit_stored_key_extractors(out, rule, fused, program, depth);
    std::vector<std::string> row_keys;
    row_keys.reserve(key_names.size());
    for (const auto& name : key_names) {
        row_keys.push_back(name + "(cactus_row.first)");
    }
    emit_keyed_sort(out, rule, "cactus_fused_rows", row_keys, depth, true, ".first");
}

// Binds a row of `cactus_fused_rows` as `entity` with its reader components, the fused ones as values.
static void emit_fused_row_bindings(std::ostringstream& out,
                                    const HandlerDomainCodegen& domain,
                                    const std::vector<FusedRead>& fused,
                                    const DecoratedProgram& program,
                                    const std::string& indent) {
    out << indent << "[[maybe_unused]] const auto entity = cactus_row.first;\n";
    emit_component_bindings_from_entity(
        out, stored_bindings(domain.filter_bindings_list, fused), "entity", static_cast<int>(indent.size() / 4), program);
    for (std::size_t index = 0; index < fused.size(); ++index) {
        const auto& read = fused[index];
        if (!trait_has_data(program, read.plan->trait)) {
            continue;
        }
        out << indent << "[[maybe_unused]] auto " << read.local << " = (cactus_row.second & " << (1U << index)
            << "U) != 0U ? " << fused_value_of(*read.plan, program, "entity") << " : registry.get<" << read.cpp
            << ">(entity);\n";
    }
}

// The recipient's test and component bindings; a fused read binds the stored value, else the plain one.
static void emit_recipient_match(std::ostringstream& out,
                                 const HandlerDomainCodegen& domain,
                                 const std::vector<FusedRead>& fused,
                                 const DecoratedProgram& program) {
    std::vector<std::string> checks;
    std::vector<std::string> stored;
    std::ranges::copy_if(domain.filter_cpp_types, std::back_inserter(stored), [&](const std::string& cpp) {
        return !std::ranges::contains(fused, cpp, &FusedRead::cpp);
    });
    if (!stored.empty()) {
        checks.push_back("registry.all_of<" + join_strings(stored, ", ") + ">(entity)");
    }
    if (!domain.exclude_cpp_types.empty()) {
        checks.push_back("!registry.any_of<" + join_strings(domain.exclude_cpp_types, ", ") + ">(entity)");
    }
    for (const auto& read : fused) {
        checks.push_back("(" + EnttSystemEmitter::fused_entry(*read.plan, program, "entity").present + ")");
    }
    out << "        if (" << (checks.empty() ? "true" : join_strings(checks, " && ")) << ") {\n";
    emit_component_bindings_from_entity(out, stored_bindings(domain.filter_bindings_list, fused), "entity", 3, program);
    for (const auto& read : fused) {
        if (trait_has_data(program, read.plan->trait)) {
            out << "            auto " << read.local << " = " << EnttSystemEmitter::fused_entry(*read.plan, program, "entity").value
                << ";\n";
        }
    }
}

// A broadcast pass of a fused reader: one loop per source, or one ordered loop over their union.
static void emit_fused_pass(std::ostringstream& out,
                            const RuleNode& sys,
                            const HandlerDomainCodegen& domain,
                            const std::vector<FusedRead>& fused,
                            const DecoratedProgram& program,
                            const std::string& call,
                            bool in_creation_order) {
    const auto sources = row_sources(domain, fused, program);
    if (!in_creation_order && sys.order_by.empty()) {
        emit_fused_source_loops(out, sources, fused, program, call, "        ");
        return;
    }
    emit_fused_rows(out, sys, sources, fused, program, "        ");
    out << "        for (const auto& cactus_row : cactus_fused_rows) {\n";
    emit_fused_row_bindings(out, domain, fused, program, "            ");
    out << "            " << call;
    out << "        }\n";
}

// ── Storage walks ──────────────────────────────────────────────────────────

// A creation-ordered pass over one storage held in creation order: the walked trait's
// rows, each tested for the reader's other traits and its fused reads' sources.
struct StorageWalk {
    std::string walked;
    bool walked_data = false;
    std::vector<std::string> required;
    std::vector<std::string> excluded;
    std::vector<FilterBinding> bindings;  // the reader's stored bindings
    std::vector<FusedRead> fused;
    std::vector<std::string> pools;  // every storage a row is tested against or read from, but the walked one

    [[nodiscard]] std::string start() const {
        return "cactus::runtime::entt_backend::creation_ordered_storage<" + walked + ">(registry)";
    }

    // Puts the storage back in creation order before anything binds a component.
    [[nodiscard]] std::string start_statement() const {
        return "    (void)" + start() + ";\n";
    }
};

static std::string pool_name(const std::string& cpp) {
    return "cactus_pool_" + component_local(cpp);
}

static void add_pool(StorageWalk& walk, const std::string& cpp) {
    if (cpp != walk.walked && !std::ranges::contains(walk.pools, cpp)) {
        walk.pools.push_back(cpp);
    }
}

// A component of the walked `entity`, from its pool.
static std::string walked_component(const StorageWalk& walk, const std::string& cpp) {
    return cpp == walk.walked ? component_local(cpp) : pool_name(cpp) + ".get(entity)";
}

static std::optional<StorageWalk> storage_walk(const PassPlan& pass,
                                               const HandlerDomainCodegen& domain,
                                               const std::vector<FusedRead>& fused,
                                               const DecoratedProgram& program) {
    if (pass.rows != PassRows::StorageWalk || !pass.walked.has_value()) {
        return std::nullopt;
    }
    const auto& walked = pass.walked;
    StorageWalk walk{.walked      = EnttCodegenUtils::trait_cpp_name(*walked),
                     .walked_data = trait_has_data(program, *walked),
                     .required    = {},
                     .excluded    = domain.exclude_cpp_types,
                     .bindings    = stored_bindings(domain.filter_bindings_list, fused),
                     .fused       = fused,
                     .pools       = {}};
    for (const auto& cpp : domain.filter_cpp_types) {
        if (cpp != walk.walked && !std::ranges::contains(fused, cpp, &FusedRead::cpp)) {
            walk.required.push_back(cpp);
        }
    }
    for (const auto& cpp : walk.required) {
        add_pool(walk, cpp);
    }
    for (const auto& cpp : walk.excluded) {
        add_pool(walk, cpp);
    }
    for (const auto& read : fused) {
        if (stored_elsewhere(*read.plan, program)) {
            add_pool(walk, read.cpp);
        }
        for (const auto& trait : read.plan->selection) {
            add_pool(walk, EnttCodegenUtils::trait_cpp_name(trait));
        }
        for (const auto& trait : read.plan->exclusion) {
            add_pool(walk, EnttCodegenUtils::trait_cpp_name(trait));
        }
        for (const auto& param : fused_value_params(*read.plan, program)) {
            add_pool(walk, param.cpp);
        }
    }
    return walk;
}

// A walked row's membership of a pool, and whether the pool has any row this pass.
static std::string has_name(const std::string& cpp) {
    return "cactus_has_" + component_local(cpp);
}

static std::string any_name(const std::string& cpp) {
    return "cactus_any_" + component_local(cpp);
}

// Whether every walked row has `cpp`: the walked trait or one the walk requires.
static bool walk_requires(const StorageWalk& walk, const std::string& cpp) {
    return cpp == walk.walked || std::ranges::contains(walk.required, cpp);
}

// The pools a fused read's plain domain tests beyond the reader's own traits; each is tested once per row.
static std::vector<std::string> plain_tested_pools(const StorageWalk& walk) {
    std::vector<std::string> pools;
    const auto add = [&](const SymbolId& trait) {
        const auto cpp = EnttCodegenUtils::trait_cpp_name(trait);
        if (!walk_requires(walk, cpp) && !std::ranges::contains(pools, cpp)) {
            pools.push_back(cpp);
        }
    };
    for (const auto& read : walk.fused) {
        std::ranges::for_each(read.plan->selection, add);
        std::ranges::for_each(read.plan->exclusion, add);
    }
    return pools;
}

// Whether the walked `entity` is outside a fused read's plain domain, or empty when it never is;
// the walk already tested its reader traits.
static std::string walked_plain_rejection(const StorageWalk& walk, const FusionPlan& plan) {
    std::vector<std::string> tests;
    for (const auto& trait : plan.selection) {
        const auto cpp = EnttCodegenUtils::trait_cpp_name(trait);
        if (!walk_requires(walk, cpp)) {
            tests.push_back("!" + has_name(cpp));
        }
    }
    for (const auto& trait : plan.exclusion) {
        const auto cpp = EnttCodegenUtils::trait_cpp_name(trait);
        tests.push_back(walk_requires(walk, cpp) ? std::string{"true"} : has_name(cpp));
    }
    return join_strings(tests, " || ");
}

// A walked row's fused value: the plain one where `plain_test` holds, else the one another rule stored.
static std::string walked_fused_binding(const StorageWalk& walk,
                                        const FusedRead& read,
                                        const DecoratedProgram& program,
                                        const std::string& plain_test) {
    auto value =
        fused_value_call(*read.plan, program, [&](const std::string& cpp) { return walked_component(walk, cpp); });
    if (stored_elsewhere(*read.plan, program)) {
        value = plain_test + " ? " + value + " : " + pool_name(read.cpp) + ".get(entity)";
    }
    return "[[maybe_unused]] auto " + read.local + " = " + value + ";\n";
}

// A walked row's source for one fused read: skips the row outside both sources and binds the
// stored or the plain value. Returns the name of the row's "plain" flag.
static std::string emit_walked_fused_read(std::ostringstream& out,
                                          const StorageWalk& walk,
                                          const FusedRead& read,
                                          const DecoratedProgram& program,
                                          const std::string& row) {
    const auto plain  = "cactus_plain_" + read.local;
    const bool stored = stored_elsewhere(*read.plan, program);
    out << row << "const bool " << plain << " = ";
    if (stored) {
        out << "!cactus_stored_" << read.local << " || !" << pool_name(read.cpp) << ".contains(entity);\n";
    } else {
        out << "true;\n";
    }
    if (const auto rejection = walked_plain_rejection(walk, *read.plan); !rejection.empty()) {
        out << row << "if (" << plain << " && (" << rejection << ")) {\n"
            << row << "    continue;\n"
            << row << "}\n";
    }
    if (trait_has_data(program, read.plan->trait)) {
        out << row << walked_fused_binding(walk, read, program, plain);
    }
    return plain;
}

// The walked storage and the pools a walk tests, with whether each has any row this pass.
static void emit_walk_pools(std::ostringstream& out,
                            const StorageWalk& walk,
                            const DecoratedProgram& program,
                            const std::string& indent) {
    out << indent << "auto& cactus_walk = " << walk.start() << ";\n";
    for (const auto& cpp : walk.pools) {
        out << indent << "[[maybe_unused]] auto& " << pool_name(cpp) << " = registry.storage<" << cpp << ">();\n";
    }
    for (const auto& read : walk.fused) {
        if (stored_elsewhere(*read.plan, program)) {
            out << indent << "const bool cactus_stored_" << read.local << " = !" << pool_name(read.cpp) << ".empty();\n";
        }
    }
    const auto tested = plain_tested_pools(walk);
    auto flagged      = tested;
    std::ranges::copy_if(walk.excluded, std::back_inserter(flagged), [&](const std::string& cpp) {
        return !std::ranges::contains(tested, cpp);
    });
    // An empty pool, such as a projected change no entity has this frame, needs no lookup per row.
    for (const auto& cpp : flagged) {
        out << indent << "const bool " << any_name(cpp) << " = !" << pool_name(cpp) << ".empty();\n";
    }
}

// The loop header of a walk over the pools `emit_walk_pools` bound, through each row's tests and
// bindings. With `plain_bits`, the row's fused sources are kept as `cactus_plain`. The caller
// closes the loop.
static void emit_walk_rows(std::ostringstream& out,
                           const StorageWalk& walk,
                           const DecoratedProgram& program,
                           const std::string& indent,
                           bool plain_bits) {
    const auto tested = plain_tested_pools(walk);
    out << indent << "for ([[maybe_unused]] auto&& [entity" << (walk.walked_data ? ", " + component_local(walk.walked) : "")
        << "] : cactus_walk.reach()) {\n";
    const auto row = indent + "    ";
    for (const auto& cpp : walk.required) {
        out << row << "if (!" << pool_name(cpp) << ".contains(entity)) {\n" << row << "    continue;\n" << row << "}\n";
    }
    for (const auto& cpp : walk.excluded) {
        out << row << "if (" << any_name(cpp) << " && " << pool_name(cpp) << ".contains(entity)) {\n"
            << row << "    continue;\n"
            << row << "}\n";
    }
    for (const auto& cpp : tested) {
        out << row << "const bool " << has_name(cpp) << " = " << any_name(cpp) << " && " << pool_name(cpp)
            << ".contains(entity);\n";
    }
    for (const auto& cpp : filter_bindings_with_data_cpp_types(walk.bindings, program)) {
        if (cpp != walk.walked) {
            out << row << "[[maybe_unused]] auto& " << component_local(cpp) << " = " << pool_name(cpp)
                << ".get(entity);\n";
        }
    }
    std::vector<std::string> bits;
    for (std::size_t index = 0; index < walk.fused.size(); ++index) {
        const auto plain = emit_walked_fused_read(out, walk, walk.fused[index], program, row);
        bits.push_back("(" + plain + " ? " + std::to_string(1U << index) + "U : 0U)");
    }
    if (plain_bits) {
        out << row << "[[maybe_unused]] const unsigned cactus_plain = " << (bits.empty() ? "0U" : join_strings(bits, " | "))
            << ";\n";
    }
}

static void emit_storage_walk(std::ostringstream& out,
                              const StorageWalk& walk,
                              const DecoratedProgram& program,
                              const std::string& indent) {
    emit_walk_pools(out, walk, program, indent);
    emit_walk_rows(out, walk, program, indent, false);
}

// Binds a walked row again by its entity and its fused sources' bits, `cactus_plain`.
static void emit_walked_row_bindings(std::ostringstream& out,
                                     const StorageWalk& walk,
                                     const DecoratedProgram& program,
                                     const std::string& indent) {
    for (const auto& cpp : filter_bindings_with_data_cpp_types(walk.bindings, program)) {
        out << indent << "[[maybe_unused]] auto& " << component_local(cpp) << " = "
            << (cpp == walk.walked ? "cactus_walk" : pool_name(cpp)) << ".get(entity);\n";
    }
    for (std::size_t index = 0; index < walk.fused.size(); ++index) {
        const auto& read = walk.fused[index];
        if (trait_has_data(program, read.plan->trait)) {
            out << indent
                << walked_fused_binding(
                       walk, read, program, "(cactus_plain & " + std::to_string(1U << index) + "U) != 0U");
        }
    }
}

// Where a walk's storage is put back in creation order: once on the main thread before a
// parallel level, else at the top of the handler, before anything binds its components.
// False when the handler has no such place; the pass then sorts its rows instead.
static bool request_walk_start(const StorageWalk& walk) {
    const auto* body = active_scope<HandlerBodyCodegen>();
    if (body == nullptr) {
        return false;
    }
    auto* sink = body->prepare != nullptr ? body->prepare : body->walk_start;
    if (sink == nullptr) {
        return false;
    }
    if (const auto line = walk.start_statement(); !sink->view().contains(line)) {
        *sink << line;
    }
    return true;
}

// A Maintained pass's rows, oldest first, held across runs as `cactus_held_rows`.
static void emit_held_rows(std::ostringstream& out,
                           const RuleNode& rule,
                           const HeldConjunct& held,
                           const HandlerDomainCodegen& domain,
                           const DecoratedProgram& program,
                           const std::string& indent) {
    out << indent << "static cactus::runtime::entt_backend::HeldRows<"
        << EnttCodegenUtils::relation_cpp_name(held.test->relation) << ", cactus::runtime::entt_backend::FixedEnd::"
        << (held.fixed_from ? "From" : "To") << ", entt::exclude_t<" << join_strings(domain.exclude_cpp_types, ", ")
        << ">";
    for (const auto& cpp : domain.filter_cpp_types) {
        out << ", " << cpp;
    }
    out << "> cactus_held;\n";
    out << indent << "const auto& cactus_held_rows = cactus_held.rows(registry, "
        << rewrite_expr(*held.fixed, domain.filter_traits, program, {}, domain.filter_cpp_overrides) << ", \""
        << rule.name << "\");\n";
}

// The `where:` conjuncts a drawn Maintained pass still tests: every held row passes the held one.
static std::vector<const ExprNode*> residual_where(const RuleNode& rule, const HeldConjunct& held) {
    std::vector<const ExprNode*> predicates;
    const auto* split = rule.where_clause->predicates[held.predicate].get();
    for (const auto* predicate : where_at(rule, nullptr, ClauseStage::Row)) {
        if (predicate != split) {
            predicates.push_back(predicate);
            continue;
        }
        for (const auto& path : chain_paths(*predicate, {}, "and")) {
            if (path != held.path) {
                predicates.push_back(resolve_expr_path(*predicate, path));
            }
        }
    }
    return predicates;
}

// A broadcast pass in creation order over a walked storage: `call` runs per row. False, emitting
// nothing, when no storage can be walked.
static bool emit_walked_pass(std::ostringstream& out,
                             const HandlerDomainCodegen& domain,
                             const std::vector<FusedRead>& fused,
                             const DecoratedProgram& program,
                             const std::string& call) {
    const auto walk = storage_walk(active_pass(), domain, fused, program);
    if (!walk.has_value() || !request_walk_start(*walk)) {
        return false;
    }
    emit_storage_walk(out, *walk, program, "        ");
    out << "            " << call;
    out << "        }\n";
    out << "    }\n";
    return true;
}

// `delta_fits(...)` for the unit being emitted: whether `changed` of `domain` entities run by changes.
static std::string delta_fits_cpp(const std::string& changed, const std::string& domain) {
    const auto* body   = active_scope<HandlerBodyCodegen>();
    const auto reader  = body->keep_plan != nullptr ? body->keep_plan->index : body->handler_plan->index;
    return "cactus::runtime::entt_backend::delta_fits(cactus::runtime::entt_backend::generated_change_feeds(registry), " +
           std::to_string(reader) + ", " + changed + ", " + domain + ")";
}

// The handler body being emitted, when it is a delta phase handler's.
static HandlerBodyCodegen* delta_handler_body() {
    auto* body = active_scope<HandlerBodyCodegen>();
    const bool delta =
        body != nullptr && body->handler_plan != nullptr && body->handler_plan->evaluation.level == HandlerLevel::Delta;
    return delta ? body : nullptr;
}

// A delta handler's run over its changed entities still selected, oldest first; few enough, or it runs whole.
static void emit_unary_delta_pass(std::ostringstream& out,
                                  const HandlerDomainCodegen& domain,
                                  const std::vector<FusedRead>& fused,
                                  const DecoratedProgram& program,
                                  const std::string& call) {
    if (delta_handler_body() == nullptr) {
        return;
    }
    // A fused trait has no storage, so only stored traits bound the domain.
    std::vector<std::string> stored;
    std::ranges::copy_if(domain.filter_cpp_types, std::back_inserter(stored), [&](const std::string& cpp) {
        return !std::ranges::contains(fused, cpp, &FusedRead::cpp);
    });
    // A fold member runs for the fold's entities, all or none; the fold already chose.
    if (!stored.empty() && delta_handler_body()->fold == nullptr) {
        out << "        if (cactus_dirty.has_value() && !"
            << delta_fits_cpp("cactus_dirty->size()", "cactus::runtime::entt_backend::view_size_hint(registry.view<" +
                                                          join_strings(stored, ", ") + ">())")
            << ") {\n";
        out << "            cactus_dirty.reset();\n";
        out << "        }\n";
    }
    out << "        if (cactus_dirty.has_value()) {\n";
    out << "            for (const auto cactus_changed : cactus::runtime::entt_backend::live_oldest_first(registry, std::move(*cactus_dirty))) {\n";
    out << "        entt::entity entity = cactus_changed;\n";
    emit_recipient_match(out, domain, fused, program);
    out << "            " << call;
    out << "        }\n";
    out << "            }\n";
    out << "            return;\n";
    out << "        }\n";
}

static void emit_filtered_handler_body(std::ostringstream& out,
                                       const RuleNode& sys,
                                       const EventHandlerNode& handler,
                                       const HandlerDomainCodegen& domain,
                                       const DecoratedProgram& program,
                                       const HandlerContract* contract) {
    const auto& pass                 = active_pass();
    const auto& filter_bindings_list = domain.filter_bindings_list;
    const auto& filter_traits        = domain.filter_traits;
    const auto& filter_cpp_types     = domain.filter_cpp_types;
    const auto& exclude_cpp_types    = domain.exclude_cpp_types;
    const auto& filter_cpp_overrides = domain.filter_cpp_overrides;
    auto lexical_locals              = handler_lexical_locals(handler);
    LocalNumericKinds local_kinds;
    const auto filtered_body = rewrite_stmt_block(
        handler.body, 3, filter_traits, program, {}, false, filter_cpp_overrides, nullptr, lexical_locals, local_kinds);
    const auto data_cpp_types    = filter_bindings_with_data_cpp_types(filter_bindings_list, program);
    const auto handler_body_name = gen_temp_name("handler_body", handler.location);
    // The rewritten body is shared by the recipient-targeted branch and the
    // broadcast view.each
    // branch below via one local lambda, rather than being spliced into the
    // generated output twice. Each distinct data-carrying filter trait
    // becomes an explicit parameter because the two call sites bind their
    // entity/*_comp locals in separate (sibling) scopes — a zero-parameter
    // `[&]` capture defined once cannot see locals declared later at either
    // call site.
    const bool limited   = sys.limit.has_value();
    const auto row_hooks = row_trace_hooks(program, limited);
    out << rule_trace::hook(program, "rule_trace_rows_counted()", "    ");
    out << "    auto " << handler_body_name << " = [&](entt::entity entity";
    for (const auto& cpp_name : data_cpp_types) {
        out << ", [[maybe_unused]] " << cpp_name << "& " << component_local(cpp_name);
    }
    out << ") {\n";
    out << "        (void)entity;\n";
    out << row_hooks.body_entry;
    emit_filter_alias_bindings(out, domain.filter, program, 2);
    out << domain.prelude;
    const auto row_predicates  = where_at(sys, contract, ClauseStage::Row);
    const auto rewrite_unary   = [&](const ExprNode& predicate) {
        return rewrite_expr(predicate, filter_traits, program, {}, filter_cpp_overrides);
    };
    if (!limited) {
        emit_where_guard(out, row_predicates, rewrite_unary);
        out << row_hooks.after_where;
    }
    out << handler_row_count(handler, "        ");
    out << filtered_body;
    out << "    };\n";
    // A limited rule checks its row predicates in a second lambda of exactly
    // the handler body's shape — same entity/component parameters, same
    // filter-alias bindings — before a candidate can be counted toward the
    // limit or delivered (dsl-rule-limit).
    const bool has_retained_where = limited && !row_predicates.empty();
    std::string where_filter_name;
    if (has_retained_where) {
        where_filter_name = gen_temp_name("where_filter", row_predicates.front()->location);
        out << "    auto " << where_filter_name << " = [&](entt::entity entity";
        for (const auto& cpp_name : data_cpp_types) {
            out << ", [[maybe_unused]] " << cpp_name << "& " << component_local(cpp_name);
        }
        out << ") {\n";
        out << "        (void)entity;\n";
        emit_filter_alias_bindings(out, domain.filter, program, 2);
        emit_where_predicate_conjunction(out, row_predicates, rewrite_unary);
        out << "    };\n";
    }
    const auto call_args = [&data_cpp_types](std::ostringstream& os) {
        for (const auto& cpp_name : data_cpp_types) {
            os << ", " << component_local(cpp_name);
        }
    };
    // Computed once, ahead of the recipient/broadcast split, so a targeted
    // delivery can be gated by the same count a broadcast pass truncates by
    // instead of ignoring it: a live recipient still counts as one candidate
    // of the domain `limit:` bounds (dsl-rule-limit), and `limit: 0` must
    // suppress it exactly as it would suppress the last slot of a broadcast
    // pass.
    std::string limit_name;
    if (limited) {
        limit_name = gen_temp_name("limit", sys.limit->location);
        out << "    const int " << limit_name << " = "
            << rewrite_expr(*sys.limit->count, filter_traits, program, {}, filter_cpp_overrides) << ";\n";
    }
    // Recipient-targeted delivery: run at most once, for the
    // recipient, and only if it satisfies this handler's selection
    // (targeted-event-delivery, "Unary target ... only if it
    // satisfies that consumer's selection").
    const auto fused = fused_reads(pass);
    out << "    if (cactus_recipient.has_value()) {\n";
    out << "        entt::entity entity = *cactus_recipient;\n";
    emit_recipient_match(out, domain, fused, program);
    out << row_hooks.walk;
    emit_recipient_handler_call(out, handler_body_name, has_retained_where, limited, where_filter_name, limit_name, call_args);
    out << "        }\n";
    if (domain.recipient_only) {
        out << "    }\n";
        return;
    }
    out << "    } else {\n";
    std::ostringstream call;
    call << handler_body_name << "(entity";
    call_args(call);
    call << ");\n";
    emit_unary_delta_pass(out, domain, fused, program, call.str());
    if (emit_walked_pass(out, domain, fused, program, call.str())) {
        return;
    }
    if (pass.rows == PassRows::Fused) {
        emit_fused_pass(out, sys, domain, fused, program, call.str(), pass.order == PassOrder::Creation);
        out << "    }\n";
        return;
    }
    const auto sorted = emit_sort_call(out, sys, filter_bindings_list, filter_traits, program, filter_cpp_overrides, 2);
    std::string rows  = "view";
    if (pass.rows == PassRows::CreationView) {
        rows = "cactus::runtime::entt_backend::creation_ordered(registry, view)";
    } else if (pass.rows == PassRows::SortedSnapshot) {
        rows = sorted.snapshot;
    } else if (pass.rows == PassRows::Maintained) {
        // The body is shared with the recipient and changed-entity paths, so it still tests the held conjunct.
        emit_held_rows(out, sys, *pass.held, domain, program, "        ");
        rows = "cactus_held_rows";
    }
    if (rows != sorted.snapshot && pass.rows != PassRows::Maintained) {
        emit_view_declaration(out, filter_cpp_types, exclude_cpp_types, 2, sorted.anchor);
    }
    if (!limited && rows == "view") {
        emit_view_each_header(out, filter_bindings_list, 2, program);
        out << "        " << handler_body_name << "(entity";
        call_args(out);
        out << ");\n";
        out << "        });\n";
        out << "    }\n";
        return;
    }
    // A range-for rather than view.each so a limited pass can stop the moment
    // the limit is reached, and only where:-surviving candidates count toward it.
    std::string taken_name;
    if (limited) {
        taken_name = gen_temp_name("taken", sys.limit->location);
        out << "        int " << taken_name << " = 0;\n";
    }
    out << "        for (auto entity : " << rows << ") {\n";
    if (limited) {
        out << "            if (" << taken_name << " >= " << limit_name << ") { break; }\n";
    }
    out << row_hooks.walk;
    emit_component_bindings_from_entity(out, filter_bindings_list, "entity", 3, program);
    if (has_retained_where) {
        out << "            if (!" << where_filter_name << "(entity";
        call_args(out);
        out << ")) { continue; }\n";
    }
    if (limited) {
        out << "            ++" << taken_name << ";\n";
    }
    out << "            " << handler_body_name << "(entity";
    call_args(out);
    out << ");\n";
    out << "        }\n";
    out << "    }\n";
}

std::string EnttSystemEmitter::emit_draw_walk_start(const RuleNode& rule, const DecoratedProgram& program) {
    const auto pass = plan_drawn_rows(rule, program);
    const auto walk = storage_walk(pass, build_handler_domain(rule.filter, rule.exclude, program), fused_reads(pass), program);
    return walk.has_value() ? walk->start_statement() : std::string{};
}

// A walked row with its `order by:` keys, the buffer that holds the pass's rows, and their key order.
static void emit_keyed_row_record(std::ostringstream& out,
                                  const RuleNode& rule,
                                  const StorageWalk& walk,
                                  const DecoratedProgram& program) {
    const auto extractors = emit_stored_key_extractors(out, rule, walk.fused, program, 1);
    for (std::size_t index = 0; index < extractors.size(); ++index) {
        out << "    using cactus_key_" << index << " = std::decay_t<decltype(" << extractors[index]
            << "(entt::entity{}))>;\n";
    }
    out << "    struct cactus_keyed_row {\n";
    out << "        entt::entity entity{entt::null};\n";
    out << "        unsigned plain{0U};\n";
    for (std::size_t index = 0; index < extractors.size(); ++index) {
        out << "        cactus_key_" << index << " key_" << index << "{};\n";
    }
    out << "    };\n";
    out << "    static std::vector<cactus_keyed_row> cactus_keyed;\n";
    out << "    cactus_keyed.clear();\n";
    out << "    const auto cactus_key_compare = [](const cactus_keyed_row& cactus_lhs, const cactus_keyed_row& cactus_rhs) {\n";
    for (std::size_t index = 0; index < rule.order_by.size(); ++index) {
        out << "        if (const int cactus_cmp = cactus::num::key_order(cactus_lhs.key_" << index << ", cactus_rhs.key_"
            << index << ", " << (rule.order_by[index].descending ? "true" : "false") << ");\n";
        out << "            cactus_cmp != 0) {\n";
        out << "            return cactus_cmp;\n";
        out << "        }\n";
    }
    out << "        return 0;\n";
    out << "    };\n";
}

// The row a walk is at, with its `order by:` keys and its fused sources' bits, `plain`.
static std::string keyed_row_value(const RuleNode& rule,
                                   const EnttSystemEmitter::RowValue& rewrite,
                                   const std::string& plain) {
    std::string value = "cactus_keyed_row{.entity = entity, .plain = " + plain;
    for (std::size_t index = 0; index < rule.order_by.size(); ++index) {
        value += ", .key_" + std::to_string(index) + " = " + rewrite(*rule.order_by[index].expression);
    }
    return value + "}";
}

// After a walk whose keys came out of order: walks again to gather each drawn row with its keys,
// sorts them, and writes the rows again in key order.
static void emit_key_order_repair(std::ostringstream& out,
                                  const RuleNode& rule,
                                  const StorageWalk& walk,
                                  const HandlerDomainCodegen& domain,
                                  const DecoratedProgram& program,
                                  const EnttSystemEmitter::DrawnRows& drawn,
                                  const EnttSystemEmitter::RowValue& rewrite) {
    out << "    if (cactus_disordered) {\n";
    out << "        cactus::runtime::entt_backend::count_key_sort();\n";
    out << "        cactus_keyed.clear();\n";
    emit_walk_rows(out, walk, program, "        ", true);
    emit_filter_alias_bindings(out, domain.filter, program, 3);
    out << drawn.select_row;
    emit_where_guard(out, where_at(rule, nullptr, ClauseStage::Row), rewrite, "continue");
    out << "            cactus_keyed.push_back(" << keyed_row_value(rule, rewrite, "cactus_plain") << ");\n";
    out << "        }\n";
    if (rule.order_by.size() == 1) {
        out << "        cactus::runtime::entt_backend::stable_sort_rows_by_key(\n";
        out << "            cactus_keyed, cactus_key_compare, [](const cactus_keyed_row& cactus_row) { return cactus_row.key_0; }, "
            << (rule.order_by.front().descending ? "true" : "false") << ");\n";
    } else {
        out << "        cactus::runtime::entt_backend::stable_sort_rows(cactus_keyed, cactus_key_compare);\n";
    }
    out << drawn.rewind;
    out << "        for (const auto& cactus_row : cactus_keyed) {\n";
    out << "        [[maybe_unused]] const auto entity = cactus_row.entity;\n";
    out << "        [[maybe_unused]] const unsigned cactus_plain = cactus_row.plain;\n";
    emit_walked_row_bindings(out, walk, program, "        ");
    emit_filter_alias_bindings(out, domain.filter, program, 2);
    out << drawn.body(rewrite);
    out << "        }\n";
    out << "    }\n";
}

// The draw loop over a walked storage. With `order by:`, the loop only notes whether each row's keys
// follow the row before; rows that came out of key order are gathered, sorted and written again,
// with `rewind` first dropping what `body` wrote.
static std::string emit_walked_domain_rows(const RuleNode& rule,
                                           const StorageWalk& walk,
                                           const HandlerDomainCodegen& domain,
                                           const DecoratedProgram& program,
                                           const EnttSystemEmitter::DrawnRows& drawn,
                                           const EnttSystemEmitter::RowValue& rewrite) {
    std::ostringstream out;
    const bool keyed = !rule.order_by.empty();
    if (keyed) {
        emit_keyed_row_record(out, rule, walk, program);
        out << "    cactus_keyed_row cactus_previous{};\n";
        out << "    bool cactus_seen       = false;\n";
        out << "    bool cactus_disordered = false;\n";
    }
    emit_storage_walk(out, walk, program, "    ");
    emit_filter_alias_bindings(out, domain.filter, program, 2);
    out << drawn.count_row << drawn.select_row;
    emit_where_guard(out, where_at(rule, nullptr, ClauseStage::Row), rewrite, "continue");
    if (keyed) {
        // The compare reads only the keys, so the row's sources are not gathered here.
        out << "        const auto cactus_current = " << keyed_row_value(rule, rewrite, "0U") << ";\n";
        out << "        cactus_disordered = cactus_disordered ||\n";
        out << "                            (cactus_seen && cactus_key_compare(cactus_previous, cactus_current) > 0);\n";
        out << "        cactus_previous = cactus_current;\n";
        out << "        cactus_seen     = true;\n";
    }
    out << drawn.body(rewrite);
    out << "    }\n";
    if (keyed) {
        emit_key_order_repair(out, rule, walk, domain, program, drawn, rewrite);
    }
    return out.str();
}

std::string EnttSystemEmitter::emit_domain_rows(const RuleNode& rule,
                                                const DecoratedProgram& program,
                                                const EnttSystemEmitter::DrawnRows& drawn) {
    std::ostringstream out;
    const auto domain      = build_handler_domain(rule.filter, rule.exclude, program);
    const auto pass        = plan_drawn_rows(rule, program);
    const auto fused       = fused_reads(pass);
    const RowValue rewrite = [&](const ExprNode& expr) {
        return rewrite_expr(expr, domain.filter_traits, program, {}, domain.filter_cpp_overrides);
    };
    if (const auto walk = storage_walk(pass, domain, fused, program); walk.has_value()) {
        return emit_walked_domain_rows(rule, *walk, domain, program, drawn, rewrite);
    }
    if (fused.empty()) {
        const auto sorted = emit_sort_call(
            out, rule, domain.filter_bindings_list, domain.filter_traits, program, domain.filter_cpp_overrides, 1, false);
        std::string rows = sorted.snapshot;
        if (pass.held.has_value()) {
            emit_held_rows(out, rule, *pass.held, domain, program, "    ");
            rows = "cactus_held_rows";
        } else if (sorted.anchor.empty()) {
            emit_view_declaration(out, domain.filter_cpp_types, domain.exclude_cpp_types, 1);
            rows = "cactus::runtime::entt_backend::creation_ordered(registry, view)";
        }
        out << "    for ([[maybe_unused]] auto entity : " << rows << ") {\n";
        emit_component_bindings_from_entity(out, domain.filter_bindings_list, "entity", 2, program);
    } else {
        emit_fused_rows(out, rule, row_sources(domain, fused, program), fused, program, "    ");
        out << "    for (const auto& cactus_row : cactus_fused_rows) {\n";
        emit_fused_row_bindings(out, domain, fused, program, "        ");
    }
    emit_filter_alias_bindings(out, domain.filter, program, 2);
    out << drawn.count_row << drawn.select_row;
    const auto where = pass.held.has_value() ? residual_where(rule, *pass.held) : where_at(rule, nullptr, ClauseStage::Row);
    emit_where_guard(out, where, rewrite, "continue");
    out << drawn.body(rewrite);
    out << "    }\n";
    return out.str();
}

namespace {

bool uses_view_selection(const DecoratedProgram& program) {
    return EnttCodegenUtils::may_be_present(program, make_symbol_id(SymbolKind::Trait, "std.camera.viewport", "OnlyIn")) ||
           EnttCodegenUtils::may_be_present(program, make_symbol_id(SymbolKind::Trait, "std.camera.viewport", "Exclusive"));
}

}  // namespace

EnttSystemEmitter::ViewSelection EnttSystemEmitter::emit_view_selection(const DecoratedProgram& program,
                                                                        const std::string& exit,
                                                                        const std::string& indent) {
    if (!uses_view_selection(program)) {
        return {};
    }
    return {.declaration = "    const cactus::runtime::entt_backend::ActiveViewSelection<" +
                           EnttCodegenUtils::trait_cpp_name("std.camera.viewport.OnlyIn", program) + ", " +
                           EnttCodegenUtils::trait_cpp_name("std.camera.viewport.Exclusive", program) +
                           "> selection(registry);\n",
            .skip = indent + "if (selection.skips(entity)) {\n" + indent + "    " + exit + ";\n" + indent + "}\n"};
}

namespace {

// The template's own transforms, each placed at the argument of its dimension.
std::vector<ArchetypeTraitEntry> placed_transforms(const TemplateNode& declaration) {
    std::vector<ArchetypeTraitEntry> placed;
    for (const auto& entry : declaration.traits) {
        if (!entry.resolved_trait_id.has_value()) {
            continue;
        }
        const auto& trait = *entry.resolved_trait_id;
        const bool flat   = trait.module.name == "std.transform.flat";
        if ((!flat && trait.module.name != "std.transform.volume") ||
            (trait.local_name != "LocalTransform" && trait.local_name != "WorldTransform")) {
            continue;
        }
        auto position  = std::make_unique<ExprNode>();
        position->expr = IdentExpr{.name = flat ? "position_2d" : "position_3d", .location = entry.location};
        ArchetypeTraitEntry override_entry{
            .trait_name = entry.trait_name, .resolved_trait_id = trait, .location = entry.location};
        override_entry.assignments.push_back(
            FieldAssignment{.name = "position", .value = std::move(position), .location = entry.location});
        placed.push_back(std::move(override_entry));
    }
    return placed;
}

}  // namespace

std::string EnttSystemEmitter::emit_named_templates(const DecoratedProgram& program) {
    std::string names;
    std::string cases;
    for (const auto& decl : program.ast->declarations) {
        const auto* declaration = std::get_if<TemplateNode>(&decl);
        if (declaration == nullptr || !declaration->is_pub || !declaration->resolved_template_id.has_value() ||
            declaration->resolved_template_id->module.name.starts_with("std.")) {
            continue;
        }
        if (!declaration->parameters.empty()) {
            throw std::runtime_error("cpp-entt backend: pub template '" + declaration->name +
                                     "' takes template parameters, but std.editor's palette can only spawn "
                                     "parameterless templates; drop `pub`, or wrap it in a parameterless pub "
                                     "template that applies it");
        }
        const auto name = EnttCodegenUtils::string_literal_cpp(declaration->name);
        const SpawnExpr spawn{.template_name        = declaration->name,
                              .resolved_template_id = declaration->resolved_template_id,
                              .overrides            = placed_transforms(*declaration),
                              .location             = declaration->location};
        names += (names.empty() ? "" : ", ") + name;
        cases += "    if (template_name == " + name + ") {\n";
        cases += "        return " + emit_spawn_expression(spawn, {}, program, {}) + ";\n";
        cases += "    }\n";
    }
    std::ostringstream out;
    out << "// ── Templates by Name ───────────────────────────────────────────────\n\n";
    out << "namespace cactus::runtime::entt_backend {\n\n";
    out << "std::vector<std::string> template_names() {\n";
    out << "    return {" << names << "};\n";
    out << "}\n\n";
    out << "entt::entity spawn_template([[maybe_unused]] entt::registry& registry,\n";
    out << "                            [[maybe_unused]] const std::string& template_name,\n";
    out << "                            [[maybe_unused]] const Vector2 position_2d,\n";
    out << "                            [[maybe_unused]] const Vector3 position_3d) {\n";
    out << cases;
    out << "    return entt::entity{entt::null};\n";
    out << "}\n\n";
    out << "}  // namespace cactus::runtime::entt_backend\n\n";
    return out.str();
}

std::string EnttSystemEmitter::emit_world_value(const ExprNode& expr, const DecoratedProgram& program) {
    return rewrite_expr(expr, {}, program);
}

// A lifecycle trigger is delivered only to the entity whose trait set changed:
// `on added T` adds T to the selection (bound under its alias), `on removed T`
// adds it to the exclusion and binds the pre-removal snapshot.
static void emit_lifecycle_handler_body(std::ostringstream& out,
                                        const RuleNode& sys,
                                        const EventHandlerNode& handler,
                                        const std::string& trigger_binding,
                                        const DecoratedProgram& program,
                                        const HandlerContract* contract) {
    const auto& trigger = *handler.resolved_trigger;
    FilterClause filter  = sys.filter;
    FilterClause exclude = sys.exclude;
    const FilterEntry entry{.qualified_name    = handler.event_name,
                            .resolved_trait_id = trigger.symbol,
                            .alias             = trigger.kind == HandlerTriggerKind::TraitAdded ? handler.alias
                                                                                                : std::nullopt,
                            .location          = handler.trigger_location};
    auto& clause = trigger.kind == HandlerTriggerKind::TraitAdded ? filter : exclude;
    clause.entries.push_back(entry);
    clause.resolved_trait_ids.push_back(trigger.symbol);

    const auto* marker = EnttCodegenUtils::find_trait(program, make_canonical_id(trigger.symbol));
    const auto lost    = marker != nullptr && handler.trigger_form == HandlerTriggerForm::Lost
                             ? marker->lost_link
                             : std::nullopt;
    if (lost.has_value()) {
        // `as old` names the holder's trait, unchanged since the loss, or the marker would be gone.
        filter.entries.back().alias = std::nullopt;
        filter.entries.push_back(FilterEntry{.qualified_name    = make_canonical_id(lost->holder),
                                             .resolved_trait_id = lost->holder,
                                             .alias             = handler.alias,
                                             .location          = handler.trigger_location});
        filter.resolved_trait_ids.push_back(lost->holder);
    }
    auto domain           = build_handler_domain(filter, exclude, program);
    domain.recipient_only = true;
    if (trigger.kind == HandlerTriggerKind::TraitRemoved && handler.alias.has_value()) {
        domain.prelude = "        [[maybe_unused]] const auto& " + *handler.alias + " = " + trigger_binding + ".old;\n";
    }
    if (const auto index = EnttCodegenUtils::link_index_ref(program, trigger.symbol); lost.has_value() && index) {
        domain.prelude += "        " + *index + ".await(entity);\n";
    }
    emit_filtered_handler_body(out, sys, handler, domain, program, contract);
}

// Defensive fallback (should not occur for a well-formed contract lookup):
// no filter clause, contract not classified selectionless.
static void emit_fallback_handler_body(std::ostringstream& out,
                                       const RuleNode& sys,
                                       const EventHandlerNode& handler,
                                       const std::vector<FilterBinding>& filter_bindings_list,
                                       const std::vector<std::string>& filter_traits,
                                       const DecoratedProgram& program,
                                       const std::unordered_map<std::string, std::string>& filter_cpp_overrides,
                                       const HandlerContract* contract) {
    emit_sort_call(out, sys, filter_bindings_list, filter_traits, program, filter_cpp_overrides);
    const bool fixed_rows = contract != nullptr && contract->observes_own_projection();
    if (fixed_rows) {
        out << "    std::vector<entt::entity> cactus_rows;\n";
    }
    out << "    for (auto entity : registry.storage<entt::entity>()) {\n";
    out << "        (void)entity;\n";
    emit_storage_filter_skip(out, sys.filter, sys.exclude, program, 2);
    if (fixed_rows) {
        // The filter must not see this pass's own projections, so the rows are taken first.
        out << "        cactus_rows.push_back(entity);\n";
        out << "    }\n";
        out << "    for (auto entity : cactus::runtime::entt_backend::creation_ordered(registry, cactus_rows)) {\n";
        out << "        (void)entity;\n";
    }
    auto lexical_locals = handler_lexical_locals(handler);
    LocalNumericKinds local_kinds;
    // Wrapped in a per-invocation lambda for the same reason as
    // emit_pair_handler_body's tuple bodies: a bare `return` spliced
    // directly into this raw loop would exit the whole generated function
    // on the first matching entity instead of ending just that invocation.
    out << "        [&]() {\n";
    out << rewrite_stmt_block(
        handler.body, 3, filter_traits, program, {}, false, filter_cpp_overrides, nullptr, lexical_locals, local_kinds);
    out << "        }();\n";
    out << "    }\n";
}

// Structural changes are buffered to the commit, so the hoisted references stay valid all pass.
static void emit_named_requirements(std::ostringstream& out,
                                    const HandlerContract* contract,
                                    const DecoratedProgram& program) {
    if (contract == nullptr || contract->named_requirements.empty()) {
        return;
    }
    std::vector<std::pair<SymbolId, std::string>> trait_lists;
    for (const auto& requirement : contract->named_requirements) {
        const auto trait = EnttCodegenUtils::trait_cpp_name(requirement.trait, requirement.trait.local_name, program);
        auto found = std::ranges::find(trait_lists, requirement.entity, &std::pair<SymbolId, std::string>::first);
        if (found == trait_lists.end()) {
            trait_lists.emplace_back(requirement.entity, trait);
        } else {
            found->second += ", " + trait;
        }
    }
    for (const auto& [entity, traits] : trait_lists) {
        out << "    if (!cactus::runtime::entt_backend::named_alive<" << traits << ">(registry, "
            << EnttCodegenUtils::named_slot_name(entity) << ")) {\n";
        out << "        return;\n";
        out << "    }\n";
    }
    for (const auto& requirement : contract->named_requirements) {
        const NamedTraitRef ref{.entity = requirement.entity, .trait = requirement.trait};
        out << "    [[maybe_unused]] auto& " << EnttCodegenUtils::named_trait_ref_name(ref) << " = registry.get<"
            << EnttCodegenUtils::trait_cpp_name(requirement.trait, requirement.trait.local_name, program) << ">("
            << EnttCodegenUtils::named_slot_name(requirement.entity) << ");\n";
    }
}

// The rule's `when:` gate as one C++ expression; none without a gate.
static std::optional<std::string> when_condition(const RuleNode& sys, const DecoratedProgram& program) {
    if (!sys.when_clause.has_value() || sys.when_clause->predicates.empty()) {
        return std::nullopt;
    }
    std::vector<const ExprNode*> predicates;
    for (const auto& predicate : sys.when_clause->predicates) {
        predicates.push_back(predicate.get());
    }
    return unbound_conjunction(predicates, program);
}

// A fold member's gate is a value: collecting notes it, and a closed gate still lets the fold end.
static void emit_when_value(std::ostringstream& out, const RuleNode& sys, const DecoratedProgram& program) {
    out << "    [[maybe_unused]] const bool cactus_gate_open = " << when_condition(sys, program).value_or("true")
        << ";\n";
}

static void emit_when_gate(std::ostringstream& out, const RuleNode& sys, const DecoratedProgram& program) {
    const auto condition = when_condition(sys, program);
    if (!condition.has_value()) {
        return;
    }
    out << "    if (" << rejects(*condition) << ") {\n";
    out << "        return;\n";
    out << "    }\n";
}

std::string EnttSystemEmitter::emit_draw_prelude(const RuleNode& rule, const DecoratedProgram& program) {
    std::ostringstream out;
    emit_named_requirements(out, graph_contract(rule, drawing_rule_trigger(), program), program);
    emit_when_gate(out, rule, program);
    return out.str();
}

// ── Rule reductions ─────────────────────────────────────────────────────────

static std::string reducer_cpp_type(const ReducerDecl& reducer) {
    return EnttCodegenUtils::value_type_to_cpp(reducer.result_type);
}

// `sum` and `product` fold into a runtime accumulator; the others into a plain value.
static bool folds_into_accumulator(ReducerKind kind) {
    return kind == ReducerKind::Sum || kind == ReducerKind::Product;
}

static std::string reducer_acc_type(const ReducerDecl& reducer) {
    auto type = reducer_cpp_type(reducer);
    if (!folds_into_accumulator(reducer.kind)) {
        return type;
    }
    return std::string("cactus::runtime::reduce::") + (reducer.kind == ReducerKind::Sum ? "Sum<" : "Product<") + type +
           ">";
}

// A min/max always folds through `<name>_seen`; a product needs it only to apply a default.
static bool tracks_seen(const ReducerDecl& reducer) {
    return reducer_needs_default(reducer.kind) || reducer.default_value != nullptr;
}

// A phase handler never starts inside itself, so it may keep its buffers between runs.
enum class Buffers : std::uint8_t { Fresh, Kept };

// Declares an empty vector of `type`.
static std::string buffer_cpp(const std::string& type, const std::string& name, Buffers buffers) {
    const auto declaration = "std::vector<" + type + "> " + name + ";\n";
    return buffers == Buffers::Fresh ? declaration
                                     : "static thread_local " + declaration +
                                           "    cactus::runtime::entt_backend::restart_buffer(" + name + ");\n";
}

// One accumulator per group, and the finished aggregate row the handler and
// sort keys read. `<name>_seen` marks a min/max/best/product that has folded a value,
// so a default applies only to empty input. `cactus_witnessed` marks a group
// with rows, for a keep without a condition.
static void emit_reduce_types(std::ostringstream& out, const ReduceClause& reduce, bool witness) {
    out << "    struct cactus_reduce_acc {\n";
    for (const auto& reducer : reduce.reducers) {
        out << "        " << reducer_acc_type(reducer) << " " << reducer.name;
        switch (reducer.kind) {
            case ReducerKind::FirstHit:
                out << " = cactus_collider_sweep_miss();\n";
                break;
            case ReducerKind::Best:
                out << "{entt::null};\n";
                out << "        " << EnttCodegenUtils::value_type_to_cpp(reducer.key_type) << " " << reducer.name
                    << "_key{};\n";
                out << "        bool " << reducer.name << "_seen = false;\n";
                break;
            default:
                out << "{};\n";
                break;
        }
        if (tracks_seen(reducer)) {
            out << "        bool " << reducer.name << "_seen = false;\n";
        }
    }
    if (witness) {
        out << "        bool cactus_witnessed = false;\n";
    }
    out << "    };\n";
    out << "    struct cactus_reduce_row {\n";
    out << "        entt::entity cactus_group{entt::null};\n";
    for (const auto& reducer : reduce.reducers) {
        out << "        " << reducer_cpp_type(reducer) << " " << reducer.name << "{};\n";
    }
    if (witness) {
        out << "        bool cactus_witnessed = false;\n";
    }
    out << "    };\n";
}

// Folds one accepted row into `cactus_acc`.
static void emit_reducer_folds(std::ostringstream& out,
                               const ReduceClause& reduce,
                               const std::function<std::string(const ExprNode&)>& rewrite,
                               const std::string& ind,
                               bool witness) {
    const std::string ns = "cactus::runtime::reduce::";
    if (witness) {
        out << ind << "cactus_acc.cactus_witnessed = true;\n";
    }
    for (const auto& reducer : reduce.reducers) {
        const auto field = "cactus_acc." + reducer.name;
        switch (reducer.kind) {
            case ReducerKind::Count:
                out << ind << field << " = cactus::num::add(" << field << ", 1);\n";
                break;
            case ReducerKind::Sum:
            case ReducerKind::Product:
                out << ind << field << ".add(" << rewrite(*reducer.input) << ");\n";
                if (tracks_seen(reducer)) {
                    out << ind << field << "_seen = true;\n";
                }
                break;
            case ReducerKind::Min:
            case ReducerKind::Max: {
                const char* step = reducer.kind == ReducerKind::Min ? "min" : "max";
                out << ind << "{\n";
                out << ind << "    const " << reducer_cpp_type(reducer) << " cactus_value = " << rewrite(*reducer.input) << ";\n";
                out << ind << "    " << field << " = " << field << "_seen ? " << ns << step << "(" << field
                    << ", cactus_value) : cactus_value;\n";
                out << ind << "    " << field << "_seen = true;\n";
                out << ind << "}\n";
                break;
            }
            case ReducerKind::Any:
                out << ind << "if (!" << field << ") { " << field << " = " << rewrite(*reducer.input) << "; }\n";
                break;
            case ReducerKind::FirstHit:
                // Strict `<`: on equal t the earlier row in fold order wins.
                out << ind << "{\n";
                out << ind << "    const auto cactus_value = " << rewrite(*reducer.input) << ";\n";
                out << ind << "    if (cactus_value.hit && (!" << field << ".hit || cactus_value.t < " << field
                    << ".t)) { " << field << " = cactus_value; }\n";
                out << ind << "}\n";
                break;
            case ReducerKind::Best:
                out << ind << "{\n";
                out << ind << "    const " << EnttCodegenUtils::value_type_to_cpp(reducer.key_type)
                    << " cactus_key = " << rewrite(*reducer.key) << ";\n";
                out << ind << "    if (" << ns << "improves(cactus_key, " << field << "_key, " << field << "_seen)) {\n";
                out << ind << "        " << field << " = " << rewrite(*reducer.input) << ";\n";
                out << ind << "        " << field << "_key = cactus_key;\n";
                out << ind << "        " << field << "_seen = true;\n";
                out << ind << "    }\n";
                out << ind << "}\n";
                break;
        }
    }
}

// Turns `cactus_acc` into a row appended to `cactus_rows`.
static void emit_reduce_row(std::ostringstream& out,
                            const ReduceClause& reduce,
                            const std::string& group,
                            const DecoratedProgram& program,
                            const std::string& ind,
                            bool witness = false) {
    out << ind << "cactus_reduce_row cactus_row;\n";
    out << ind << "cactus_row.cactus_group = " << group << ";\n";
    if (witness) {
        out << ind << "cactus_row.cactus_witnessed = cactus_acc.cactus_witnessed;\n";
    }
    for (const auto& reducer : reduce.reducers) {
        const auto acc   = "cactus_acc." + reducer.name;
        const auto value = folds_into_accumulator(reducer.kind) ? acc + ".value()" : acc;
        out << ind << "cactus_row." << reducer.name << " = ";
        if (reducer.default_value != nullptr) {
            out << acc << "_seen ? " << value << " : " << rewrite_expr(*reducer.default_value, {}, program) << ";\n";
        } else {
            out << value << ";\n";
        }
    }
    out << ind << "cactus_rows.push_back(cactus_row);\n";
}

// Declares `cactus_rows` holding the single row of a global reduction.
static void emit_total_reduce_rows(std::ostringstream& out, const ReduceClause& reduce, const DecoratedProgram& program) {
    out << "    std::vector<cactus_reduce_row> cactus_rows;\n";
    out << "    {\n";
    out << "        const auto& cactus_acc = cactus_total;\n";
    emit_reduce_row(out, reduce, "entt::null", program, "        ");
    out << "    }\n";
}

// The names a reduced handler or sort key reads off `cactus_row`.
static void emit_reduce_row_bindings(std::ostringstream& out,
                                     const ReduceClause& reduce,
                                     const std::string& ind) {
    if (reduce.per_binding.has_value()) {
        out << ind << "[[maybe_unused]] const auto " << *reduce.per_binding << " = cactus_row.cactus_group;\n";
    }
    for (const auto& reducer : reduce.reducers) {
        out << ind << "[[maybe_unused]] const auto " << reducer.name << " = cactus_row." << reducer.name << ";\n";
    }
}

// Defines `cactus_reduced_body`, the handler body for one aggregate row.
static void emit_reduced_body(std::ostringstream& out,
                              const RuleNode& sys,
                              const EventHandlerNode& handler,
                              const PairCodegenScope* group_scope,
                              const DecoratedProgram& program) {
    const auto& reduce  = *sys.reduce;
    auto lexical_locals = handler_lexical_locals(handler);
    LocalNumericKinds local_kinds;
    for (const auto& reducer : reduce.reducers) {
        lexical_locals.insert(reducer.name);
        const auto kind = reducer.result_type.kind;
        if (kind == TypeKind::Int || kind == TypeKind::Float) {
            local_kinds[reducer.name] = kind == TypeKind::Int ? NumericKind::Int : NumericKind::Float;
        }
    }
    if (reduce.per_binding.has_value()) {
        lexical_locals.insert(*reduce.per_binding);
    }
    // A lambda, so a `return` in the body ends only this group's activation.
    const auto body = rewrite_stmt_block(
        handler.body, 2, {}, program, {}, false, {}, group_scope, lexical_locals, local_kinds);
    out << "    auto cactus_reduced_body = [&](const cactus_reduce_row& cactus_row) {\n";
    emit_reduce_row_bindings(out, reduce, "        ");
    out << body;
    out << "    };\n";
}

// order by → limit over the aggregate rows, then one handler call per row.
static void emit_reduced_dispatch(std::ostringstream& out,
                                  const RuleNode& sys,
                                  const EventHandlerNode& handler,
                                  const PairCodegenScope* group_scope,
                                  const DecoratedProgram& program) {
    const auto& reduce = *sys.reduce;
    if (!sys.order_by.empty()) {
        std::vector<std::string> key_names;
        for (const auto& key : sys.order_by) {
            auto name = gen_temp_name("reduce_sort_key", key.location);
            out << "    auto " << name << " = [&](const cactus_reduce_row& cactus_row) {\n";
            emit_reduce_row_bindings(out, reduce, "        ");
            out << "        return " << rewrite_expr(*key.expression, {}, program, {}, {}, group_scope) << ";\n";
            out << "    };\n";
            key_names.push_back(std::move(name));
        }
        std::vector<std::string> row_keys;
        row_keys.reserve(key_names.size());
        for (const auto& key_name : key_names) {
            row_keys.push_back(key_name + "(cactus_row)");
        }
        emit_keyed_sort(out, sys, "cactus_rows", row_keys, 1);
    }
    if (sys.limit.has_value()) {
        out << "    {\n";
        out << "        const int cactus_limit = " << rewrite_expr(*sys.limit->count, {}, program) << ";\n";
        out << "        const auto cactus_keep = static_cast<std::size_t>(std::max(cactus_limit, 0));\n";
        out << "        if (cactus_rows.size() > cactus_keep) {\n";
        out << "            cactus_rows.resize(cactus_keep);\n";
        out << "        }\n";
        out << "    }\n";
    }

    emit_reduced_body(out, sys, handler, group_scope, program);
    out << "    for (const auto& cactus_row : cactus_rows) {\n";
    out << "        cactus_reduced_body(cactus_row);\n";
    out << "    }\n";
}

static bool rule_uses_collider_queries(const RuleNode& sys) {
    bool found = false;
    const auto check = [&](const ExprNode& root) {
        visit_expression(root, [&](const ExprNode& node) {
            const auto* call = std::get_if<CallExpr>(&node.expr);
            found            = found || (call != nullptr && collider_query_kind(*call).has_value());
        });
    };
    if (sys.where_clause.has_value()) {
        for (const auto& predicate : sys.where_clause->predicates) {
            check(*predicate);
        }
    }
    if (sys.reduce.has_value()) {
        for (const auto& reducer : sys.reduce->reducers) {
            if (reducer.input != nullptr) {
                check(*reducer.input);
            }
        }
    }
    return found;
}

// Descriptors for every entity of one binding's snapshot, in snapshot order,
// and the `cactus_shape_of_<binding>` accessor the fold reads them by.
static void emit_collider_shape_cache(std::ostringstream& out, const PairCodegenBinding& binding) {
    const auto& name = binding.binding_name;
    out << "    std::vector<std::optional<cactus::runtime::physics::ColliderShape>> cactus_shapes_" << name << ";\n";
    out << "    cactus_shapes_" << name << ".reserve(" << name << "_snapshot.size());\n";
    out << "    for (const auto " << name << " : " << name << "_snapshot) {\n";
    out << "        cactus_shapes_" << name << ".push_back(" << binding.collider_shape_builder << "(registry, " << name
        << "));\n";
    out << "    }\n";
    out << "    [[maybe_unused]] const auto cactus_shape_of_" << name
        << " = [&](entt::entity cactus_entity) -> const std::optional<cactus::runtime::physics::ColliderShape>& {\n";
    out << "        return cactus_shapes_" << name << "[cactus_positions_" << name << ".find(cactus_entity)];\n";
    out << "    };\n";
}

static void emit_keep_slot_array(std::ostringstream& out, std::string_view name, const std::vector<std::uint32_t>& slots) {
    out << "    static constexpr std::array<std::uint32_t, " << slots.size() << "> " << name << "{";
    for (std::size_t index = 0; index < slots.size(); ++index) {
        out << (index == 0 ? "" : ", ") << slots[index];
    }
    out << "};\n";
}

// Starts a keep or phase handler run as `run_start`. `check_active` names the runtime
// function that says a check run is under way; `output` is a keep's version of what it keeps.
static void emit_full_check_flag(std::ostringstream& out, std::string_view check_active) {
    out << "#ifdef CACTUS_INCREMENTAL_CHECK\n";
    out << "    [[maybe_unused]] const bool cactus_full_check = cactus::runtime::entt_backend::" << check_active
        << "();\n";
    out << "#else\n";
    out << "    [[maybe_unused]] constexpr bool cactus_full_check = false;\n";
    out << "#endif\n";
}

static std::string handler_level_comment(const KeepSlotPlan::Handler& handler) {
    return "handler level: " + (handler.evaluation.level == HandlerLevel::Delta ? std::string("delta")
                                                                                : "full, " + handler.evaluation.reason);
}

static void emit_unit_run_start(std::ostringstream& out,
                                const std::string& level,
                                std::uint32_t index,
                                bool delta,
                                std::string_view check_active,
                                const std::string& output) {
    out << "    // " << level << "\n";
    emit_full_check_flag(out, check_active);
    out << "    auto run_start = cactus::runtime::entt_backend::start_unit_run(\n";
    out << "        cactus::runtime::entt_backend::generated_change_feeds(registry), " << index
        << ", {.delta = " << (delta ? "true" : "false") << ", .full_check = cactus_full_check"
        << (output.empty() ? std::string{} : ", .output = " + output) << "});\n";
}

// A keep run whose inputs did not change since its last run is skipped. In
// check mode it runs anyway and its result is compared with the world.
// Records in `body` the name check mode reports and what the keep's commands run once applied.
static void emit_keep_skip_check(std::ostringstream& out,
                                 const RuleNode& sys,
                                 const std::optional<HandlerIdentity>& identity,
                                 HandlerBodyCodegen& body,
                                 const std::string& self_call) {
    const auto* plan = KeepSlotScope::active();
    const auto* keep =
        plan == nullptr || !identity.has_value() || !sys.keep.has_value() ? nullptr : plan->keep(*identity);
    if (keep == nullptr) {
        return;
    }
    const bool delta = keep->evaluation.level == KeepLevel::Delta;
    const auto output = keep->output_relation.has_value()
                            ? "cactus::runtime::entt_backend::uncompacted_relation_store<" +
                                  EnttCodegenUtils::relation_cpp_name(*keep->output_relation) +
                                  ">(registry).revision()"
                            : "cactus::runtime::entt_backend::generated_change_feeds(registry).version(" +
                                  std::to_string(*keep->output_slot) + ")";
    const auto index        = std::to_string(keep->index);
    body.keep_plan          = keep;
    body.keep_self_call     = self_call;
    body.keep_check_rule    = make_canonical_id(*sys.resolved_rule_id);
    body.keep_output_record = "cactus::runtime::entt_backend::generated_change_feeds(registry).record_output(" + index +
                              ", " + output + ");";
    out << "    [[maybe_unused]] const cactus::runtime::entt_backend::KeepWorkScope cactus_keep_work(\""
        << body.keep_check_rule << "\");\n";
    emit_unit_run_start(out,
                        "keep level: " + (delta ? std::string("delta") : "full, " + keep->evaluation.reason),
                        keep->index,
                        delta,
                        "keep_full_check_active",
                        output);
    out << "    [[maybe_unused]] const bool cactus_keep_whole = run_start.whole;\n";
    out << "    const bool cactus_keep_unchanged = run_start.unchanged;\n";
    out << "#ifdef CACTUS_INCREMENTAL_CHECK\n";
    out << "    if (cactus_keep_unchanged && !cactus::runtime::entt_backend::incremental_check_enabled()) {\n";
    out << "#else\n";
    out << "    if (cactus_keep_unchanged) {\n";
    out << "#endif\n";
    out << "        return;\n";
    out << "    }\n";
    out << "    [[maybe_unused]] std::optional<std::vector<entt::entity>> cactus_units;\n";
    if (delta) {
        out << "    [[maybe_unused]] auto& cactus_dirty = run_start.dirty;\n";
    }
}

// Check mode runs a skipped or narrowed handler whole, with its writes compared, when `condition` holds.
static void emit_handler_check(std::ostringstream& out,
                               const RuleNode& sys,
                               const std::string& self_call,
                               const std::string& condition,
                               const std::string& indent) {
    out << "#ifdef CACTUS_INCREMENTAL_CHECK\n";
    out << indent << "if (" << condition << "cactus::runtime::entt_backend::incremental_check_enabled()) {\n";
    out << indent << "    const cactus::runtime::entt_backend::HandlerCheckRun cactus_check(\""
        << make_canonical_id(*sys.resolved_rule_id) << "\");\n";
    out << indent << "    " << self_call << ";\n";
    out << indent << "}\n";
    out << "#endif\n";
}

// A delta or full phase handler whose inputs and written fields did not change since its last run is
// skipped; a delta one hands its pass the changed entities in `cactus_dirty`. Records the plan in `body`.
static void emit_handler_skip_check(std::ostringstream& out,
                                    const RuleNode& sys,
                                    const std::optional<HandlerIdentity>& identity,
                                    HandlerBodyCodegen& body,
                                    const std::string& self_call) {
    const auto* plan    = KeepSlotScope::active();
    const auto* handler = plan == nullptr || !identity.has_value() ? nullptr : plan->handler(*identity);
    if (handler == nullptr) {
        return;
    }
    const bool delta  = handler->evaluation.level == HandlerLevel::Delta;
    body.handler_plan = handler;
    emit_unit_run_start(out,
                        handler_level_comment(*handler),
                        handler->index,
                        delta,
                        "handler_check_active",
                        {});
    out << "    if (run_start.unchanged) {\n";
    emit_handler_check(out, sys, self_call, "", "        ");
    out << "        return;\n";
    out << "    }\n";
    out << "    [[maybe_unused]] auto& cactus_dirty = run_start.dirty;\n";
}

static std::string fold_function(std::size_t fold, std::string_view part) {
    return "::cactus_gen::detail::fold_" + std::to_string(fold) + "_" + std::string(part);
}

// A fold member collects its changed targets for the fold, or runs for the fold's entities.
static void emit_fold_member_start(std::ostringstream& out,
                                   const KeepSlotPlan::Handler& unit,
                                   const KeepSlotPlan::Fold& fold,
                                   HandlerBodyCodegen& body,
                                   const std::string& written) {
    const bool delta  = unit.evaluation.level == HandlerLevel::Delta;
    body.handler_plan = &unit;
    body.fold         = &fold;
    body.fold_target  = delta ? std::string{} : written;
    out << "    // " << handler_level_comment(unit) << ", in a field fold\n";
    emit_full_check_flag(out, "handler_check_active");
    out << "    std::optional<std::vector<entt::entity>> cactus_dirty;\n";
    out << "    if (cactus_fold.mode() == cactus::runtime::entt_backend::FoldRun::Mode::Collect) {\n";
    out << "        cactus_fold.note_gate(" << unit.fold_position << ", cactus_gate_open);\n";
    out << "        auto run_start = cactus::runtime::entt_backend::start_unit_run(\n";
    out << "            cactus::runtime::entt_backend::generated_change_feeds(registry), " << unit.index
        << ", {.delta = " << (delta ? "true" : "false") << "});\n";
    out << "        if (run_start.unchanged) {\n";
    out << "            return;\n";
    out << "        }\n";
    out << "        if (!run_start.dirty.has_value()) {\n";
    out << "            cactus_fold.run_whole();\n";
    out << "            return;\n";
    out << "        }\n";
    if (!unit.evaluation.written_binding.has_value()) {
        out << "        cactus_fold.add(*run_start.dirty);\n";
        out << "        return;\n";
    } else {
        out << "        cactus_dirty = std::move(run_start.dirty);\n";
    }
    // Outside collection the mode is Step unless the fold called the member for its check.
    out << "    } else {\n";
    out << "        if (!cactus_gate_open || (cactus_fold_step && cactus_fold.idle())) {\n";
    out << "            return;\n";
    out << "        }\n";
    out << "        if (cactus_fold_step) {\n";
    out << "            cactus_dirty = cactus_fold.dirty();\n";
    out << "        }\n";
    out << "    }\n";
}

static const KeepSlotPlan::Handler* fold_member(const std::optional<HandlerIdentity>& identity) {
    const auto* plan = KeepSlotScope::active();
    if (plan == nullptr || !identity.has_value()) {
        return nullptr;
    }
    const auto* unit = plan->handler(*identity);
    return unit != nullptr && unit->fold.has_value() ? unit : nullptr;
}

// A fold member's step run enters the fold before its body; the body runs in a lambda.
static void emit_fold_open(std::ostringstream& out, const KeepSlotPlan::Handler* member, const std::string& trigger) {
    if (member == nullptr) {
        return;
    }
    out << "    auto& cactus_fold = " << fold_function(*member->fold, "run") << "(registry);\n";
    out << "    const bool cactus_fold_step = cactus_fold.mode() == "
           "cactus::runtime::entt_backend::FoldRun::Mode::Step;\n";
    out << "    if (cactus_fold_step) {\n";
    out << "        " << fold_function(*member->fold, "enter") << "(registry, " << trigger << ");\n";
    out << "    }\n";
    out << "    [&] {\n";
}

static void emit_fold_close(std::ostringstream& out, const KeepSlotPlan::Handler* member, const std::string& trigger) {
    if (member == nullptr) {
        return;
    }
    out << "    }();\n";
    out << "    if (cactus_fold_step) {\n";
    out << "        " << fold_function(*member->fold, "leave") << "(registry, " << trigger << ", "
        << member->fold_position << ");\n";
    out << "    }\n";
}

static void emit_unit_body(std::ostringstream& out,
                           const RuleNode& sys,
                           const HandlerBodyCodegen& codegen,
                           const std::string& body,
                           const std::string& self_call) {
    if (codegen.handler_plan == nullptr) {
        out << body;
        return;
    }
    // The pass runs in a lambda, so an early return still reaches the check below.
    out << "    [&] {\n" << body << "    }();\n";
    if (codegen.fold == nullptr) {
        emit_handler_check(out, sys, self_call, "cactus_dirty.has_value() && ", "    ");
    }
}

static void emit_unit_start(std::ostringstream& out,
                            const RuleNode& sys,
                            const std::optional<HandlerIdentity>& identity,
                            const KeepSlotPlan::Handler* member,
                            HandlerBodyCodegen& body,
                            const std::string& self_call,
                            const std::vector<PairBindingCodegen>& pair_bindings) {
    if (member == nullptr) {
        emit_handler_skip_check(out, sys, identity, body, self_call);
        return;
    }
    const auto& written = member->evaluation.written_binding;
    emit_fold_member_start(out,
                           *member,
                           KeepSlotScope::active()->folds()[*member->fold],
                           body,
                           written.has_value() ? pair_bindings[*written].scope.binding_name : "entity");
}

// Writes that no assignment, `set` or state transition marks per entity (projections,
// whole values) change their keep inputs when the handler returns.
static void emit_uncovered_write_touches(std::ostringstream& out,
                                         const HandlerContract* contract,
                                         const EventHandlerNode& handler) {
    const auto* plan = KeepSlotScope::active();
    if (plan == nullptr || contract == nullptr) {
        return;
    }
    auto slots = plan->contract_write_slots(*contract);
    std::vector<std::uint32_t> covered;
    for (const auto& trait : contract->storage_writes) {
        std::ranges::copy(plan->write_slots(trait, std::nullopt), std::back_inserter(covered));
    }
    std::vector<const VarAssign*> assignments;
    collect_statements(handler.body, assignments);
    for (const auto* assign : assignments) {
        std::ranges::copy(assignment_keep_slots(*plan, *assign), std::back_inserter(covered));
    }
    std::vector<const SetTraitStmt*> sets;
    collect_statements(handler.body, sets);
    for (const auto* set : sets) {
        std::ranges::copy(set_keep_slots(*plan, *set), std::back_inserter(covered));
    }
    std::erase_if(slots, [&](std::uint32_t slot) { return std::ranges::contains(covered, slot); });
    if (slots.empty()) {
        return;
    }
    emit_keep_slot_array(out, "cactus_keep_writes", slots);
    out << "    const cactus::runtime::entt_backend::KeepTouchOnExit cactus_keep_touch(\n";
    out << "        cactus::runtime::entt_backend::generated_change_feeds(registry), cactus_keep_writes);\n";
}

// What a keep's command runs once it applied, so that its own change does not wake it.
static std::string keep_output_record() {
    const auto* body = active_scope<HandlerBodyCodegen>();
    return body == nullptr ? std::string{} : body->keep_output_record;
}

// The name check mode reports for the keep being emitted, or empty when its run is never skipped.
static std::string keep_check_rule() {
    const auto* body = active_scope<HandlerBodyCodegen>();
    return body == nullptr ? std::string{} : body->keep_check_rule;
}

// The handler body being emitted, when it is a delta keep's.
static HandlerBodyCodegen* delta_keep_body() {
    auto* body = active_scope<HandlerBodyCodegen>();
    const bool delta =
        body != nullptr && body->keep_plan != nullptr && body->keep_plan->evaluation.level == KeepLevel::Delta;
    return delta ? body : nullptr;
}

// `apply_keep_block<T, tracked>`, as the queued command calls it.
static std::string keep_block_command(const KeepClause& keep, const DecoratedProgram& program) {
    const auto cpp = EnttCodegenUtils::trait_cpp_name(keep.resolved_target, keep.target_name, program);
    const bool tracked =
        EnttPersistenceEmitter::structural_site_tracks_construction(program, keep.resolved_target, keep.target_name);
    return "cactus::runtime::entt_backend::apply_keep_block<" + cpp + ", " + (tracked ? "true" : "false") + ">";
}

// With no assigned fields the value is all defaults, so a present trait needs no patch.
static bool keep_patches(const KeepClause& keep) {
    return !keep.fields.empty();
}

// The pass's kept targets, with their field values when the keep assigns any.
static void emit_keep_buffer(std::ostringstream& out, const KeepClause& keep, const DecoratedProgram& program) {
    if (keep_patches(keep)) {
        out << "    std::vector<std::pair<entt::entity, "
            << EnttCodegenUtils::trait_cpp_name(keep.resolved_target, keep.target_name, program)
            << ">> cactus_kept_targets;\n";
    } else {
        out << "    std::vector<entt::entity> cactus_kept_targets;\n";
    }
}

// Buffers `T` on `recipient` with this run's field values.
static void emit_keep_add(std::ostringstream& out,
                          const KeepClause& keep,
                          const std::string& recipient,
                          const std::function<std::string(const ExprNode&)>& rewrite,
                          const DecoratedProgram& program,
                          const std::string& ind) {
    if (!keep_patches(keep)) {
        out << ind << "cactus_kept_targets.push_back(" << recipient << ");\n";
        return;
    }
    out << ind << EnttCodegenUtils::trait_cpp_name(keep.resolved_target, keep.target_name, program)
        << " cactus_value{};\n";
    for (const auto& field : keep.fields) {
        out << ind << "cactus_value." << field.name << " = " << rewrite(*field.value) << ";\n";
    }
    if (const auto* trait = find_ranged_trait(program, keep.resolved_target, keep.target_name)) {
        out << emit_clamp_projections(*trait, "cactus_value", ind, program);
    }
    out << ind << "cactus_kept_targets.emplace_back(" << recipient << ", cactus_value);\n";
}

// Queues the run's adds in `added` and its removals in `cactus_leaving` as one command
// that applies them merged in creation order at the activation's commit.
static void emit_keep_block_command(std::ostringstream& out,
                                    const KeepClause& keep,
                                    const std::string& added,
                                    const DecoratedProgram& program) {
    out << "    if (!" << added << ".empty() || !cactus_leaving.empty()) {\n";
    out << "        cactus::runtime::entt_backend::generated_queue_structural_command(\n";
    out << "            cactus::runtime::entt_backend::StructuralCommand::Kind::Add,\n";
    out << "            [cactus_kept_block = std::move(" << added
        << "), cactus_leaving_block = std::move(cactus_leaving)](entt::registry& registry) {\n";
    out << "                " << keep_block_command(keep, program)
        << "(registry, cactus_kept_block, cactus_leaving_block"
        << emit_keep_range_check(program, keep.resolved_target, keep.target_name) << ");\n";
    const auto* plan = KeepSlotScope::active();
    if (plan != nullptr && keep_patches(keep) && keep.resolved_target.has_value()) {
        if (const auto slot = plan->trait_slot(*keep.resolved_target)) {
            out << KeepSlotPlan::touches({*slot}, "                ");
        }
    }
    if (const auto record = keep_output_record(); !record.empty()) {
        out << "                " << record << "\n";
    }
    out << "            });\n";
    out << "    }\n";
}

// Check mode, for a skipped run: the world already holds what it keeps.
static void emit_kept_check(std::ostringstream& out,
                            const KeepClause& keep,
                            const DecoratedProgram& program,
                            const std::string& added) {
    const auto rule = keep_check_rule();
    const auto* body = active_scope<HandlerBodyCodegen>();
    if (rule.empty() || body == nullptr) {
        return;
    }
    const auto cpp    = EnttCodegenUtils::trait_cpp_name(keep.resolved_target, keep.target_name, program);
    const auto check  = emit_keep_range_check(program, keep.resolved_target, keep.target_name);
    const auto result = "cactus::runtime::entt_backend::KeptTraitResult<std::ranges::range_value_t<decltype(" + added +
                        ")>>";
    out << "#ifdef CACTUS_INCREMENTAL_CHECK\n";
    out << "    {\n";
    out << "        const auto cactus_same = [](const " << cpp << "& " << (keep.fields.empty() ? "" : "cactus_left")
        << ", const " << cpp << "& " << (keep.fields.empty() ? "" : "cactus_right") << ") {\n";
    out << "            return ";
    for (std::size_t index = 0; index < keep.fields.size(); ++index) {
        const auto field = cpp_escaped(keep.fields[index].name);
        out << (index == 0 ? "" : " &&\n                   ")
            << "cactus::runtime::entt_backend::same_kept_value(cactus_left." << field << ", cactus_right." << field
            << ")";
    }
    out << (keep.fields.empty() ? "true;\n" : ";\n");
    out << "        };\n";
    out << "        if (cactus_full_check) {\n";
    out << "            cactus::runtime::entt_backend::keep_check_expected() = " << result << "{.kept = " << added
        << ", .leaving = cactus_leaving};\n";
    out << "            return;\n";
    out << "        }\n";
    out << "        if (cactus_keep_unchanged) {\n";
    out << "            cactus::runtime::entt_backend::check_kept_unchanged<" << cpp << ">(registry, " << added
        << ", cactus_leaving, \"" << rule << "\", cactus_same" << check << ");\n";
    out << "            return;\n";
    out << "        }\n";
    out << "        if (cactus_units.has_value() && cactus::runtime::entt_backend::incremental_check_enabled()) {\n";
    out << "            {\n";
    out << "                const cactus::runtime::entt_backend::KeepFullCheck cactus_full;\n";
    out << "                " << body->keep_self_call << ";\n";
    out << "            }\n";
    out << "            const auto cactus_full_run = std::any_cast<" << result
        << ">(cactus::runtime::entt_backend::keep_check_expected());\n";
    out << "            cactus::runtime::entt_backend::check_kept_delta<" << cpp << ">(registry, cactus_full_run, " << result
        << "{.kept = " << added << ", .leaving = cactus_leaving}, *cactus_units, \"" << rule << "\", cactus_same"
        << check << ");\n";
    out << "        }\n";
    out << "    }\n";
    out << "#endif\n";
}

// Queues every add buffered in `added` and the removal of `T` from every
// carrier `cactus_is_kept` rejects as one command, in creation order.
static void emit_keep_removals(std::ostringstream& out,
                               const KeepClause& keep,
                               const DecoratedProgram& program,
                               const std::string& added = "cactus_kept_targets") {
    const auto cpp = EnttCodegenUtils::trait_cpp_name(keep.resolved_target, keep.target_name, program);
    if (keep_check_rule().empty()) {
        out << "    auto cactus_leaving = cactus::runtime::entt_backend::leaving_carriers<" << cpp
            << ">(registry, cactus_is_kept);\n";
    } else {
        out << "    auto cactus_leaving =\n";
        out << "        cactus_units.has_value()\n";
        out << "            ? cactus::runtime::entt_backend::leaving_carriers_among<" << cpp
            << ">(registry, cactus_is_kept, *cactus_units)\n";
        out << "            : cactus::runtime::entt_backend::leaving_carriers<" << cpp << ">(registry, cactus_is_kept);\n";
    }
    emit_kept_check(out, keep, program, added);
    emit_keep_block_command(out, keep, added, program);
}

// `keep T on b [if c]`: every group with rows, or whose condition holds, gets
// `T`, and every other carrier of `T` loses it, at the activation's commit.
static void emit_keep_commands(std::ostringstream& out,
                               const KeepClause& keep,
                               const ReduceClause& reduce,
                               const PairCodegenScope& group_scope,
                               const DecoratedProgram& program) {
    const auto& group  = group_scope.bindings.front().binding_name;
    const auto rewrite = [&](const ExprNode& expr) {
        return rewrite_expr(expr, {}, program, {}, {}, &group_scope);
    };
    out << "    std::vector<char> cactus_kept(" << group << "_snapshot.size(), 0);\n";
    emit_keep_buffer(out, keep, program);
    out << "    for (const auto& cactus_row : cactus_rows) {\n";
    emit_reduce_row_bindings(out, reduce, "        ");
    const auto present = keep.condition != nullptr ? rewrite(*keep.condition) : "cactus_row.cactus_witnessed";
    const auto* literal = keep.condition != nullptr ? std::get_if<LiteralExpr>(&keep.condition->expr) : nullptr;
    if (literal == nullptr || literal->kind != LiteralExpr::Kind::Bool || literal->value != "true") {
        out << "        if (" << rejects(present) << ") { continue; }\n";
    }
    out << "        cactus_kept[cactus_positions_" << group << ".find(cactus_row.cactus_group)] = 1;\n";
    emit_keep_add(out, keep, group, rewrite, program, "        ");
    out << "    }\n";
    out << "    auto cactus_is_kept = [&](entt::entity cactus_carrier) {\n";
    out << "        const auto cactus_slot = cactus_positions_" << group << ".find(cactus_carrier);\n";
    out << "        return cactus_slot != cactus::runtime::entt_backend::SnapshotPositions::kAbsent && "
           "cactus_kept[cactus_slot] != 0;\n";
    out << "    };\n";
    emit_keep_removals(out, keep, program);
}

// The pass buffers each kept row; one command at the activation's commit
// keeps them and drops every other row.
static void emit_relation_keep_buffer(std::ostringstream& out, const KeepClause& keep) {
    out << "    cactus::runtime::entt_backend::KeptRows<" << EnttCodegenUtils::relation_cpp_name(*keep.resolved_target)
        << "> cactus_kept_rows;\n";
}

static void emit_relation_keep_run(std::ostringstream& out) {
    const auto* body = active_scope<HandlerBodyCodegen>();
    auto record = keep_output_record();
    if (!record.empty()) {
        record += " ";
    }
    if (const auto rule = keep_check_rule(); !rule.empty() && body != nullptr) {
        const auto* const from_end = body->keep_units_from_end ? "true" : "false";
        out << "#ifdef CACTUS_INCREMENTAL_CHECK\n";
        out << "    if (cactus_full_check) {\n";
        out << "        cactus::runtime::entt_backend::keep_check_expected() = cactus_kept_rows;\n";
        out << "        return;\n";
        out << "    }\n";
        out << "    if (cactus_keep_unchanged) {\n";
        out << "        cactus::runtime::entt_backend::check_relation_keep_unchanged(registry, cactus_kept_rows, \""
            << rule << "\");\n";
        out << "        return;\n";
        out << "    }\n";
        const auto* const delta = body->keep_row_witnessed ? "cactus_row_changes" : "cactus_units";
        out << "    if (" << delta << ".has_value() && cactus::runtime::entt_backend::incremental_check_enabled()) {\n";
        out << "        {\n";
        out << "            const cactus::runtime::entt_backend::KeepFullCheck cactus_full;\n";
        out << "            " << body->keep_self_call << ";\n";
        out << "        }\n";
        out << "        const auto cactus_full_run = std::any_cast<std::remove_cvref_t<decltype(cactus_kept_rows)>>(\n";
        out << "            cactus::runtime::entt_backend::keep_check_expected());\n";
        if (body->keep_row_witnessed) {
            out << "        cactus::runtime::entt_backend::check_relation_changes(registry, cactus_full_run, "
                   "*cactus_row_changes, \""
                << rule << "\");\n";
        } else {
            out << "        cactus::runtime::entt_backend::check_relation_delta(registry, cactus_full_run, "
                   "cactus_kept_rows, *cactus_units, "
                << from_end << ", \"" << rule << "\");\n";
        }
        out << "    }\n";
        out << "#endif\n";
        if (body->keep_row_witnessed) {
            out << "    if (cactus_row_changes.has_value()) {\n";
            out << "        cactus::runtime::entt_backend::generated_queue_structural_command(\n";
            out << "            cactus::runtime::entt_backend::StructuralCommand::Kind::Add,\n";
            out << "            [cactus_changes = std::move(*cactus_row_changes)](entt::registry& registry) {\n";
            out << "                cactus::runtime::entt_backend::apply_relation_keep_changes(registry, cactus_changes);\n";
            out << "                " << record << "\n";
            out << "            });\n";
            out << "        return;\n";
            out << "    }\n";
        }
        out << "    if (cactus_units.has_value()) {\n";
        out << "        cactus::runtime::entt_backend::generated_queue_structural_command(\n";
        out << "            cactus::runtime::entt_backend::StructuralCommand::Kind::Add,\n";
        out << "            [cactus_keep_run = std::move(cactus_kept_rows), cactus_keep_units = std::move(*cactus_units)]"
               "(entt::registry& registry) {\n";
        out << "                cactus::runtime::entt_backend::apply_relation_keep_partial(registry, cactus_keep_run, "
               "cactus_keep_units, "
            << from_end << ");\n";
        out << "                " << record << "\n";
        out << "            });\n";
        out << "        return;\n";
        out << "    }\n";
    }
    out << "    cactus::runtime::entt_backend::generated_queue_structural_command(\n";
    out << "        cactus::runtime::entt_backend::StructuralCommand::Kind::Add,\n";
    out << "        [cactus_keep_run = std::move(cactus_kept_rows)](entt::registry& registry) { "
           "cactus::runtime::entt_backend::apply_relation_keep_run(registry, cactus_keep_run); "
        << record << "});\n";
}

static std::string relation_keep_tuple_body(const KeepClause& keep,
                                            const PairCodegenScope& scope,
                                            const DecoratedProgram& program,
                                            bool witnessed = true) {
    const auto row = EnttCodegenUtils::relation_cpp_name(*keep.resolved_target);
    std::ostringstream body;
    body << "        " << row << " cactus_row_value{};\n";
    for (const auto& field : keep.fields) {
        body << "        cactus_row_value." << cpp_escaped(field.name) << " = "
             << rewrite_expr(*field.value, {}, program, {}, {}, &scope) << ";\n";
    }
    const auto key = [&](std::size_t index) {
        const auto& argument = keep.arguments[index];
        if (!argument.from_endpoint.has_value()) {
            return argument.spelling;
        }
        return argument.spelling + (*argument.from_endpoint ? ".from" : ".to");
    };
    body << "        cactus_kept_rows.push_back({.from = " << key(0) << ", .to = " << key(1)
         << ", .row = cactus_row_value});\n";
    const auto* active = active_scope<HandlerBodyCodegen>();
    if (witnessed && active != nullptr && active->keep_tuple_witnessed) {
        const auto element = [&](const PairCodegenBinding& binding) {
            return "cactus::runtime::entt_backend::KeepWitnesses::key(" + binding.binding_name +
                   (binding.row ? ".from, " + binding.binding_name + ".to)" : ", entt::null)");
        };
        body << "        if (cactus_record_witnesses) {\n";
        body << "            cactus_witnesses.add({.first = " << element(scope.bindings.at(0))
             << ", .second = " << element(scope.bindings.at(1)) << "},\n";
        body << "                cactus::runtime::entt_backend::KeepWitnesses::key(cactus_kept_rows.back().from, "
                "cactus_kept_rows.back().to));\n";
        body << "        }\n";
    }
    return body.str();
}

// `keep R(b, t)`: a row from each group to its `best` winner; a stale winner keeps none.
static void emit_reduced_relation_keep(std::ostringstream& out,
                                       const KeepClause& keep,
                                       const ReduceClause& reduce,
                                       const PairCodegenScope& group_scope,
                                       const DecoratedProgram& program) {
    const auto& per    = *reduce.per_binding;
    const auto& winner = keep.arguments[0].spelling == per ? keep.arguments[1].spelling : keep.arguments[0].spelling;
    emit_relation_keep_buffer(out, keep);
    out << "    cactus_kept_rows.reserve(cactus_rows.size());\n";
    out << "    for (const auto& cactus_row : cactus_rows) {\n";
    out << "        if (cactus_row." << winner << " == entt::null) { continue; }\n";
    emit_reduce_row_bindings(out, reduce, "        ");
    out << relation_keep_tuple_body(keep, group_scope, program);
    out << "    }\n";
    emit_relation_keep_run(out);
}

// The group binding first: with no groups there is nothing to run, unless the
// rule keeps a trait or relation and so must still remove every carrier or row.
static void emit_reduced_pair_snapshots(std::ostringstream& out,
                                        const RuleNode& sys,
                                        const HandlerContract* contract,
                                        const ReduceClause& reduce,
                                        const std::vector<PairBindingCodegen>& pair_binding_codegens,
                                        bool keeps,
                                        const std::optional<std::string>& indexed) {
    const auto is_group = [&](const PairBindingCodegen& binding) {
        return reduce.per_binding == binding.scope.binding_name;
    };
    // Only a filtered binding other than the group narrows its snapshot.
    const auto narrowed = [&](const PairBindingCodegen& binding) {
        const auto index = static_cast<std::size_t>(&binding - pair_binding_codegens.data());
        return !is_group(binding) && !where_at(sys, contract, binding_stage(index)).empty();
    };
    for (const auto& binding : pair_binding_codegens | std::views::filter(is_group)) {
        emit_pair_binding_snapshot(out, binding, 1, false);
        if (!keeps) {
            out << "    if (" << binding.scope.binding_name << "_snapshot.empty()) {\n";
            out << "        return;\n";
            out << "    }\n";
        }
    }
    for (const auto& binding : pair_binding_codegens | std::views::filter(std::not_fn(is_group))) {
        if (binding.scope.binding_name != indexed) {
            emit_pair_binding_snapshot(out, binding, 1, narrowed(binding));
        }
    }
}

// Binding-stage reducer inputs, computed once per member of their binding.
// Returns, per input expression, how the fold reads it for the current row:
// through the group slot for the group binding, by snapshot position otherwise.
static std::unordered_map<const ExprNode*, std::string> emit_member_inputs(std::ostringstream& out,
                                                                          const ReduceClause& reduce,
                                                                          const HandlerContract* contract,
                                                                          const PairCodegenScope& fold_scope,
                                                                          const DecoratedProgram& program,
                                                                          const std::optional<std::string>& indexed) {
    std::unordered_map<const ExprNode*, std::string> member_inputs;
    for (std::size_t index = 0; index < reduce.reducers.size(); ++index) {
        const auto& reducer = reduce.reducers[index];
        const auto stage    = stage_at(staging_of(contract).reducers, index);
        if (reducer.kind == ReducerKind::Count || !is_binding_stage(stage)) {
            continue;
        }
        const auto& name = fold_scope.bindings[stage == ClauseStage::BindingLeft ? 0 : 1].binding_name;
        if (name == indexed) {
            continue;
        }
        auto slot = std::string("[cactus_slot]");
        if (reduce.per_binding != name) {
            slot = "[cactus_positions_" + name;
            slot += ".find(" + name + ")]";
        }
        for (const auto* expr : {reducer.input.get(), reducer.key.get()}) {
            if (expr == nullptr) {
                continue;
            }
            const auto values = "cactus_inputs_" + std::to_string(index) + (expr == reducer.key.get() ? "_key" : "");
            out << "    auto " << values << "_of = [&](entt::entity " << name << ") { return "
                << rewrite_expr(*expr, {}, program, {}, {}, &fold_scope) << "; };\n";
            emit_member_table(out, values, values + "_of(entt::null)", values + "_of(cactus_member)", name);
            member_inputs.emplace(expr, values + slot);
        }
    }
    return member_inputs;
}

// Filters every binding but the group binding, which keeps every member so
// its group filters decide which groups exist. Returns which were filtered.
static std::array<bool, 2> emit_reduced_binding_filters(std::ostringstream& out,
                                                        const RuleNode& sys,
                                                        const ReduceClause& reduce,
                                                        const HandlerContract* contract,
                                                        const PairCodegenScope& pair_codegen_scope,
                                                        const DecoratedProgram& program,
                                                        const std::optional<std::string>& indexed) {
    std::array<bool, 2> filtered{};
    for (std::size_t index = 0; index < filtered.size(); ++index) {
        const auto& name = pair_codegen_scope.bindings[index].binding_name;
        filtered[index]  = reduce.per_binding != name && name != indexed &&
                          !emit_binding_filter(out, sys, contract, index, pair_codegen_scope, program).empty();
    }
    return filtered;
}

// Snapshot positions and collider descriptors the fold reads, built once per pass.
static void emit_fold_tables(std::ostringstream& out,
                             const RuleNode& sys,
                             const ReduceClause& reduce,
                             const HandlerContract* contract,
                             PairCodegenScope& fold_scope,
                             const std::optional<std::string>& indexed,
                             bool finds_groups) {
    const bool uses_collider_queries = rule_uses_collider_queries(sys);
    const auto& reducer_stages       = staging_of(contract).reducers;
    for (std::size_t index = 0; index < fold_scope.bindings.size(); ++index) {
        const auto& name = fold_scope.bindings[index].binding_name;
        if (name == indexed) {
            continue;
        }
        const bool member_inputs = std::ranges::contains(reducer_stages, binding_stage(index));
        if (uses_collider_queries || (finds_groups && reduce.per_binding == name) || member_inputs) {
            emit_snapshot_positions(out, name);
        }
    }
    if (!uses_collider_queries) {
        return;
    }
    for (auto& binding : fold_scope.bindings) {
        if (binding.binding_name != indexed) {
            emit_collider_shape_cache(out, binding);
            binding.collider_shapes_cached = true;
        }
    }
}

// One group per `per` entity that passes the group filters; a targeted event
// keeps only the recipient's group.
static void emit_group_table(std::ostringstream& out,
                             const ReduceClause& reduce,
                             const std::vector<std::unique_ptr<ExprNode>>& predicates,
                             const std::function<std::string(const ExprNode&)>& rewrite,
                             Buffers buffers) {
    const auto& group = *reduce.per_binding;
    for (const auto& [type, name] : {std::pair{"cactus_reduce_acc", "cactus_groups"}, std::pair{"char", "cactus_group_live"}}) {
        out << "    " << buffer_cpp(type, name, buffers);
        out << "    " << name << ".resize(" << group << "_snapshot.size());\n";
    }
    out << "    for (std::size_t cactus_i = 0; cactus_i < " << group << "_snapshot.size(); ++cactus_i) {\n";
    out << "        const auto " << group << " = " << group << "_snapshot[cactus_i];\n";
    out << "        if (cactus_recipient.has_value() && *cactus_recipient != " << group << ") { continue; }\n";
    for (const auto index : reduce.group_predicates) {
        out << "        if (" << rejects(rewrite(*predicates[index])) << ") { continue; }\n";
    }
    out << "        cactus_group_live[cactus_i] = 1;\n";
    out << "    }\n";
}

// Folds one accepted row into its group's (or the total's) accumulator.
// `reads` declares the trait reads the fold's clauses share.
static void emit_fold_lambda(std::ostringstream& out,
                             const ReduceClause& reduce,
                             bool witness,
                             const PairCodegenScope& fold_scope,
                             const std::vector<const ExprNode*>& row_predicates,
                             const std::function<std::string(const ExprNode&)>& rewrite,
                             const std::string& reads) {
    out << "    auto cactus_fold = [&]([[maybe_unused]] entt::entity " << fold_scope.bindings[0].binding_name
        << ", [[maybe_unused]] entt::entity " << fold_scope.bindings[1].binding_name << ") {\n";
    out << "        cactus::runtime::entt_backend::count_candidate();\n";
    if (reduce.per_binding.has_value()) {
        const auto& group = *reduce.per_binding;
        out << "        const auto cactus_slot = cactus_positions_" << group << ".find(" << group << ");\n";
        out << "        if (cactus_slot == cactus::runtime::entt_backend::SnapshotPositions::kAbsent || "
               "cactus_group_live[cactus_slot] == 0) { return; }\n";
        out << "        auto& cactus_acc = cactus_groups[cactus_slot];\n";
        if (witness && reduce.reducers.empty()) {
            out << "        if (cactus_acc.cactus_witnessed) { return; }\n";
        }
    } else {
        out << "        auto& cactus_acc = cactus_total;\n";
    }
    out << reads;
    for (const auto* predicate : row_predicates) {
        out << "        if (" << rejects(rewrite(*predicate)) << ") { return; }\n";
    }
    emit_reducer_folds(out, reduce, rewrite, "        ", witness);
    out << "    };\n";
}

// Feeds every row to the fold, from the broad phase or the pass's plan when
// one applies, else the full product; a false activation gate feeds none.
// `filtered` marks the bindings whose snapshots the binding filters narrowed.
static void emit_fold_dispatch(std::ostringstream& out,
                               const RuleNode& sys,
                               const HandlerContract* contract,
                               bool gated,
                               const std::vector<PairBindingCodegen>& pair_binding_codegens,
                               const PairCodegenScope& fold_scope,
                               const DecoratedProgram& program,
                               const std::array<bool, 2>& filtered) {
    if (gated) {
        out << "    if (cactus_active) {\n";
    }
    const auto* spatial_root = spatial_join_root(sys, contract);
    if (spatial_root != nullptr) {
        emit_sap_pair_activation(
            out, *contract->spatial_join, *spatial_root, pair_binding_codegens, fold_scope, program, "cactus_fold");
    } else {
        std::array<std::string, 2> keeps;
        for (std::size_t index = 0; index < keeps.size(); ++index) {
            if (filtered[index]) {
                keeps[index] = "cactus_keep_" + fold_scope.bindings[index].binding_name;
            }
        }
        emit_unrecipient_pair_activation(
            out, sys, contract, pair_binding_codegens, fold_scope, program, keeps, "cactus_fold");
    }
    if (gated) {
        out << "    }\n";
    }
}

// ── Indexed folds ────────────────────────────────────────────────────────────
// A reduced pair pass whose spatial plan bounds the non-group binding by its
// own fixed values keeps that binding in a SpatialBindingIndex3D across passes.
// Each group entity then looks up the members its bounds overlap, oldest first,
// so every group folds the same rows in the same order as the full product.

static std::string cpp_trait_list(const std::vector<SymbolId>& traits, const DecoratedProgram& program) {
    std::vector<std::string> names;
    names.reserve(traits.size());
    for (const auto& trait : traits) {
        names.push_back(EnttCodegenUtils::trait_cpp_name(trait, trait.local_name, program));
    }
    return join_strings(names, ", ");
}

// Whether a member's bounds may change after construction: it carries every
// trait of some writer's target set, or it is a named entity a handler writes.
static std::string member_may_change(const TraitWriters& writers,
                                     const std::string& entity,
                                     const DecoratedProgram& program) {
    std::vector<std::string> tests;
    tests.reserve(writers.target_sets.size() + writers.named_entities.size());
    for (const auto& set : writers.target_sets) {
        tests.push_back("registry.all_of<" + cpp_trait_list(set, program) + ">(" + entity + ")");
    }
    for (const auto& named : writers.named_entities) {
        tests.push_back(entity + " == " + EnttCodegenUtils::named_slot_name(named));
    }
    return tests.empty() ? "false" : join_strings(tests, " || ");
}

// A stable 64-bit hash, so a program's generated keys never vary between runs.
static std::uint64_t stable_hash(std::string_view text) {
    std::uint64_t hash = 1469598103934665603ULL;
    for (const char c : text) {
        hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211ULL;
    }
    return hash;
}

// Declares `index` as the shared instance for the sync code that follows it.
static void emit_shared_index(std::ostringstream& out,
                              const std::string& index_type,
                              const std::string& index,
                              const std::string& sync,
                              bool spatial = false) {
    const auto declaration = "    auto& " + index + " = cactus::runtime::entt_backend::shared_binding_index<" +
                             index_type + ", " + std::to_string(stable_hash(index_type + sync)) + "ULL>();\n";
    out << declaration;
    auto* prepare = active_prepare_sink();
    if (prepare == nullptr) {
        out << sync;
        return;
    }
    *prepare << "    {\n" << declaration << sync << (spatial ? "    " + index + ".settle();\n" : "") << "    }\n";
}

// The grid cell size a spatial index starts from; 0 lets the index choose it when first built.
static std::string spatial_cell_size(const SpatialIndexPlan& plan,
                                     const std::vector<std::size_t>& origins,
                                     const DecoratedProgram& program) {
    if (program.grid_cell_size.has_value()) {
        return EnttCodegenUtils::float_literal_cpp(std::to_string(*program.grid_cell_size));
    }
    if (!is_collider_shape(plan.indexed_shape->kind)) {
        return "0.0F";
    }
    return constant_collider_cell_size(program, origins).value_or("0.0F");
}

constexpr std::string_view kStaticStoreMark = "@CACTUS_STATIC_STORE:";

// A static store, named once every index of the program is known (see
// assign_static_stores): `bounds` is the code that decides a member's bounds,
// `origins` the archetypes its members can come from.
static std::string static_store_placeholder(const std::string& bounds, const std::vector<std::size_t>& origins) {
    std::vector<std::string> names;
    names.reserve(origins.size());
    for (const auto origin : origins) {
        names.push_back(std::to_string(origin));
    }
    return "cactus::runtime::entt_backend::shared_static_store<" + std::string{kStaticStoreMark} +
           std::to_string(stable_hash(bounds)) + ":" + join_strings(names, ",") + "@>()";
}

void EnttSystemEmitter::assign_static_stores(std::string& code) {
    struct Placeholder {
        std::size_t at     = 0;
        std::size_t length = 0;
        std::string bounds;
        std::vector<std::string> origins;  // empty when unknown: then it may overlap any
    };
    std::vector<Placeholder> found;
    for (auto at = code.find(kStaticStoreMark); at != std::string::npos; at = code.find(kStaticStoreMark, at + 1)) {
        const auto start = at + kStaticStoreMark.size();
        const auto colon = code.find(':', start);
        const auto end   = code.find('@', colon);
        Placeholder placeholder{.at = at, .length = end + 1 - at, .bounds = code.substr(start, colon - start)};
        for (const auto part : std::views::split(std::string_view{code}.substr(colon + 1, end - colon - 1), ',')) {
            if (!part.empty()) {
                placeholder.origins.emplace_back(part.begin(), part.end());
            }
        }
        found.push_back(std::move(placeholder));
    }
    std::vector<std::size_t> group(found.size());
    std::ranges::iota(group, std::size_t{0});
    const auto root = [&](std::size_t index) {
        while (group[index] != index) {
            index = group[index];
        }
        return index;
    };
    for (std::size_t left = 0; left < found.size(); ++left) {
        for (std::size_t right = left + 1; right < found.size(); ++right) {
            const auto& a        = found[left];
            const auto& b        = found[right];
            const bool overlap   = a.origins.empty() || b.origins.empty() ||
                                 std::ranges::any_of(a.origins, [&](const std::string& origin) {
                                     return std::ranges::contains(b.origins, origin);
                                 });
            if (a.bounds == b.bounds && overlap) {
                group[root(right)] = root(left);
            }
        }
    }
    std::string named;
    named.reserve(code.size());
    std::size_t copied = 0;
    for (std::size_t index = 0; index < found.size(); ++index) {
        const auto& first = found[root(index)];
        named.append(code, copied, found[index].at - copied);
        named += std::to_string(stable_hash(first.bounds + ":" + join_strings(first.origins, ","))) + "ULL";
        copied = found[index].at + found[index].length;
    }
    named.append(code, copied);
    code = std::move(named);
}

// Takes the changes of the `followed` traits' entities, or rebuilds `index` from every
// current member; the catch_up call that follows then reclassifies the marked entities.
static void emit_index_refresh(std::ostringstream& out,
                               const std::string& index,
                               const std::string& reset_args,
                               const std::string& followed,
                               const std::string& member_view) {
    out << "    if (" << index << ".tracker().follow<" << followed
        << ">(registry, cactus::runtime::entt_backend::view_size_hint(" << member_view << "))) {\n";
    out << "        " << index << ".reset(registry" << reset_args << ");\n";
    out << "        for (const auto cactus_member : " << member_view << ") {\n";
    out << "            " << index << ".tracker().mark(cactus_member);\n";
    out << "        }\n";
    out << "    }\n";
}

static void emit_binding_index_sync(std::ostringstream& out,
                                    const SpatialIndexPlan& plan,
                                    const ExprNode& predicate,
                                    const PairBindingCodegen& binding,
                                    const PairCodegenScope& pair_codegen_scope,
                                    const DecoratedProgram& program) {
    const std::string ns    = "cactus::runtime::entt_backend::";
    const auto& name        = binding.scope.binding_name;
    const auto index        = "cactus_index_" + name;
    PairCodegenScope scope  = pair_codegen_scope;
    for (auto& entry : scope.bindings) {
        entry.collider_shapes_cached = false;
    }
    const auto proxy = sap_proxy_expression(*plan.indexed_shape, SpatialJoinDimension::Volume3D, name, "0", predicate,
                                            scope, program);
    // What decides a member's stored bounds; indexes that agree on it can share static members.
    std::ostringstream bounds;
    bounds << "        cactus_found.is_static = !(" << member_may_change(plan.writers, name, program) << ");\n";
    bounds << "        const auto cactus_proxy = " << proxy.code << ";\n";
    if (proxy.optional) {
        bounds << "        if (cactus_proxy.has_value()) {\n";
        bounds << "            cactus_found.bounds = std::pair{cactus_proxy->min, cactus_proxy->max};\n";
        bounds << "        }\n";
    } else {
        bounds << "        cactus_found.bounds = std::pair{cactus_proxy.min, cactus_proxy.max};\n";
    }
    const auto watched   = cpp_trait_list(plan.watched, program);
    const auto origins   = member_origins(program, plan.required);
    const auto cell_size = spatial_cell_size(plan, origins, program);
    const auto store     = static_store_placeholder(
        program.share_static_stores ? bounds.str() : bounds.str() + join_strings(binding.cpp_types, ", ") + watched + cell_size, origins);
    std::ostringstream sync;
    emit_index_refresh(sync, index, ", " + store + ", " + cell_size, watched, member_view_cpp(binding));
    sync << "    " << index << ".catch_up(registry, [&](entt::entity " << name << ") {\n";
    sync << "        " << ns << "SpatialBindingIndex3D::Classified cactus_found;\n";
    sync << "        if (!(" << member_test_cpp(binding, name) << ")) {\n";
    sync << "            return cactus_found;\n";
    sync << "        }\n";
    sync << "        cactus_found.member    = true;\n";
    sync << bounds.str();
    sync << "        return cactus_found;\n";
    sync << "    });\n";
    emit_shared_index(out, ns + "SpatialBindingIndex3D", index, sync.str(), true);
}

// Emits a walk over every group entity bound by `group_loop` (which opens the
// loop at `indent`), calling `call` for each member whose bounds overlap the
// group's, oldest first: static members from the index, dynamic members bounded
// afresh this pass.
static void emit_indexed_candidates(std::ostringstream& out,
                                    const SpatialIndexPlan& plan,
                                    const ExprNode& predicate,
                                    const std::vector<PairBindingCodegen>& pair_binding_codegens,
                                    const PairCodegenScope& scope,
                                    const DecoratedProgram& program,
                                    const std::string& indent,
                                    const std::string& group_loop,
                                    const std::string& call) {
    const std::string index_type = "cactus::runtime::entt_backend::SpatialBindingIndex3D";
    const auto& member           = pair_binding_codegens[plan.indexed].scope.binding_name;
    const auto& group            = pair_binding_codegens[1 - plan.indexed].scope.binding_name;
    const auto index             = "cactus_index_" + member;
    const auto member_proxy =
        sap_proxy_expression(*plan.indexed_shape, SpatialJoinDimension::Volume3D, member, "0", predicate, scope, program);
    const auto query_proxy =
        sap_proxy_expression(*plan.query_shape, SpatialJoinDimension::Volume3D, group, "0", predicate, scope, program);
    const auto bounds_of = [](const ProxyExpression& proxy, const std::string& value) {
        return proxy.optional ? value + "->" : value + ".";
    };
    const auto body = indent + "    ";
    out << indent << "std::vector<" << index_type << "::BoundedMember> cactus_dynamic;\n";
    out << indent << index << ".bound_dynamic([&](entt::entity " << member << ") -> std::optional<" << index_type
        << "::Bounds> {\n";
    out << body << "const auto cactus_proxy = " << member_proxy.code << ";\n";
    if (member_proxy.optional) {
        out << body << "if (!cactus_proxy.has_value()) { return std::nullopt; }\n";
    }
    out << body << "return std::pair{" << bounds_of(member_proxy, "cactus_proxy") << "min, "
        << bounds_of(member_proxy, "cactus_proxy") << "max};\n";
    out << indent << "}, cactus_dynamic);\n";
    out << indent << "std::vector<cactus::runtime::entt_backend::OrderedEntity> cactus_candidates;\n";
    out << group_loop;
    out << body << "const auto cactus_query = " << query_proxy.code << ";\n";
    if (query_proxy.optional) {
        out << body << "if (!cactus_query.has_value()) { continue; }\n";
    }
    out << body << index << ".candidates(registry, " << bounds_of(query_proxy, "cactus_query") << "min, "
        << bounds_of(query_proxy, "cactus_query") << "max, cactus_dynamic, cactus_candidates);\n";
    out << body << "for (const auto& [cactus_ordinal, " << member << "] : cactus_candidates) {\n";
    out << body << "    " << call << ";\n";
    out << body << "}\n";
    out << indent << "}\n";
}

static void emit_indexed_fold_dispatch(std::ostringstream& out,
                                       const SpatialIndexPlan& plan,
                                       const ExprNode& predicate,
                                       bool gated,
                                       const std::vector<PairBindingCodegen>& pair_binding_codegens,
                                       const PairCodegenScope& fold_scope,
                                       const DecoratedProgram& program) {
    const auto& member = pair_binding_codegens[plan.indexed].scope.binding_name;
    const auto& group  = pair_binding_codegens[1 - plan.indexed].scope.binding_name;
    if (gated) {
        out << "    if (cactus_active) {\n";
    }
    const std::string group_loop = "    for (std::size_t cactus_i = 0; cactus_i < " + group +
                                   "_snapshot.size(); ++cactus_i) {\n" +
                                   "        if (cactus_group_live[cactus_i] == 0) { continue; }\n" +
                                   "        const auto " + group + " = " + group + "_snapshot[cactus_i];\n";
    const auto call = "cactus_fold(" + (plan.indexed == 0 ? member + ", " + group : group + ", " + member) + ")";
    emit_indexed_candidates(out, plan, predicate, pair_binding_codegens, fold_scope, program, "    ", group_loop, call);
    if (gated) {
        out << "    }\n";
    }
}

// Invokes `dispatch_name` for every candidate tuple of an indexed plain pair
// pass, in (left, right) snapshot order like the broad-phase activation. Like
// it, every candidate is found, and the indexed binding's own filter applied,
// before the first tuple runs.
static void emit_indexed_pair_activation(std::ostringstream& out,
                                         const SpatialIndexPlan& plan,
                                         const ExprNode& predicate,
                                         const std::vector<PairBindingCodegen>& pair_binding_codegens,
                                         const PairCodegenScope& pair_codegen_scope,
                                         const DecoratedProgram& program,
                                         const std::string& member_keep,
                                         const std::string& dispatch_name) {
    const auto& member = pair_binding_codegens[plan.indexed].scope.binding_name;
    const auto& group  = pair_binding_codegens[1 - plan.indexed].scope.binding_name;
    out << "        {\n";
    emit_binding_index_sync(out, plan, predicate, pair_binding_codegens[plan.indexed], pair_codegen_scope, program);
    out << "        std::vector<std::pair<entt::entity, entt::entity>> cactus_indexed_tuples;\n";
    const auto collect = "cactus_indexed_tuples.emplace_back(" + group + ", " + member + ")";
    emit_indexed_candidates(out, plan, predicate, pair_binding_codegens, pair_codegen_scope, program, "        ",
                            "        for (const auto " + group + " : " + group + "_snapshot) {\n",
                            member_keep.empty() ? collect : "if (" + member_keep + "(" + member + ")) { " + collect + "; }");
    out << "        for (const auto& [cactus_left, cactus_right] : cactus_indexed_tuples) {\n";
    out << "            " << dispatch_name << "(cactus_left, cactus_right);\n";
    out << "        }\n";
    out << "        }\n";
}

// Emits the indexed activation when the pass has an index plan.
static bool emit_indexed_pair_activation_if_planned(std::ostringstream& out,
                                                    const ExprNode& predicate,
                                                    const std::vector<PairBindingCodegen>& pair_binding_codegens,
                                                    const PairCodegenScope& pair_codegen_scope,
                                                    const DecoratedProgram& program,
                                                    const std::array<std::string, 2>& keeps,
                                                    const std::string& dispatch_name) {
    const auto& plan = active_pass().spatial;
    if (active_pass().join != JoinMethod::StaticStore || !plan.has_value()) {
        return false;
    }
    emit_indexed_pair_activation(out, *plan, predicate, pair_binding_codegens, pair_codegen_scope, program,
                                 keeps.at(plan->indexed), dispatch_name);
    return true;
}

// ── Equality-indexed passes ──────────────────────────────────────────────────
// A pair pass with an equality join keeps the indexed binding's members in a
// DenseKeyIndex, or a FlatKeyIndex when a key part can only be hashed, keyed by
// values they never change. Each entity of the other binding visits exactly
// the members with its key, oldest first; every predicate is still checked.
// An `or` of key chains looks up one key per branch and merges the results.
// An identity key needs no index: the registry already finds the one member an
// entity names.

// The `==` comparison a key part reads its member side from.
static ExprPath key_comparison(const EqualityJoinKey& key) {
    return {key.member.begin(), key.member.end() - 1};
}

// The `where:` conjuncts an equality lookup's key fully proves, by predicate
// index: every key comparison, and each `or` whose disjuncts are exactly one
// branch's key comparisons.
static std::map<std::size_t, std::vector<ExprPath>> equality_proven_conjuncts(const RuleNode& sys,
                                                                             const EqualityJoinPlan& join) {
    std::map<std::size_t, std::vector<ExprPath>> proven;
    for (const auto& key : join.keys) {
        proven[key.predicate_index].push_back(key_comparison(key));
    }
    if (join.branches.empty()) {
        return proven;
    }
    const auto index = join.branches.front().front().predicate_index;
    const auto& root = *sys.where_clause->predicates.at(index);
    const auto exact = [&](const std::vector<ExprPath>& disjuncts) {
        for (std::size_t branch = 0; branch < disjuncts.size(); ++branch) {
            auto atoms = chain_paths(root, disjuncts[branch], "and");
            std::vector<ExprPath> keyed;
            for (const auto& key : join.branches[branch]) {
                if (key.predicate_index != index) {
                    return false;
                }
                keyed.push_back(key_comparison(key));
            }
            std::ranges::sort(atoms);
            std::ranges::sort(keyed);
            if (atoms != keyed) {
                return false;
            }
        }
        return true;
    };
    for (const auto& conjunct : chain_paths(root, {}, "and")) {
        const auto disjuncts = chain_paths(root, conjunct, "or");
        if (disjuncts.size() == join.branches.size() && exact(disjuncts)) {
            proven[index].push_back(conjunct);
        }
    }
    return proven;
}

// The conjuncts of `predicates` left to check on the tuples an equality lookup
// yields, in order; nullopt when no lookup drives the pass. A lookup by the
// member itself, or of a left-indexed handler pass, proves nothing.
static std::optional<std::vector<const ExprNode*>> equality_residual(const RuleNode& sys,
                                                                     const HandlerContract* contract,
                                                                     const std::vector<const ExprNode*>& predicates,
                                                                     bool right_indexed) {
    const auto& plan = active_pass().equality;
    if (!plan.has_value() || plan->identity.has_value() || (right_indexed && plan->indexed != 1)) {
        return std::nullopt;
    }
    const auto proven = equality_proven_conjuncts(sys, *contract->equality_join);
    std::vector<const ExprNode*> residual;
    const auto& all = sys.where_clause->predicates;
    for (const auto* predicate : predicates) {
        const auto index =
            static_cast<std::size_t>(std::ranges::find(all, predicate, &std::unique_ptr<ExprNode>::get) - all.begin());
        const auto found = proven.find(index);
        if (found == proven.end()) {
            residual.push_back(predicate);
            continue;
        }
        for (const auto& conjunct : chain_paths(*predicate, {}, "and")) {
            if (!std::ranges::contains(found->second, conjunct)) {
                residual.push_back(resolve_expr_path(*predicate, conjunct));
            }
        }
    }
    return residual;
}

static std::string equality_index_type(const EqualityIndexPlan& plan) {
    return plan.dense.has_value()
               ? "cactus::runtime::entt_backend::DenseKeyIndex<" + std::to_string(plan.dense->values.size()) + ">"
               : "cactus::runtime::entt_backend::FlatKeyIndex<" + std::to_string(plan.parts.size()) + ">";
}

static std::string key_side(const ExprNode* side, const PairCodegenScope& scope, const DecoratedProgram& program) {
    return rewrite_expr(*side, {}, program, {}, {}, &scope);
}

static EqualityLookup member_sides(const EqualityIndexPlan& plan) {
    EqualityLookup sides;
    for (const auto& part : plan.parts) {
        sides.push_back(part.member);
    }
    return sides;
}

// The comma-separated key values of `sides`: dense parts, or every part hashed.
static std::string equality_key_values(const EqualityIndexPlan& plan,
                                       const EqualityLookup& sides,
                                       const PairCodegenScope& scope,
                                       const DecoratedProgram& program) {
    std::vector<std::string> values;
    if (plan.dense.has_value()) {
        for (const auto index : plan.dense->values) {
            values.push_back("cactus::runtime::entt_backend::dense_key_part(" + key_side(sides[index], scope, program) +
                             ")");
        }
    } else {
        for (const auto* side : sides) {
            values.push_back("cactus::runtime::entt_backend::equality_key_part(" + key_side(side, scope, program) + ")");
        }
    }
    return join_strings(values, ", ");
}

static std::string dense_key(const EqualityIndexPlan& plan, const std::string& block, const std::string& values) {
    return equality_index_type(plan) + "::Key{.block = " + block + ", .values = {" + values + "}}";
}

// A member's key; `member` names the member entity.
static std::string equality_member_key(const EqualityIndexPlan& plan,
                                       const std::string& member,
                                       const PairCodegenScope& scope,
                                       const DecoratedProgram& program) {
    const auto values = equality_key_values(plan, member_sides(plan), scope, program);
    if (!plan.dense.has_value()) {
        return equality_index_type(plan) + "::Key{" + values + "}";
    }
    std::string block = "entt::null";
    if (plan.dense->block_part.has_value()) {
        block = key_side(plan.parts[*plan.dense->block_part].member, scope, program);
    } else if (const auto* ranged = plan.dense->ranged; ranged != nullptr && ranged->trait.has_value()) {
        block = "registry.get<const " + EnttCodegenUtils::trait_cpp_name(*ranged->trait, ranged->trait->local_name, program) +
                ">(" + member + ")." + cpp_escaped(ranged->container);
    }
    return dense_key(plan, block, values);
}

// Replaces `out` with the members whose key equals `lookup`'s.
static std::string equality_find(const EqualityIndexPlan& plan,
                                 const EqualityLookup& lookup,
                                 const std::string& index,
                                 const std::string& out,
                                 const PairCodegenScope& scope,
                                 const DecoratedProgram& program) {
    const auto values = equality_key_values(plan, lookup, scope, program);
    if (!plan.dense.has_value()) {
        return index + ".find(registry, " + equality_index_type(plan) + "::Key{" + values + "}, " + out + ")";
    }
    if (plan.dense->ranged != nullptr && !plan.dense->block_part.has_value()) {
        return index + ".find_any_block(registry, {" + values + "}, " + out + ")";
    }
    const auto block = plan.dense->block_part.has_value() ? key_side(lookup[*plan.dense->block_part], scope, program)
                                                          : std::string{"entt::null"};
    return index + ".find(registry, " + dense_key(plan, block, values) + ", " + out + ")";
}

// The [lo, hi) of each dense part, read through `block` for ranged parts.
static ContainerExtents dense_extents(const EqualityIndexPlan& plan,
                                      const DenseKeyShape& dense,
                                      const std::string& block,
                                      const std::string& indent,
                                      const DecoratedProgram& program) {
    std::vector<const ResolvedFieldRange*> ranges;
    std::vector<std::optional<std::pair<std::string, std::string>>> fixed;
    for (const auto index : dense.values) {
        const auto& key   = *plan.parts[index].key;
        const auto* trait =
            key.trait.has_value() ? EnttCodegenUtils::find_trait(program, make_canonical_id(*key.trait)) : nullptr;
        const auto fields = trait == nullptr ? std::span<const ResolvedField>{} : std::span{trait->fields};
        const auto field  = std::ranges::find(fields, key.field, &ResolvedField::name);
        if (field == fields.end()) {
            throw CodegenError(plan.parts[index].member->location, "unknown equality key field '" + key.field + "'");
        }
        if (field->type.kind == TypeKind::Bool) {
            fixed.emplace_back(std::pair<std::string, std::string>{"0", "2"});
        } else if (field->type.kind == TypeKind::Enum) {
            const auto* enum_decl = EnttCodegenUtils::find_enum(
                program, field->type.symbol_id.has_value() ? field->type.symbol_id->local_name : field->type.name);
            if (enum_decl == nullptr) {
                throw CodegenError(plan.parts[index].member->location, "unknown enum '" + field->type.name + "'");
            }
            fixed.emplace_back(std::pair<std::string, std::string>{"0", std::to_string(enum_decl->variants.size())});
        } else {
            ranges.push_back(&*field->range);
            fixed.emplace_back(std::nullopt);
        }
    }
    auto extents = emit_container_extents(ranges, block, "return std::nullopt;", indent, program);
    std::vector<std::pair<std::string, std::string>> bounds;
    bounds.reserve(fixed.size());
    auto ranged = extents.bounds.begin();
    for (auto& entry : fixed) {
        bounds.push_back(entry.has_value() ? *entry : *ranged++);
    }
    extents.bounds = std::move(bounds);
    return extents;
}

static void emit_equality_index_sync(std::ostringstream& out,
                                     const EqualityIndexPlan& plan,
                                     const PairBindingCodegen& binding,
                                     const PairCodegenScope& pair_codegen_scope,
                                     const DecoratedProgram& program) {
    if (plan.identity.has_value()) {
        return;
    }
    const auto& name        = binding.scope.binding_name;
    const auto index        = "cactus_index_" + name;
    const auto index_type   = equality_index_type(plan);
    std::vector<std::string> keys;
    for (const auto& part : plan.parts) {
        if (part.key->trait.has_value()) {
            keys.push_back(EnttCodegenUtils::trait_cpp_name(*part.key->trait, part.key->trait->local_name, program));
        }
    }
    std::ostringstream sync;
    emit_index_refresh(sync, index, "", followed_traits_cpp(binding, keys), member_view_cpp(binding));
    sync << "    " << index << ".catch_up(\n";
    sync << "        registry,\n";
    sync << "        [&](entt::entity " << name << ") -> std::optional<" << index_type << "::Key> {\n";
    sync << "            if (!(" << member_test_cpp(binding, name) << ")) {\n";
    sync << "                return std::nullopt;\n";
    sync << "            }\n";
    sync << "            return " << equality_member_key(plan, name, pair_codegen_scope, program) << ";\n";
    if (!plan.dense.has_value()) {
        sync << "        });\n";
        emit_shared_index(out, index_type, index, sync.str());
        return;
    }
    const auto extents = dense_extents(plan, *plan.dense, "cactus_block", "            ", program);
    std::vector<std::string> bounds;
    bounds.reserve(extents.bounds.size());
    for (const auto& [lo, hi] : extents.bounds) {
        std::string bound = "std::pair<std::int64_t, std::int64_t>{";
        bound += lo;
        bound += ", ";
        bound += hi;
        bound += "}";
        bounds.push_back(std::move(bound));
    }
    sync << "        },\n";
    sync << "        [&]([[maybe_unused]] entt::entity cactus_block) -> std::optional<" << index_type << "::Extents> {\n";
    sync << extents.lookups;
    sync << "            return " << index_type << "::Extents{" << join_strings(bounds, ", ") << "};\n";
    sync << "        });\n";
    emit_shared_index(out, index_type, index, sync.str());
}

// The candidate buffers a pass's lookups reuse, declared before its loop.
static void emit_equality_buffers(std::ostringstream& out,
                                  const EqualityIndexPlan& plan,
                                  const std::string& indent,
                                  Buffers buffers = Buffers::Fresh) {
    const bool merged = plan.lookups.size() > 1;
    if (!plan.identity.has_value() || merged) {
        out << indent << buffer_cpp("entt::entity", "cactus_matches", buffers);
    }
    if (!plan.identity.has_value() && merged) {
        out << indent << buffer_cpp("entt::entity", "cactus_found", buffers);
    }
}

// Opens a loop binding each member that matches the current entity of the
// other binding, oldest first and each once; the caller closes it at `indent`.
static void emit_equality_member_loop(std::ostringstream& out,
                                      const EqualityIndexPlan& plan,
                                      const PairBindingCodegen& binding,
                                      const PairCodegenScope& scope,
                                      const DecoratedProgram& program,
                                      const std::string& indent) {
    const auto& member  = binding.scope.binding_name;
    const auto index    = "cactus_index_" + member;
    const auto alive    = [&](const std::string& entity) {
        return "cactus::runtime::entt_backend::named_alive<" + join_strings(binding.cpp_types, ", ") +
               ">(registry, " + entity + ")" + exclusion_test_cpp(binding, entity);
    };
    if (plan.lookups.size() == 1) {
        const auto& lookup = plan.lookups.front();
        if (plan.identity.has_value()) {
            out << indent << "const entt::entity " << member << " = " << key_side(lookup[*plan.identity], scope, program)
                << ";\n";
            out << indent << "if (" << alive(member) << ") {\n";
            return;
        }
        out << indent << equality_find(plan, lookup, index, "cactus_matches", scope, program) << ";\n";
        out << indent << "for (const auto " << member << " : cactus_matches) {\n";
        return;
    }
    out << indent << "cactus_matches.clear();\n";
    for (const auto& lookup : plan.lookups) {
        if (plan.identity.has_value()) {
            out << indent << "if (const entt::entity cactus_named = " << key_side(lookup[*plan.identity], scope, program)
                << "; " << alive("cactus_named") << ") { cactus_matches.push_back(cactus_named); }\n";
            continue;
        }
        out << indent << equality_find(plan, lookup, index, "cactus_found", scope, program) << ";\n";
        out << indent << "cactus_matches.insert(cactus_matches.end(), cactus_found.begin(), cactus_found.end());\n";
    }
    out << indent << "cactus::runtime::entt_backend::merge_equality_candidates(registry, cactus_matches);\n";
    out << indent << "for (const auto " << member << " : cactus_matches) {\n";
}

// Every lookup value of `plan`, for hoisting the reads they share.
static std::vector<const ExprNode*> equality_queries(const EqualityIndexPlan& plan) {
    std::vector<const ExprNode*> queries;
    for (const auto& lookup : plan.lookups) {
        queries.insert(queries.end(), lookup.begin(), lookup.end());
    }
    return queries;
}

// Emits a walk over every entity of the other binding bound by `group_loop` (which opens the
// loop at `indent`), calling `call` for each member with its key, oldest first.
static void emit_equality_candidates(std::ostringstream& out,
                                     const EqualityIndexPlan& plan,
                                     const std::vector<PairBindingCodegen>& pair_binding_codegens,
                                     const PairCodegenScope& scope,
                                     const DecoratedProgram& program,
                                     const std::string& indent,
                                     const std::string& group_loop,
                                     const std::string& call) {
    emit_equality_buffers(out, plan, indent);
    out << group_loop;
    auto key_scope = scope;
    out << hoist_reads(key_scope, 1 - plan.indexed, equality_queries(plan), program, indent + "    ");
    emit_equality_member_loop(out, plan, pair_binding_codegens[plan.indexed], key_scope, program, indent + "    ");
    out << indent << "        " << call << "\n";
    out << indent << "    }\n";
    out << indent << "}\n";
}

static void emit_equality_fold_dispatch(std::ostringstream& out,
                                        const EqualityIndexPlan& plan,
                                        bool gated,
                                        bool grouped,
                                        const std::vector<PairBindingCodegen>& pair_binding_codegens,
                                        const PairCodegenScope& fold_scope,
                                        const DecoratedProgram& program) {
    const auto& member = pair_binding_codegens[plan.indexed].scope.binding_name;
    const auto& group  = pair_binding_codegens[1 - plan.indexed].scope.binding_name;
    if (gated) {
        out << "    if (cactus_active) {\n";
    }
    const auto group_loop =
        grouped ? "    for (std::size_t cactus_i = 0; cactus_i < " + group + "_snapshot.size(); ++cactus_i) {\n" +
                      "        if (cactus_group_live[cactus_i] == 0) { continue; }\n" + "        const auto " + group +
                      " = " + group + "_snapshot[cactus_i];\n"
                : "    for (const auto " + group + " : " + group + "_snapshot) {\n";
    const auto call = "cactus_fold(" + (plan.indexed == 0 ? member + ", " + group : group + ", " + member) + ");";
    emit_equality_candidates(out, plan, pair_binding_codegens, fold_scope, program, "    ", group_loop, call);
    if (gated) {
        out << "    }\n";
    }
}

// Invokes `dispatch_name` for every tuple of a plain pair pass whose right
// binding is equality-indexed, in (left, right) snapshot order: the left
// snapshot in order, each left entity's members oldest first.
static bool emit_equality_pair_activation_if_planned(std::ostringstream& out,
                                                     const std::vector<PairBindingCodegen>& pair_binding_codegens,
                                                     const PairCodegenScope& pair_codegen_scope,
                                                     const DecoratedProgram& program,
                                                     const std::string& member_keep,
                                                     const std::string& dispatch_name) {
    const auto& plan = active_pass().equality;
    if (!plan.has_value() || plan->indexed != 1) {
        return false;
    }
    const auto& left  = pair_binding_codegens[0].scope.binding_name;
    const auto& right = pair_binding_codegens[1].scope.binding_name;
    out << "        {\n";
    emit_equality_index_sync(out, *plan, pair_binding_codegens[1], pair_codegen_scope, program);
    const auto call = dispatch_name + "(" + left + ", " + right + ");";
    emit_equality_candidates(out, *plan, pair_binding_codegens, pair_codegen_scope, program, "        ",
                             "        for (const auto " + left + " : " + left + "_snapshot) {\n",
                             member_keep.empty() ? call : "if (" + member_keep + "(" + right + ")) { " + call + " }");
    out << "        }\n";
    return true;
}

// ── Grid-region passes ───────────────────────────────────────────────────────
// A pair pass whose `where:` bounds the right binding's ranged cell fields by
// values of the left binding keeps those members in a DenseKeyIndex addressed
// by every ranged field. Each left entity visits only the slots inside its
// bounds, members oldest first; every predicate is still checked.

static std::string grid_index_type(const GridRegionPlan& plan) {
    return "cactus::runtime::entt_backend::DenseKeyIndex<" + std::to_string(plan.axes.size()) + ">";
}

static void emit_grid_index_sync(std::ostringstream& out,
                                 const GridRegionPlan& plan,
                                 const PairBindingCodegen& binding,
                                 const DecoratedProgram& program) {
    const auto* trait = EnttCodegenUtils::find_trait(program, make_canonical_id(plan.trait));
    if (trait == nullptr) {
        throw CodegenError({}, "unknown grid region trait '" + plan.trait.local_name + "'");
    }
    const auto trait_cpp    = EnttCodegenUtils::trait_cpp_name(plan.trait, plan.trait.local_name, program);
    const auto& name        = binding.scope.binding_name;
    const auto index        = "cactus_index_" + name;
    const auto index_type   = grid_index_type(plan);
    std::vector<const ResolvedFieldRange*> ranges;
    std::vector<std::string> values;
    for (const auto& axis : plan.axes) {
        const auto field = std::ranges::find(trait->fields, axis.field, &ResolvedField::name);
        if (field == trait->fields.end() || !field->range.has_value()) {
            throw CodegenError({}, "grid region field '" + axis.field + "' has no range");
        }
        ranges.push_back(&*field->range);
        values.push_back("cactus::runtime::entt_backend::dense_key_part(cactus_cell." + cpp_escaped(axis.field) + ")");
    }
    const auto block = plan.container.empty() ? std::string{"entt::null"} : "cactus_cell." + cpp_escaped(plan.container);
    std::ostringstream sync;
    emit_index_refresh(sync, index, "", followed_traits_cpp(binding, {trait_cpp}), member_view_cpp(binding));
    sync << "    " << index << ".catch_up(\n";
    sync << "        registry,\n";
    sync << "        [&](entt::entity " << name << ") -> std::optional<" << index_type << "::Key> {\n";
    sync << "            if (!(" << member_test_cpp(binding, name) << ")) {\n";
    sync << "                return std::nullopt;\n";
    sync << "            }\n";
    sync << "            const auto& cactus_cell = registry.get<const " << trait_cpp << ">(" << name << ");\n";
    sync << "            return " << index_type << "::Key{.block = " << block << ", .values = {" << join_strings(values, ", ")
         << "}};\n";
    sync << "        },\n";
    const auto extents = emit_container_extents(ranges, "cactus_block", "return std::nullopt;", "            ", program);
    std::vector<std::string> bounds;
    bounds.reserve(extents.bounds.size());
    for (const auto& [lo, hi] : extents.bounds) {
        bounds.push_back(std::format("std::pair<std::int64_t, std::int64_t>{{{}, {}}}", lo, hi));
    }
    sync << "        [&]([[maybe_unused]] entt::entity cactus_block) -> std::optional<" << index_type << "::Extents> {\n";
    sync << extents.lookups;
    sync << "            return " << index_type << "::Extents{" << join_strings(bounds, ", ") << "};\n";
    sync << "        });\n";
    emit_shared_index(out, index_type, index, sync.str());
}

// The summed sizes of the values a bound adds up, which bound its rounding error.
// NOLINTNEXTLINE(misc-no-recursion) -- a bound is an expression tree
static std::string bound_scale(const ExprNode& bound, const std::function<std::string(const ExprNode&)>& value) {
    const auto* binary = std::get_if<BinaryExpr>(&bound.expr);
    if (binary != nullptr && (binary->op == "+" || binary->op == "-")) {
        return bound_scale(*binary->left, value) + " + " + bound_scale(*binary->right, value);
    }
    return "std::abs(" + value(bound) + ")";
}

// Sets `cactus_lo`/`cactus_hi` to the slots the current left entity's bounds can reach.
static void emit_grid_bounds(std::ostringstream& out,
                             const GridRegionPlan& plan,
                             const PairCodegenScope& scope,
                             const DecoratedProgram& program,
                             const std::string& indent) {
    const auto value = [&](const ExprNode& expr) {
        return "static_cast<double>(" + rewrite_expr(expr, {}, program, {}, {}, &scope) + ")";
    };
    const auto limit = [](std::string_view end, const std::string& bound) {
        return std::format("cactus::runtime::entt_backend::region_{}({})", end, bound);
    };
    if (plan.radius_sq != nullptr) {
        out << indent << "const double cactus_reach = std::sqrt(std::max(0.0, " << value(*plan.radius_sq) << "));\n";
    }
    for (std::size_t index = 0; index < plan.axes.size(); ++index) {
        const auto& axis = plan.axes[index];
        const auto slot  = std::to_string(index);
        std::string lo   = "std::numeric_limits<std::int64_t>::min()";
        std::string hi   = "std::numeric_limits<std::int64_t>::max()";
        if (axis.center != nullptr && plan.radius_sq != nullptr) {
            const auto center = "cactus_center_" + slot;
            const auto scale  = "cactus_scale_" + slot;
            out << indent << "const double " << center << " = " << value(*axis.center) << ";\n";
            out << indent << "const double " << scale << " = " << bound_scale(*axis.center, value)
                << " + cactus_reach;\n";
            lo = limit("first", center + " - cactus_reach, " + scale);
            hi = limit("last", center + " + cactus_reach, " + scale);
        } else {
            if (axis.lo != nullptr) {
                lo = limit("first", value(*axis.lo));
            }
            if (axis.hi != nullptr) {
                hi = limit("last", value(*axis.hi));
            }
        }
        out << indent << "cactus_lo[" << slot << "] = " << lo << ";\n";
        out << indent << "cactus_hi[" << slot << "] = " << hi << ";\n";
    }
}

// The right binding's index and the buffers every visit reuses.
static void emit_grid_region_setup(std::ostringstream& out,
                                   const GridRegionPlan& plan,
                                   const PairBindingCodegen& binding,
                                   const DecoratedProgram& program) {
    const auto count = std::to_string(plan.axes.size());
    emit_grid_index_sync(out, plan, binding, program);
    out << "        std::vector<entt::entity> cactus_region;\n";
    out << "        std::array<std::int64_t, " << count << "> cactus_lo{};\n";
    out << "        std::array<std::int64_t, " << count << "> cactus_hi{};\n";
}

// Invokes `dispatch_name` for every right-binding member inside the bound left
// entity's region, oldest first.
static void emit_grid_region_visit(std::ostringstream& out,
                                   const GridRegionPlan& plan,
                                   const std::vector<PairBindingCodegen>& pair_binding_codegens,
                                   const PairCodegenScope& pair_codegen_scope,
                                   const DecoratedProgram& program,
                                   const std::string& member_keep,
                                   const std::string& dispatch_name,
                                   const std::string& indent) {
    const auto& left  = pair_binding_codegens[0].scope.binding_name;
    const auto& right = pair_binding_codegens[1].scope.binding_name;
    emit_grid_bounds(out, plan, pair_codegen_scope, program, indent);
    out << indent << "cactus_index_" << right << ".find_region(registry, cactus_lo, cactus_hi, cactus_region);\n";
    out << indent << "for (const auto " << right << " : cactus_region) {\n";
    const auto call = dispatch_name + "(" + left + ", " + right + ");";
    out << indent << "    " << (member_keep.empty() ? call : "if (" + member_keep + "(" + right + ")) { " + call + " }")
        << "\n";
    out << indent << "}\n";
}

// Invokes `dispatch_name` for every right-binding member inside each left
// entity's region, in (left, right) snapshot order.
static bool emit_grid_region_pair_activation_if_planned(std::ostringstream& out,
                                                        const std::vector<PairBindingCodegen>& pair_binding_codegens,
                                                        const PairCodegenScope& pair_codegen_scope,
                                                        const DecoratedProgram& program,
                                                        const std::array<std::string, 2>& keeps,
                                                        const std::string& dispatch_name) {
    const auto* plan = active_pass().grid;
    if (plan == nullptr) {
        return false;
    }
    const auto& left = pair_binding_codegens[0].scope.binding_name;
    out << "        {\n";
    emit_grid_region_setup(out, *plan, pair_binding_codegens[1], program);
    out << "        for (const auto " << left << " : " << left << "_snapshot) {\n";
    emit_grid_region_visit(out, *plan, pair_binding_codegens, pair_codegen_scope, program, keeps[1], dispatch_name,
                           "            ");
    out << "        }\n";
    out << "        }\n";
    return true;
}

// The `where:` predicates the fold checks per row: not group filters, not the
// gate, and not the binding filters that already ran.
static std::vector<const ExprNode*> fold_row_predicates(std::span<const std::size_t> group_predicates,
                                                        const std::vector<std::unique_ptr<ExprNode>>& predicates,
                                                        const HandlerContract* contract,
                                                        const std::array<bool, 2>& filtered) {
    std::vector<const ExprNode*> row_predicates;
    for (std::size_t index = 0; index < predicates.size(); ++index) {
        const auto stage = stage_at(staging_of(contract).where, index);
        const bool filtered_out =
            (stage == ClauseStage::BindingLeft && filtered[0]) || (stage == ClauseStage::BindingRight && filtered[1]);
        if (!std::ranges::contains(group_predicates, index) && stage != ClauseStage::Activation &&
            !filtered_out) {
            row_predicates.push_back(predicates[index].get());
        }
    }
    return row_predicates;
}

// The binding whose rows a delta pair keep recomputes: the `per` binding of a
// reduction, else the binding at the kept relation's `from` end. Sets whether
// that binding fills the kept relation's `from` end.
static std::optional<std::size_t> keep_unit_binding(const RuleNode& sys, bool& from_end) {
    const auto& keep = *sys.keep;
    const auto index_of = [&](const std::string& name) -> std::optional<std::size_t> {
        const auto& bindings = sys.pairs->bindings;
        const auto found     = std::ranges::find(bindings, name, &PairBindingNode::name);
        return found == bindings.end() ? std::nullopt
                                       : std::optional{static_cast<std::size_t>(found - bindings.begin())};
    };
    from_end = true;
    if (sys.reduce.has_value() && sys.reduce->per_binding.has_value()) {
        from_end = keep.arguments.empty() || keep.arguments[0].spelling == *sys.reduce->per_binding;
        return index_of(*sys.reduce->per_binding);
    }
    if (keep.arguments.empty() || keep.arguments[0].from_endpoint.has_value()) {
        return std::nullopt;
    }
    return index_of(keep.arguments[0].spelling);
}

// What a delta pair pass recomputes: the entities of binding `unit` whose rows may change,
// with its key indexes kept as state `state` of the registry.
struct PairDeltaShape {
    std::size_t unit = 0;
    std::uint32_t state = 0;
    std::string whole;         // true when the run evaluates every row
    std::string idle;          // true when the run evaluates no row; empty when no run is idle
    std::string units_target;  // receives the units of a narrowed run; empty for none
};

// A delta pair pass finds the units it recomputes through the keys of its
// equality join, kept per binding between runs, and restricts both snapshots:
// the units, and the other binding's entities that match them.
static void emit_pair_delta_setup(std::ostringstream& out,
                                  const RuleNode& sys,
                                  const HandlerContract* contract,
                                  const std::vector<PairBindingCodegen>& bindings,
                                  const PairCodegenScope& scope,
                                  const DecoratedProgram& program,
                                  HandlerBodyCodegen& body,
                                  const PairDeltaShape& shape) {
    // Classification promised delta, so the plan below must exist; falling back to full would hide its cost.
    if (contract == nullptr || !contract->equality_join.has_value() || !sys.where_clause.has_value() ||
        bindings.size() != 2) {
        throw CodegenError(sys.location, "delta rule '" + sys.name + "' has no equality join on its units");
    }
    const auto unit  = shape.unit;
    const auto other = 1 - unit;
    const auto& join = *contract->equality_join;
    auto clean_scope = scope;
    for (auto& binding : clean_scope.bindings) {
        binding.hoisted.clear();
    }
    std::vector<std::string> unit_keys;
    std::vector<std::string> other_keys;
    for (const auto& key : join.keys) {
        const auto& predicate = *sys.where_clause->predicates.at(key.predicate_index);
        const auto* member    = resolve_expr_path(predicate, key.member);
        const auto* query     = resolve_expr_path(predicate, key.query);
        if (member == nullptr || query == nullptr) {
            throw CodegenError(predicate.location, "delta rule '" + sys.name + "' has an unresolved join key");
        }
        const bool unit_indexed = unit == key.binding;
        unit_keys.push_back(rewrite_expr(unit_indexed ? *member : *query, {}, program, {}, {}, &clean_scope));
        other_keys.push_back(rewrite_expr(unit_indexed ? *query : *member, {}, program, {}, {}, &clean_scope));
    }
    body.keep_restricted     = true;
    const auto& unit_name    = bindings[unit].scope.binding_name;
    const auto& other_name   = bindings[other].scope.binding_name;
    const auto unit_members  = membership_cpp(bindings[unit]);
    const auto other_members = membership_cpp(bindings[other]);
    const auto keep_index    = std::to_string(shape.state);
    out << "    auto cactus_unit_key = [&]([[maybe_unused]] entt::entity " << unit_name << ") {\n";
    out << "        return std::make_tuple(" << join_strings(unit_keys, ", ") << ");\n";
    out << "    };\n";
    out << "    using cactus_keep_key = decltype(cactus_unit_key(entt::null));\n";
    out << "    auto cactus_other_key = [&]([[maybe_unused]] entt::entity " << other_name << ") {\n";
    out << "        return cactus_keep_key{";
    for (std::size_t index = 0; index < other_keys.size(); ++index) {
        out << (index == 0 ? "" : ", ") << "static_cast<std::tuple_element_t<" << index << ", cactus_keep_key>>("
            << other_keys[index] << ")";
    }
    out << "};\n";
    out << "    };\n";
    out << "    const auto cactus_in_unit = [&](entt::entity cactus_entity) {\n";
    out << "        return registry.valid(cactus_entity) && " << member_test_cpp(bindings[unit], "cactus_entity") << ";\n";
    out << "    };\n";
    out << "    const auto cactus_in_other = [&](entt::entity cactus_entity) {\n";
    out << "        return registry.valid(cactus_entity) && " << member_test_cpp(bindings[other], "cactus_entity") << ";\n";
    out << "    };\n";
    out << "    auto& cactus_keep_keys = cactus::runtime::entt_backend::keep_state<" << keep_index
        << ", cactus::runtime::entt_backend::KeepPairIndexes<cactus_keep_key>>(registry);\n";
    out << "    std::optional<std::vector<entt::entity>> cactus_restrict_" << unit_name << ";\n";
    out << "    std::optional<std::vector<entt::entity>> cactus_restrict_" << other_name << ";\n";
    // Keys follow every run with few changes; a run with many leaves them stale
    // until a run with few changes rebuilds them, so a world that moves whole pays no upkeep.
    out << "    const auto cactus_unit_domain = " << unit_members << ".size();\n";
    const auto rebuild = "cactus::runtime::entt_backend::rebuild_keep_pair_indexes(cactus_keep_keys, " + unit_members +
                         ", " + other_members + ", cactus_unit_key, cactus_other_key);\n";
    // A fold member first finds its changed units for the fold, then runs for the fold's units.
    const bool folded = body.fold != nullptr;
    if (folded) {
        out << "    if (cactus_fold.mode() == cactus::runtime::entt_backend::FoldRun::Mode::Collect) {\n";
    }
    out << "    const bool cactus_few_changes =\n";
    out << "        cactus_dirty.has_value() && " << delta_fits_cpp("cactus_dirty->size()", "cactus_unit_domain") << ";\n";
    out << "    if (cactus_few_changes && cactus_keep_keys.built) {\n";
    out << "        auto cactus_found = cactus::runtime::entt_backend::keep_pair_units(\n";
    out << "            registry, cactus_keep_keys, *cactus_dirty, cactus_in_unit, cactus_unit_key, cactus_in_other, "
           "cactus_other_key);\n";
    out << "        if (!cactus::runtime::entt_backend::keep_delta_too_large(cactus_found.size(), cactus_unit_domain)) {\n";
    out << "            cactus_restrict_" << unit_name
        << " = cactus::runtime::entt_backend::keep_units_where(cactus_found, cactus_in_unit);\n";
    out << "            cactus_restrict_" << other_name << " = cactus::runtime::entt_backend::keep_pair_partners(\n";
    out << "                registry, cactus_keep_keys, *cactus_restrict_" << unit_name << ", cactus_unit_key);\n";
    if (!shape.units_target.empty()) {
        out << "            " << shape.units_target << " = std::move(cactus_found);\n";
    }
    out << "        }\n";
    out << "    } else if (cactus_few_changes || ((" << shape.whole << ") && !cactus_full_check)) {\n";
    out << "        cactus::runtime::entt_backend::rebuild_keep_pair_indexes(cactus_keep_keys,\n";
    out << "            " << unit_members << ",\n";
    out << "            " << other_members << ",\n";
    out << "            cactus_unit_key, cactus_other_key);\n";
    out << "    } else if (!cactus_full_check" << (shape.idle.empty() ? "" : " && !(" + shape.idle + ")") << ") {\n";
    out << "        cactus_keep_keys.built = false;\n";
    out << "    }\n";
    if (!folded) {
        return;
    }
    out << "    if (cactus_restrict_" << unit_name << ".has_value()) {\n";
    out << "        cactus_fold.add(*cactus_restrict_" << unit_name << ");\n";
    out << "    } else {\n";
    out << "        cactus_fold.run_whole();\n";
    out << "    }\n";
    out << "    return;\n";
    out << "    }\n";
    out << "    if (cactus_dirty.has_value()) {\n";
    out << "        if (!cactus_keep_keys.built) {\n";
    out << "            " << rebuild;
    out << "        }\n";
    out << "        cactus_restrict_" << unit_name
        << " = cactus::runtime::entt_backend::keep_units_where(*cactus_dirty, cactus_in_unit);\n";
    out << "        cactus_restrict_" << other_name << " = cactus::runtime::entt_backend::keep_pair_partners(\n";
    out << "            registry, cactus_keep_keys, *cactus_restrict_" << unit_name << ", cactus_unit_key);\n";
    out << "    } else if (!cactus_full_check) {\n";
    out << "        " << rebuild;
    out << "    }\n";
}

// A delta pair keep that relations join or relation rows bind: its plan from classification.
static std::optional<KeepJoinPlan> delta_join_plan(const RuleNode& sys,
                                                   const HandlerContract* contract,
                                                   const DecoratedProgram& program) {
    if (delta_keep_body() == nullptr || contract == nullptr) {
        return std::nullopt;
    }
    return keep_join_plan(
        sys, *contract, [&](const SymbolId& relation) { return EnttCodegenUtils::find_relation(program, relation); });
}

// The code a join plan's delta run shares: each element's partners through the plan's links,
// and the seeds a run's changes give each binding.
class JoinDeltaCode {
public:
    // A unit run seeds a test through the unit's end: its partners in the new world may miss a removed row.
    JoinDeltaCode(const KeepJoinPlan& plan,
                  const std::vector<PairBindingCodegen>& bindings,
                  const DecoratedProgram& program,
                  std::optional<std::size_t> unit = std::nullopt)
        : plan_(&plan), bindings_(&bindings), program_(&program), unit_(unit) {
        for (const auto& binding : bindings) {
            if (binding.scope.row) {
                add_store(*binding.scope.relation);
            }
        }
        for (const auto& link : plan.branches) {
            if (link.relation.has_value()) {
                add_store(*link.relation);
            }
        }
    }

    void declare_stores(std::ostringstream& out) const {
        for (const auto& [canonical, entry] : stores_) {
            out << "    auto& " << entry.second << " = " << EnttCodegenUtils::relation_reader_cpp(*program_, entry.first)
                << ";\n";
        }
    }

    // How many elements of both bindings a whole run starts from.
    [[nodiscard]] std::string domain() const {
        std::vector<std::string> sizes;
        sizes.reserve(bindings_->size());
        for (const auto& binding : *bindings_) {
            sizes.push_back((binding.scope.row ? row_store(binding) : membership_cpp(binding)) + ".size()");
        }
        return join_strings(sizes, " + ");
    }

    // `cactus_partners(side, element, visit)`: the other binding's elements the links join to `element`.
    void declare_partners(std::ostringstream& out) const {
        out << "    auto cactus_partners = [&](std::size_t cactus_side, const cactus::runtime::entt_backend::KeepElement& "
               "cactus_element, const auto& cactus_visit) {\n";
        for (std::size_t side = 0; side < 2; ++side) {
            out << (side == 0 ? "        if (cactus_side == 0) {\n" : "        } else {\n");
            for (const auto& link : plan_->branches) {
                emit_link_partners(out, link, side);
            }
        }
        out << "        }\n";
        out << "    };\n";
    }

    // Fills `cactus_seeds`: the elements whose tuples this run's changes may have moved.
    void emit_seeds(std::ostringstream& out) const {
        out << "        std::array<std::vector<cactus::runtime::entt_backend::KeepElement>, 2> cactus_seeds;\n";
        out << "        for (const auto cactus_changed : *cactus_dirty) {\n";
        for (std::size_t side = 0; side < 2; ++side) {
            const auto& binding = (*bindings_)[side];
            if (!binding.scope.row) {
                out << "            cactus_seeds[" << side << "].push_back({.from = cactus_changed});\n";
                continue;
            }
            for (const auto end : {RelationEndpoint::From, RelationEndpoint::To}) {
                out << "            " << seed(side, end, "cactus_changed") << "\n";
            }
        }
        out << "        }\n";
        out << "        for (const auto& [cactus_from, cactus_to] : run_start.rows) {\n";
        for (std::size_t side = 0; side < 2; ++side) {
            if ((*bindings_)[side].scope.row) {
                out << "            cactus_seeds[" << side << "].push_back({.from = cactus_from, .to = cactus_to});\n";
            }
        }
        for (const auto& test : plan_->tests) {
            emit_test_seeds(out, test);
        }
        out << "        }\n";
    }

    [[nodiscard]] const std::string& row_store(const PairBindingCodegen& binding) const {
        return store_of(*binding.scope.relation);
    }

private:
    void add_store(const SymbolId& relation) {
        const auto canonical = make_canonical_id(relation);
        if (!stores_.contains(canonical)) {
            stores_.emplace(canonical, std::pair{relation, "cactus_join_store_" + std::to_string(stores_.size())});
        }
    }

    [[nodiscard]] const std::string& store_of(const SymbolId& relation) const {
        return stores_.at(make_canonical_id(relation)).second;
    }

    static std::string end_of(const std::string& element, const std::optional<RelationEndpoint>& end) {
        return element + (end == RelationEndpoint::To ? ".to" : ".from");
    }

    static const char* lookup(RelationEndpoint end) {
        return end == RelationEndpoint::From ? "for_each_from" : "for_each_to";
    }

    static const char* count(RelationEndpoint end) {
        return end == RelationEndpoint::From ? "count_from" : "count_to";
    }

    // Visits the elements of `side` whose `end` is `value`.
    [[nodiscard]] std::string elements_at(std::size_t side,
                                          const std::optional<RelationEndpoint>& end,
                                          const std::string& value,
                                          const std::string& visit) const {
        const auto& binding = (*bindings_)[side];
        if (!binding.scope.row) {
            return visit + "(cactus::runtime::entt_backend::KeepElement{.from = " + value + "});";
        }
        return row_store(binding) + "." + lookup(end.value_or(RelationEndpoint::From)) + "(" + value +
               ", [&](const auto& cactus_partner) { " + visit +
               "(cactus::runtime::entt_backend::KeepElement{.from = cactus_partner.from, .to = cactus_partner.to}); });";
    }

    [[nodiscard]] std::string seed(std::size_t side, const std::optional<RelationEndpoint>& end, const std::string& value) const {
        return elements_at(side, end, value, "cactus_seeds[" + std::to_string(side) + "].push_back");
    }

    // About how many tuples seeding through `end` of `side` at `value` re-evaluates.
    [[nodiscard]] std::string cost(std::size_t side, const std::optional<RelationEndpoint>& end, const std::string& value) const {
        const auto& binding = (*bindings_)[side];
        if (binding.scope.row) {
            return row_store(binding) + "." + count(end.value_or(RelationEndpoint::From)) + "(" + value + ")";
        }
        std::vector<std::string> degrees;
        for (const auto& link : plan_->branches) {
            const bool forward = link.from.binding == side;
            const auto& theirs = forward ? link.to : link.from;
            if (link.relation.has_value()) {
                degrees.push_back(store_of(*link.relation) + "." +
                                  count(forward ? RelationEndpoint::From : RelationEndpoint::To) + "(" + value + ")");
            } else if ((*bindings_)[theirs.binding].scope.row) {
                degrees.push_back(row_store((*bindings_)[theirs.binding]) + "." +
                                  count(theirs.end.value_or(RelationEndpoint::From)) + "(" + value + ")");
            } else {
                degrees.emplace_back("std::size_t{1}");
            }
        }
        return "(" + join_strings(degrees, " + ") + ")";
    }

    void emit_link_partners(std::ostringstream& out, const KeepJoinLink& link, std::size_t side) const {
        const bool forward = link.from.binding == side;
        const auto& mine   = forward ? link.from : link.to;
        const auto& theirs = forward ? link.to : link.from;
        const auto value   = end_of("cactus_element", mine.end);
        if (!link.relation.has_value()) {
            out << "            " << elements_at(theirs.binding, theirs.end, value, "cactus_visit") << "\n";
            return;
        }
        const auto* const target = forward ? "cactus_link.to" : "cactus_link.from";
        out << "            " << store_of(*link.relation) << "."
            << lookup(forward ? RelationEndpoint::From : RelationEndpoint::To) << "(" << value
            << ", [&](const auto& cactus_link) {\n";
        out << "                " << elements_at(theirs.binding, theirs.end, target, "cactus_visit") << "\n";
        out << "            });\n";
    }

    // A changed row of a tested relation reaches the elements bound at its ends; a test bound at both
    // ends reaches every tuple it changes through either, so it seeds through the cheaper one.
    void emit_test_seeds(std::ostringstream& out, const KeepTestEnds& test) const {
        const bool both = test.from.has_value() && test.to.has_value();
        if (both && unit_.has_value() && (test.from->binding == *unit_ || test.to->binding == *unit_)) {
            const bool from_unit = test.from->binding == *unit_;
            const auto& end      = from_unit ? *test.from : *test.to;
            out << "            " << seed(end.binding, end.end, from_unit ? "cactus_from" : "cactus_to") << "\n";
            return;
        }
        if (both) {
            out << "            if (" << cost(test.from->binding, test.from->end, "cactus_from")
                << " <= " << cost(test.to->binding, test.to->end, "cactus_to") << ") {\n";
            out << "                " << seed(test.from->binding, test.from->end, "cactus_from") << "\n";
            out << "            } else {\n";
            out << "                " << seed(test.to->binding, test.to->end, "cactus_to") << "\n";
            out << "            }\n";
            return;
        }
        if (test.from.has_value()) {
            out << "            " << seed(test.from->binding, test.from->end, "cactus_from") << "\n";
        }
        if (test.to.has_value()) {
            out << "            " << seed(test.to->binding, test.to->end, "cactus_to") << "\n";
        }
    }

    const KeepJoinPlan* plan_;
    const std::vector<PairBindingCodegen>* bindings_;
    const DecoratedProgram* program_;
    std::optional<std::size_t> unit_;
    std::map<std::string, std::pair<SymbolId, std::string>> stores_;
};

// The gate of a join plan's delta run: a run with changes it can follow, few enough for the domain.
static std::string join_delta_gate(const std::string& domain) {
    return "!cactus_full_check && !cactus_keep_unchanged && cactus_dirty.has_value() &&\n        " +
           delta_fits_cpp("cactus_dirty->size() + run_start.rows.size()", domain);
}

// A delta keep with `reduce per` or a kept trait over entities that relations join: the units are the
// changed units and the units the links join to changed partners; both snapshots shrink to them.
static void emit_join_unit_delta_setup(std::ostringstream& out,
                                       const RuleNode& sys,
                                       const KeepJoinPlan& plan,
                                       const std::vector<PairBindingCodegen>& bindings,
                                       const DecoratedProgram& program,
                                       HandlerBodyCodegen& body,
                                       std::size_t unit) {
    if (std::ranges::any_of(bindings, [](const PairBindingCodegen& binding) { return binding.scope.row; })) {
        throw CodegenError(sys.location, "delta rule '" + sys.name + "' groups relation rows by a unit");
    }
    const auto other         = 1 - unit;
    const auto& unit_name    = bindings[unit].scope.binding_name;
    const auto& other_name   = bindings[other].scope.binding_name;
    const JoinDeltaCode code(plan, bindings, program, unit);
    body.keep_restricted = true;
    out << "    std::optional<std::vector<entt::entity>> cactus_restrict_" << unit_name << ";\n";
    out << "    std::optional<std::vector<entt::entity>> cactus_restrict_" << other_name << ";\n";
    out << "    const auto cactus_unit_domain = " << membership_cpp(bindings[unit]) << ".size();\n";
    out << "    if (" << join_delta_gate("cactus_unit_domain") << ") {\n";
    code.declare_stores(out);
    code.declare_partners(out);
    code.emit_seeds(out);
    out << "        std::vector<entt::entity> cactus_found;\n";
    out << "        for (const auto& cactus_seed : cactus_seeds[" << unit << "]) {\n";
    out << "            cactus_found.push_back(cactus_seed.from);\n";
    out << "        }\n";
    out << "        for (const auto& cactus_seed : cactus_seeds[" << other << "]) {\n";
    out << "            cactus_partners(" << other << ", cactus_seed, [&](const auto& cactus_unit) { "
           "cactus_found.push_back(cactus_unit.from); });\n";
    out << "        }\n";
    out << "        cactus_found = cactus::runtime::entt_backend::live_oldest_first(registry, std::move(cactus_found));\n";
    out << "        if (!cactus::runtime::entt_backend::keep_delta_too_large(cactus_found.size(), cactus_unit_domain)) {\n";
    out << "            cactus_restrict_" << unit_name
        << " = cactus::runtime::entt_backend::keep_units_where(cactus_found, [&](entt::entity cactus_entity) { return "
        << member_test_cpp(bindings[unit], "cactus_entity") << "; });\n";
    out << "            std::vector<entt::entity> cactus_joined;\n";
    out << "            for (const auto cactus_unit : *cactus_restrict_" << unit_name << ") {\n";
    out << "                cactus_partners(" << unit << ", cactus::runtime::entt_backend::KeepElement{.from = cactus_unit}, "
           "[&](const auto& cactus_partner) { cactus_joined.push_back(cactus_partner.from); });\n";
    out << "            }\n";
    out << "            cactus_restrict_" << other_name
        << " = cactus::runtime::entt_backend::keep_units_where(\n";
    out << "                cactus::runtime::entt_backend::live_oldest_first(registry, std::move(cactus_joined)), "
           "[&](entt::entity cactus_entity) { return "
        << member_test_cpp(bindings[other], "cactus_entity") << "; });\n";
    out << "            cactus_units = std::move(cactus_found);\n";
    out << "        }\n";
    out << "    }\n";
    out << "    if (!cactus_restrict_" << unit_name
        << ".has_value() && !cactus_full_check && !cactus_keep_whole && !cactus_keep_unchanged) {\n";
    out << "        cactus::runtime::entt_backend::count_whole_keep_run();\n";
    out << "    }\n";
}

// A delta pair keep of relation rows without `reduce:` re-evaluates the tuples its changes reach and
// counts each kept row's witnesses; a whole run records them. Close the full pass with `}`.
static void emit_join_tuple_delta_open(std::ostringstream& out,
                                       const RuleNode& sys,
                                       const KeepJoinPlan& plan,
                                       const std::vector<PairBindingCodegen>& bindings,
                                       const PairCodegenScope& scope,
                                       const DecoratedProgram& program,
                                       HandlerBodyCodegen& body) {
    if (!sys.keep.has_value() || bindings.size() != 2) {
        throw CodegenError(sys.location, "delta rule '" + sys.name + "' has no pair of elements to witness");
    }
    body.keep_row_witnessed   = true;
    body.keep_tuple_witnessed = true;
    const JoinDeltaCode code(plan, bindings, program);
    auto clean_scope = scope;
    for (auto& binding : clean_scope.bindings) {
        binding.hoisted.clear();
    }
    out << "    auto& cactus_row_state = cactus::runtime::entt_backend::keep_state<" << body.keep_plan->index
        << ", cactus::runtime::entt_backend::KeepRowState>(registry);\n";
    out << "    auto& cactus_witnesses = cactus_row_state.witnesses;\n";
    out << "    std::optional<cactus::runtime::entt_backend::KeepRowChanges<"
           "std::ranges::range_value_t<decltype(cactus_kept_rows)>>> cactus_row_changes;\n";
    out << "    bool cactus_record_witnesses = false;\n";
    code.declare_stores(out);
    out << "    const auto cactus_tuple_domain = " << code.domain() << ";\n";
    out << "    if (cactus_row_state.built && " << join_delta_gate("cactus_tuple_domain") << ") {\n";
    code.declare_partners(out);
    code.emit_seeds(out);
    out << "        auto cactus_position = [&](std::size_t cactus_side, const cactus::runtime::entt_backend::KeepElement& "
           "cactus_element) -> std::optional<std::uint64_t> {\n";
    std::array<std::string, 2> arguments;
    for (std::size_t side = 0; side < 2; ++side) {
        const auto& binding = bindings[side];
        const auto element  = side == 0 ? "cactus_first" : "cactus_second";
        out << "            if (cactus_side == " << side << ") {\n";
        if (binding.scope.row) {
            const auto& rows = code.row_store(binding);
            out << "                const auto* cactus_entry = " << rows
                << ".find_entry(cactus_element.from, cactus_element.to);\n";
            out << "                return cactus_entry == nullptr ? std::nullopt : std::optional<std::uint64_t>{" << rows
                << ".order_of(*cactus_entry)};\n";
            arguments.at(side) = "const auto& " + binding.scope.binding_name + " = *" + rows + ".find_entry(" + element +
                                 ".from, " + element + ".to);";
        } else {
            out << "                if (!registry.valid(cactus_element.from) || !("
                << member_test_cpp(binding, "cactus_element.from") << ")) { return std::nullopt; }\n";
            out << "                return cactus::runtime::entt_backend::creation_ordinal(registry, cactus_element.from);\n";
            arguments.at(side) = "const auto " + binding.scope.binding_name + " = " + element + ".from;";
        }
        out << "            }\n";
    }
    out << "            return std::nullopt;\n";
    out << "        };\n";
    out << "        auto cactus_evaluate = [&](const cactus::runtime::entt_backend::KeepElement& cactus_first, "
           "const cactus::runtime::entt_backend::KeepElement& cactus_second) {\n";
    for (const auto& argument : arguments) {
        out << "            [[maybe_unused]] " << argument << "\n";
    }
    out << "            cactus::runtime::entt_backend::count_candidate();\n";
    if (sys.where_clause.has_value()) {
        for (const auto& predicate : sys.where_clause->predicates) {
            out << "            if (" << rejects(rewrite_expr(*predicate, {}, program, {}, {}, &clean_scope))
                << ") { return; }\n";
        }
    }
    out << relation_keep_tuple_body(*sys.keep, clean_scope, program, false);
    out << "        };\n";
    out << "        cactus_row_changes = cactus::runtime::entt_backend::keep_tuple_delta(cactus_witnesses, "
           "std::move(cactus_seeds), cactus_tuple_domain / 4, cactus_partners, cactus_position, cactus_evaluate, "
           "cactus_kept_rows);\n";
    out << "    }\n";
    out << "    if (!cactus_row_changes.has_value() && !cactus_full_check) {\n";
    out << "        if (!cactus_keep_whole && !cactus_keep_unchanged) {\n";
    out << "            cactus::runtime::entt_backend::count_whole_keep_run();\n";
    out << "        }\n";
    out << "        cactus_witnesses.clear();\n";
    out << "        cactus_row_state.built  = true;\n";
    out << "        cactus_record_witnesses = true;\n";
    out << "    }\n";
    out << "    if (!cactus_row_changes.has_value()) {\n";
    out << "    [&] {\n";
}

static void emit_join_tuple_delta_close(std::ostringstream& out) {
    out << "    }();\n";
    out << "    }\n";
}

static void emit_keep_pair_delta_setup(std::ostringstream& out,
                                       const RuleNode& sys,
                                       const HandlerContract* contract,
                                       const std::vector<PairBindingCodegen>& bindings,
                                       const PairCodegenScope& scope,
                                       const DecoratedProgram& program) {
    auto* body = delta_keep_body();
    if (body == nullptr) {
        return;
    }
    bool from_end   = true;
    const auto unit = keep_unit_binding(sys, from_end);
    if (!unit.has_value()) {
        throw CodegenError(sys.location, "delta keep rule '" + sys.name + "' has no equality join on its units");
    }
    body->keep_units_from_end = from_end;
    if (const auto plan = delta_join_plan(sys, contract, program); plan.has_value()) {
        emit_join_unit_delta_setup(out, sys, *plan, bindings, program, *body, *unit);
        return;
    }
    emit_pair_delta_setup(out,
                          sys,
                          contract,
                          bindings,
                          scope,
                          program,
                          *body,
                          {.unit         = *unit,
                           .state        = body->keep_plan->index,
                           .whole        = "cactus_keep_whole",
                           .idle         = "cactus_keep_unchanged",
                           .units_target = "cactus_units"});
}

// A delta pair handler's units are the entities of the binding it writes; a run that restricts
// no snapshot is whole.
static void emit_handler_pair_delta_setup(std::ostringstream& out,
                                          const RuleNode& sys,
                                          const HandlerContract* contract,
                                          const std::vector<PairBindingCodegen>& bindings,
                                          const PairCodegenScope& scope,
                                          const DecoratedProgram& program) {
    auto* body = delta_handler_body();
    if (body == nullptr) {
        return;
    }
    const auto& evaluation = body->handler_plan->evaluation;
    if (!evaluation.written_binding.has_value()) {
        throw CodegenError(sys.location, "delta rule '" + sys.name + "' writes no binding");
    }
    emit_pair_delta_setup(out,
                          sys,
                          contract,
                          bindings,
                          scope,
                          program,
                          *body,
                          {.unit = *evaluation.written_binding, .state = body->handler_plan->index, .whole = "!cactus_dirty.has_value()"});
    out << "    if (!cactus_restrict_" << bindings[*evaluation.written_binding].scope.binding_name << ".has_value()) {\n";
    out << "        cactus_dirty.reset();\n";
    out << "    }\n";
}

static void append_reducer_exprs(std::vector<const ExprNode*>& exprs, const ReduceClause& reduce) {
    for (const auto& reducer : reduce.reducers) {
        for (const auto* input : {reducer.input.get(), reducer.key.get()}) {
            if (input != nullptr) {
                exprs.push_back(input);
            }
        }
    }
}

// The conjuncts of the residual predicates that a prefix fold still checks: those on the item,
// then those on the member. The walk itself proves `older`.
static std::array<std::vector<const ExprNode*>, 2> prefix_conjuncts(const std::vector<const ExprNode*>& residual,
                                                                    const std::string& item) {
    std::array<std::vector<const ExprNode*>, 2> conjuncts;
    for (const auto* predicate : residual) {
        for (const auto& path : chain_paths(*predicate, {}, "and")) {
            const auto* conjunct = resolve_expr_path(*predicate, path);
            if (as_older_call(*conjunct) == nullptr) {
                conjuncts.at(row_key_dependencies(*conjunct, {item, ""}) != 0 ? 0 : 1).push_back(conjunct);
            }
        }
    }
    return conjuncts;
}

// Appends the members an item's key selects to `cactus_members`, oldest first.
static void emit_prefix_members(std::ostringstream& out,
                                const PairBindingCodegen& member,
                                const PairCodegenScope& item_scope,
                                const DecoratedProgram& program) {
    const auto& equality = active_pass().equality;
    const auto& name     = member.scope.binding_name;
    if (!equality.has_value()) {
        out << "            cactus_members = " << name << "_snapshot;\n";
        return;
    }
    if (active_pass().join == JoinMethod::SiblingFold) {
        out << "            cactus::runtime::entt_backend::append_siblings<"
            << EnttCodegenUtils::trait_cpp_name("std.core.Parent", program) << ">(registry, cactus_tree, "
            << key_side(equality->lookups.front().front(), item_scope, program) << ", [&](entt::entity " << name
            << ") { return " << member_test_cpp(member, name) << "; }, cactus_members);\n";
        return;
    }
    emit_equality_member_loop(out, *equality, member, item_scope, program, "            ");
    out << "                cactus_members.push_back(" << name << ");\n";
    out << "            }\n";
}

// Folds each item's older or newer members by one walk per key (see PrefixWalks).
static void emit_prefix_fold(std::ostringstream& out,
                             const RuleNode& sys,
                             const HandlerContract& contract,
                             bool gated,
                             const std::vector<PairBindingCodegen>& pair_binding_codegens,
                             const PairCodegenScope& scope,
                             const std::vector<const ExprNode*>& residual,
                             const std::function<std::string(const ExprNode&, const PairCodegenScope&)>& rewrite,
                             const DecoratedProgram& program) {
    const auto& reduce     = *sys.reduce;
    const auto& equality   = active_pass().equality;
    const auto group       = *contract.reduction->group_binding;
    const auto& item       = scope.bindings[group].binding_name;
    const auto& member     = scope.bindings[1 - group].binding_name;
    const bool newest      = contract.prefix_fold->newest_first;
    const auto conjuncts   = prefix_conjuncts(residual, item);
    const auto& on_item    = conjuncts[0];
    const auto& on_member  = conjuncts[1];
    const auto keys        = equality.has_value() ? equality_queries(*equality) : std::vector<const ExprNode*>{};

    auto member_exprs = on_member;
    append_reducer_exprs(member_exprs, reduce);
    auto member_scope = scope;
    out << "    const auto cactus_fold = [&](cactus_reduce_acc& cactus_acc, [[maybe_unused]] entt::entity " << member
        << ") {\n";
    out << "        cactus::runtime::entt_backend::count_candidate();\n";
    out << hoist_reads(member_scope, 1 - group, member_exprs, program, "        ");
    const auto on_member_scope = [&](const ExprNode& expr) { return rewrite(expr, member_scope); };
    for (const auto* conjunct : on_member) {
        out << "        if (" << rejects(on_member_scope(*conjunct)) << ") { return; }\n";
    }
    emit_reducer_folds(out, reduce, on_member_scope, "        ", false);
    out << "    };\n";

    out << (gated ? "    if (cactus_active) {\n" : "    {\n");
    out << "    static thread_local cactus::runtime::entt_backend::PrefixWalks<" << keys.size()
        << ", cactus_reduce_acc> cactus_walks;\n";
    out << "    cactus_walks.restart(" << item << "_snapshot.size());\n";
    if (active_pass().join == JoinMethod::SiblingFold) {
        out << "    const auto& cactus_tree = " << EnttCodegenUtils::hierarchy_index_expr(program) << ";\n";
    } else if (equality.has_value()) {
        emit_equality_buffers(out, *equality, "    ", Buffers::Kept);
    }
    out << "    for (std::size_t cactus_step = 0; cactus_step < " << item << "_snapshot.size(); ++cactus_step) {\n";
    out << "        const auto cactus_i = " << (newest ? item + "_snapshot.size() - 1 - cactus_step" : "cactus_step")
        << ";\n";
    out << "        if (cactus_group_live[cactus_i] == 0) { continue; }\n";
    out << "        const auto " << item << " = " << item << "_snapshot[cactus_i];\n";
    auto item_exprs = on_item;
    item_exprs.insert(item_exprs.end(), keys.begin(), keys.end());
    auto item_scope = scope;
    out << hoist_reads(item_scope, group, item_exprs, program, "        ");
    for (const auto* conjunct : on_item) {
        out << "        if (" << rejects(rewrite(*conjunct, item_scope)) << ") { continue; }\n";
    }
    std::vector<std::string> parts;
    parts.reserve(keys.size());
    for (const auto* key : keys) {
        parts.push_back("cactus::runtime::entt_backend::equality_key_part(" + key_side(key, item_scope, program) + ")");
    }
    out << "        auto& cactus_walk = cactus_walks.at({" << join_strings(parts, ", ")
        << "}, [&](std::vector<entt::entity>& cactus_members) {\n";
    emit_prefix_members(out, pair_binding_codegens[1 - group], item_scope, program);
    out << "        });\n";
    out << "        cactus_walks.fold_" << (newest ? "newer" : "older") << "(registry, " << item
        << ", cactus_walk, cactus_fold);\n";
    out << "        cactus_groups[cactus_i] = cactus_walk.state;\n";
    out << "    }\n";
    out << "    }\n";
}

// A reduced pair rule: snapshot both bindings, filter every binding but the
// group binding, build the groups, fold every accepted row in snapshot order,
// then dispatch per group. A false activation gate folds no row.
static void emit_reduced_pair_handler_body(std::ostringstream& out,
                                           const RuleNode& sys,
                                           const EventHandlerNode& handler,
                                           const std::vector<PairBindingCodegen>& pair_binding_codegens,
                                           const PairCodegenScope& pair_codegen_scope,
                                           const DecoratedProgram& program,
                                           const HandlerContract* contract) {
    const auto& reduce  = *sys.reduce;
    const bool keeps    = sys.keep.has_value();
    const bool witness  = keeps && sys.keep->arguments.empty() && sys.keep->condition == nullptr;
    const auto& index    = active_pass().spatial;
    const auto& equality = active_pass().equality;
    std::optional<std::string> indexed;
    if (index.has_value()) {
        indexed = pair_binding_codegens[index->indexed].scope.binding_name;
    } else if (equality.has_value()) {
        indexed = pair_binding_codegens[equality->indexed].scope.binding_name;
    }
    emit_keep_pair_delta_setup(out, sys, contract, pair_binding_codegens, pair_codegen_scope, program);
    emit_reduced_pair_snapshots(out, sys, contract, reduce, pair_binding_codegens, keeps, indexed);
    if (index.has_value()) {
        emit_binding_index_sync(out, *index, *spatial_join_root(sys, contract), pair_binding_codegens[index->indexed],
                                pair_codegen_scope, program);
    } else if (equality.has_value() && active_pass().join != JoinMethod::SiblingFold) {
        emit_equality_index_sync(out, *equality, pair_binding_codegens[equality->indexed], pair_codegen_scope, program);
    }
    const auto filtered =
        emit_reduced_binding_filters(out, sys, reduce, contract, pair_codegen_scope, program, indexed);
    const auto active   = activation_condition(sys, contract, program);
    if (!active.empty()) {
        out << "    const bool cactus_active = " << active << ";\n";
    }
    emit_reduce_types(out, reduce, witness);
    auto fold_scope = pair_codegen_scope;
    const bool prefix =
        active_pass().join == JoinMethod::PrefixFold || active_pass().join == JoinMethod::SiblingFold;
    const auto buffers = prefix ? Buffers::Kept : Buffers::Fresh;
    emit_fold_tables(out, sys, reduce, contract, fold_scope, indexed, !prefix);
    const auto member_inputs = emit_member_inputs(out, reduce, contract, fold_scope, program, indexed);
    const auto rewrite_in    = [&](const ExprNode& expr, const PairCodegenScope& scope) {
        const auto found = member_inputs.find(&expr);
        return found != member_inputs.end() ? found->second : rewrite_expr(expr, {}, program, {}, {}, &scope);
    };
    const auto rewrite = [&](const ExprNode& expr) { return rewrite_in(expr, fold_scope); };

    static const std::vector<std::unique_ptr<ExprNode>> no_predicates;
    const auto& predicates = sys.where_clause.has_value() ? sys.where_clause->predicates : no_predicates;
    std::optional<PairCodegenScope> group_scope;
    if (reduce.per_binding.has_value()) {
        group_scope.emplace();
        group_scope->bindings.push_back(*pair_codegen_scope.find(*reduce.per_binding));
        group_scope->bindings.front().writable = true;
        emit_group_table(out, reduce, predicates, rewrite, buffers);
    } else {
        out << "    cactus_reduce_acc cactus_total{};\n";
    }
    auto row_predicates = fold_row_predicates(reduce.group_predicates, predicates, contract, filtered);
    if (equality.has_value()) {
        row_predicates = equality_residual(sys, contract, row_predicates, false).value_or(row_predicates);
    }
    if (prefix) {
        emit_prefix_fold(out, sys, *contract, !active.empty(), pair_binding_codegens, fold_scope, row_predicates,
                         rewrite_in, program);
    } else {
        auto fold_exprs = row_predicates;
        append_reducer_exprs(fold_exprs, reduce);
        const auto reads = hoist_pair_reads(fold_scope, fold_exprs, program, "        ");
        emit_fold_lambda(out, reduce, witness, fold_scope, row_predicates, rewrite, reads);
        for (auto& binding : fold_scope.bindings) {
            binding.hoisted.clear();
        }
        if (index.has_value()) {
            emit_indexed_fold_dispatch(out, *index, *spatial_join_root(sys, contract), !active.empty(),
                                       pair_binding_codegens, fold_scope, program);
        } else if (equality.has_value()) {
            emit_equality_fold_dispatch(out, *equality, !active.empty(), reduce.per_binding.has_value(),
                                        pair_binding_codegens, fold_scope, program);
        } else {
            emit_fold_dispatch(out, sys, contract, !active.empty(), pair_binding_codegens, fold_scope, program, filtered);
        }
    }

    if (reduce.per_binding.has_value()) {
        out << "    " << buffer_cpp("cactus_reduce_row", "cactus_rows", buffers);
        out << "    for (std::size_t cactus_i = 0; cactus_i < cactus_groups.size(); ++cactus_i) {\n";
        out << "        if (cactus_group_live[cactus_i] == 0) { continue; }\n";
        out << "        const auto& cactus_acc = cactus_groups[cactus_i];\n";
        emit_reduce_row(out, reduce, *reduce.per_binding + "_snapshot[cactus_i]", program, "        ", witness);
        out << "    }\n";
    } else {
        emit_total_reduce_rows(out, reduce, program);
    }
    if (keeps && group_scope.has_value() && !sys.keep->arguments.empty()) {
        emit_reduced_relation_keep(out, *sys.keep, reduce, *group_scope, program);
    } else if (keeps && group_scope.has_value()) {
        emit_keep_commands(out, *sys.keep, reduce, *group_scope, program);
    }
    if (handler.body.empty()) {
        return;
    }
    emit_reduced_dispatch(out, sys, handler, group_scope.has_value() ? &*group_scope : nullptr, program);
}

// A reduced unary rule is always global: fold the filter domain in creation
// order into one row, then run the handler once. A false activation gate
// folds no row.
static void emit_reduced_unary_handler_body(std::ostringstream& out,
                                            const RuleNode& sys,
                                            const EventHandlerNode& handler,
                                            const HandlerDomainCodegen& domain,
                                            const DecoratedProgram& program,
                                            const HandlerContract* contract) {
    const auto& reduce = *sys.reduce;
    emit_reduce_types(out, reduce, false);
    out << "    cactus_reduce_acc cactus_total{};\n";
    const auto active = activation_condition(sys, contract, program);
    out << (active.empty() ? "    {\n" : "    if (" + active + ") {\n");
    emit_view_declaration(out, domain.filter_cpp_types, domain.exclude_cpp_types, 2);
    out << "        for ([[maybe_unused]] const auto entity : cactus::runtime::entt_backend::creation_ordered(registry, view)) {\n";
    emit_component_bindings_from_entity(out, domain.filter_bindings_list, "entity", 3, program);
    emit_filter_alias_bindings(out, domain.filter, program, 3);
    out << "            auto& cactus_acc = cactus_total;\n";
    const auto rewrite = [&](const ExprNode& expr) {
        return rewrite_expr(expr, domain.filter_traits, program, {}, domain.filter_cpp_overrides);
    };
    for (const auto* predicate : where_at(sys, contract, ClauseStage::Row)) {
        out << "            if (" << rejects(rewrite(*predicate)) << ") { continue; }\n";
    }
    emit_reducer_folds(out, reduce, rewrite, "            ", false);
    out << "        }\n";
    out << "    }\n";
    emit_total_reduce_rows(out, reduce, program);
    emit_reduced_dispatch(out, sys, handler, nullptr, program);
}

// `keep T` on a unary rule: one pass over the filter domain in creation order
// keeps each entity that passes `where:`. A false activation gate keeps none.
static void emit_unary_keep_handler_body(std::ostringstream& out,
                                         const RuleNode& sys,
                                         const HandlerDomainCodegen& domain,
                                         const DecoratedProgram& program,
                                         const HandlerContract* contract) {
    const auto& keep = *sys.keep;
    // A fieldless keep adds exactly the kept entities, so it needs no second buffer.
    const bool patches = keep_patches(keep);
    out << "    std::vector<entt::entity> cactus_kept_entities;\n";
    if (patches) {
        emit_keep_buffer(out, keep, program);
    }
    const auto active = activation_condition(sys, contract, program);
    out << (active.empty() ? "    {\n" : "    if (" + active + ") {\n");
    emit_view_declaration(out, domain.filter_cpp_types, domain.exclude_cpp_types, 2);
    if (delta_keep_body() != nullptr) {
        out << "        if (cactus_dirty.has_value() && "
            << delta_fits_cpp("cactus_dirty->size()", "cactus::runtime::entt_backend::view_size_hint(view)") << ") {\n";
        out << "            cactus_units = cactus::runtime::entt_backend::live_oldest_first(registry, "
               "std::move(*cactus_dirty));\n";
        out << "        }\n";
        out << "        for (auto entity :\n";
        out << "             cactus_units.has_value()\n";
        out << "                 ? cactus::runtime::entt_backend::keep_units_where(\n";
        out << "                       *cactus_units, [&](entt::entity cactus_unit) { return view.contains(cactus_unit); })\n";
        out << "                 : cactus::runtime::entt_backend::creation_ordered(registry, view)) {\n";
    } else {
        out << "        for (auto entity : cactus::runtime::entt_backend::creation_ordered(registry, view)) {\n";
    }
    out << "            cactus::runtime::entt_backend::count_candidate();\n";
    emit_component_bindings_from_entity(out, domain.filter_bindings_list, "entity", 3, program);
    emit_filter_alias_bindings(out, domain.filter, program, 3);
    const auto rewrite = [&](const ExprNode& expr) {
        return rewrite_expr(expr, domain.filter_traits, program, {}, domain.filter_cpp_overrides);
    };
    for (const auto* predicate : where_at(sys, contract, ClauseStage::Row)) {
        out << "            if (" << rejects(rewrite(*predicate)) << ") { continue; }\n";
    }
    out << "            cactus_kept_entities.push_back(entity);\n";
    if (patches) {
        emit_keep_add(out, keep, "entity", rewrite, program, "            ");
    }
    out << "        }\n";
    out << "    }\n";
    out << "    const cactus::runtime::entt_backend::SnapshotPositions cactus_kept(cactus_kept_entities);\n";
    out << "    auto cactus_is_kept = [&](entt::entity cactus_carrier) {\n";
    out << "        return cactus_kept.find(cactus_carrier) != cactus::runtime::entt_backend::SnapshotPositions::kAbsent;\n";
    out << "    };\n";
    emit_keep_removals(out, keep, program, patches ? "cactus_kept_targets" : "cactus_kept_entities");
}

static void emit_relation_keep_handler_body(std::ostringstream& out,
                                            const RuleNode& sys,
                                            const EventHandlerNode& handler,
                                            const std::vector<PairBindingCodegen>& pair_binding_codegens,
                                            const PairCodegenScope& pair_codegen_scope,
                                            const DecoratedProgram& program,
                                            const HandlerContract* contract) {
    const auto& keep = *sys.keep;
    const auto plan  = delta_join_plan(sys, contract, program);
    if (!plan.has_value()) {
        emit_keep_pair_delta_setup(out, sys, contract, pair_binding_codegens, pair_codegen_scope, program);
    }
    emit_relation_keep_buffer(out, keep);
    if (plan.has_value()) {
        emit_join_tuple_delta_open(out, sys, *plan, pair_binding_codegens, pair_codegen_scope, program, *delta_keep_body());
    }
    const auto tuple_body = relation_keep_tuple_body(keep, pair_codegen_scope, program);
    emit_pair_handler_body(out, sys, handler, pair_binding_codegens, pair_codegen_scope, program, contract, &tuple_body);
    if (plan.has_value()) {
        emit_join_tuple_delta_close(out);
    }
    emit_relation_keep_run(out);
}

// ── Relation row passes ─────────────────────────────────────

static std::vector<std::string> emit_row_sort_keys(std::ostringstream& out,
                                                  const RuleNode& sys,
                                                  const HandlerContract* contract,
                                                  const std::string& params,
                                                  const std::string& tuple_args,
                                                  const PairCodegenScope& scope,
                                                  const DecoratedProgram& program) {
    std::vector<std::string> row_keys;
    const bool joined = scope.bindings.size() == 2 &&
                        std::ranges::all_of(scope.bindings, [](const auto& binding) { return binding.row; });
    for (std::size_t index = 0; index < sys.order_by.size(); ++index) {
        const auto stage = stage_at(staging_of(contract).order_by, index);
        const auto binding_index = stage == ClauseStage::BindingLeft ? std::size_t{0} : std::size_t{1};
        const auto key = "cactus_row_key" + std::to_string(index);
        const auto expression = rewrite_expr(*sys.order_by[index].expression, {}, program, {}, {}, &scope);
        out << "    auto " << key << " = ";
        if (is_binding_stage(stage) && scope.bindings[binding_index].row) {
            const auto type = joined ? gen_temp_name("joined_entry_" + std::to_string(binding_index), sys.location)
                                     : "cactus_row_entry";
            out << "cactus::runtime::memoize_relation_value<" << type << ">([&](const " << type << "& "
                << scope.bindings[binding_index].binding_name << ") { return " << expression << "; });\n";
            const auto* slot = joined && binding_index == 0 ? "first" : "second";
            row_keys.push_back(key + "(*cactus_row." + slot + ")");
            continue;
        }
        out << "[&](" << params << ") { return " << expression << "; };\n";
        auto row_key = key + "(";
        row_key += tuple_args;
        row_key += ")";
        row_keys.push_back(std::move(row_key));
    }
    return row_keys;
}

static void emit_row_tuple_order_and_limit(std::ostringstream& out,
                                           const RuleNode& sys,
                                           const HandlerContract* contract,
                                           const std::string& params,
                                           const std::string& tuple_args,
                                           const PairCodegenScope& scope,
                                           const DecoratedProgram& program) {
    if (!sys.order_by.empty()) {
        const auto row_keys = emit_row_sort_keys(out, sys, contract, params, tuple_args, scope, program);
        emit_keyed_sort(out, sys, "cactus_row_tuples", row_keys, 1);
    }
    if (!sys.limit.has_value()) {
        return;
    }
    const auto& limit = *sys.limit;
    if (limit.parts.empty()) {
        out << "    const auto cactus_row_limit = static_cast<std::size_t>(std::max("
            << rewrite_expr(*limit.count, {}, program, {}, {}, &scope) << ", 0));\n";
        out << "    if (cactus_row_tuples.size() > cactus_row_limit) { cactus_row_tuples.resize(cactus_row_limit); }\n";
        return;
    }
    std::vector<std::pair<std::string, std::string>> counters;
    counters.reserve(limit.parts.size());
    for (const auto& part : limit.parts) {
        counters.push_back(emit_limit_part_counters(out, part, scope, program));
    }
    const bool joined = scope.bindings.size() == 2 &&
                        std::ranges::all_of(scope.bindings, [](const auto& binding) { return binding.row; });
    out << "    std::erase_if(cactus_row_tuples, [&](const auto& cactus_tuple) {\n";
    std::vector<std::string> members;
    members.reserve(limit.parts.size());
    for (const auto& part : limit.parts) {
        std::string member = "first";
        if (!part.resolved_key.has_value()) {
            std::unreachable();
        }
        if (part.resolved_key->endpoint.has_value()) {
            member = joined && part.resolved_key->binding_index == 0 ? "first" : "second";
            member += *part.resolved_key->endpoint == RelationEndpoint::From ? "->from" : "->to";
        }
        members.push_back(std::move(member));
    }
    emit_limit_admission(out, counters, members, "return true");
    out << "        return false;\n";
    out << "    });\n";
}
// The binding order of a row pass: a lone row, or an entity and a row.
struct RowPassShape {
    bool unary     = false;
    bool row_first = false;
    std::string entity_name;

    [[nodiscard]] std::string args(const std::string& entity, const std::string& row) const {
        if (unary) {
            return row;
        }
        return row_first ? row + ", " + entity : entity + ", " + row;
    }

    // Arguments of one buffered (entity, row pointer) tuple.
    [[nodiscard]] std::string tuple_args(const std::string& tuple) const {
        return args(tuple + ".first", "*" + tuple + ".second");
    }
};

// Buffers the tuples that pass `where:`: rows by end lookup under an end-key
// join with the entity binding outermost, else in binding-major order. A
// keyed relation (`closure`, `shortest`) is only ever looked up by its key.
static void emit_row_tuple_collection(std::ostringstream& out,
                                      const RuleNode& sys,
                                      const RowPassShape& shape,
                                      bool keyed,
                                      const std::function<std::string(const ExprNode&)>& rewrite) {
    const auto collect = [&](const std::string& ind, const std::string& entity) {
        out << ind << "if (cactus_row_passes(" << shape.args(entity, "cactus_row")
            << ")) { cactus_row_tuples.emplace_back(" << entity << ", &cactus_row); }\n";
    };
    const auto join   = find_row_end_join(sys);
    const auto lookup = [&](const std::string& ind, const std::string& entity) {
        out << ind << "cactus_rows.for_each_" << (join->from_end ? "from" : "to") << "(" << rewrite(*join->key)
            << ", [&](const cactus_row_entry& cactus_row) {\n";
        collect(ind + "    ", entity);
        out << ind << "});\n";
    };
    const auto& entity = shape.entity_name;
    if (shape.unary) {
        if (keyed && join.has_value()) {
            lookup("    ", "entt::null");
            return;
        }
        out << "    for (const auto& cactus_row : cactus_rows.rows()) {\n";
        collect("        ", "entt::null");
        out << "    }\n";
        return;
    }
    if (join.has_value() && (!shape.row_first || keyed)) {
        out << "    for (auto " << entity << " : " << entity << "_snapshot) {\n";
        lookup("        ", entity);
        out << "    }\n";
        if (shape.row_first) {
            out << "    std::ranges::stable_sort(cactus_row_tuples, {}, [&](const auto& cactus_tuple) { return "
                   "cactus_rows.order_of(*cactus_tuple.second); });\n";
        }
        return;
    }
    const auto rows_loop   = std::string("for (const auto& cactus_row : cactus_rows.rows())");
    const auto entity_loop = "for (auto " + entity + " : " + entity + "_snapshot)";
    out << "    " << (shape.row_first ? rows_loop : entity_loop) << " {\n";
    out << "        " << (shape.row_first ? entity_loop : rows_loop) << " {\n";
    collect("            ", entity);
    out << "        }\n";
    out << "    }\n";
}

static void emit_row_callbacks(std::ostringstream& out,
                               const RuleNode& sys,
                               const EventHandlerNode& handler,
                               const std::string& params,
                               const std::vector<const ExprNode*>& guards,
                               const PairCodegenScope& scope,
                               const DecoratedProgram& program) {
    LexicalLocalBindings locals;
    for (const auto& binding : scope.bindings) {
        locals.insert(binding.binding_name);
    }
    LocalNumericKinds kinds;
    out << "    auto cactus_row_body = [&](" << params << ") {\n";
    out << (sys.keep.has_value() ? relation_keep_tuple_body(*sys.keep, scope, program)
                                : rewrite_stmt_block(handler.body, 2, {}, program, {}, false, {}, &scope, locals, kinds));
    out << "    };\n";
    out << "    auto cactus_row_passes = [&](" << params << ") {\n";
    out << "        cactus::runtime::entt_backend::count_candidate();\n";
    if (guards.empty()) {
        out << "        return true;\n";
    } else {
        emit_where_predicate_conjunction(
            out, guards, [&](const ExprNode& expr) { return rewrite_expr(expr, {}, program, {}, {}, &scope); });
    }
    out << "    };\n";
}

// A delta row-domain keep re-evaluates only the source rows its feed names
// since the last run, and counts each kept row's witnesses.
static void emit_keep_row_delta(std::ostringstream& out, std::uint32_t keep) {
    out << "    std::optional<cactus::runtime::entt_backend::KeepRowChanges<"
           "std::ranges::range_value_t<decltype(cactus_kept_rows)>>> cactus_row_changes;\n";
    out << "    auto& cactus_row_state = cactus::runtime::entt_backend::keep_state<" << keep
        << ", cactus::runtime::entt_backend::KeepRowState>(registry);\n";
    out << "    auto& cactus_witnesses = cactus_row_state.witnesses;\n";
    out << "    if (!cactus_full_check) {\n";
    out << "        auto& changed_rows = run_start.rows;\n";
    out << "        if (cactus_row_state.built && cactus_dirty.has_value() && cactus_dirty->empty() &&\n";
    out << "            " << delta_fits_cpp("changed_rows.size()", "cactus_rows.size()") << ") {\n";
    out << "            cactus_row_changes = cactus::runtime::entt_backend::keep_row_delta(\n";
    out << "                cactus_rows, cactus_witnesses, std::move(changed_rows), cactus_row_passes, cactus_row_body, "
           "cactus_kept_rows);\n";
    out << "        } else {\n";
    out << "            cactus_witnesses.clear();\n";
    out << "            cactus_row_state.built = true;\n";
    out << "        }\n";
    out << "    }\n";
}

// `each: R as r`, or a pair rule with one row binding. The rows are the
// store's live span, already in creation order.
static void emit_row_pass(std::ostringstream& out,
                          const RuleNode& sys,
                          const EventHandlerNode& handler,
                          const std::vector<PairBindingCodegen>& pair_binding_codegens,
                          const PairCodegenScope& scope,
                          const DecoratedProgram& program,
                          const HandlerContract* contract) {
    const bool unary        = pair_binding_codegens.size() == 1;
    const auto row_index    = unary || pair_binding_codegens[0].scope.row ? std::size_t{0} : std::size_t{1};
    const auto entity_index = 1 - row_index;
    const auto& row_name    = pair_binding_codegens[row_index].scope.binding_name;
    const auto& relation    = *pair_binding_codegens[row_index].scope.relation;
    const auto* declaration = EnttCodegenUtils::find_relation(program, relation);
    const bool keyed        = declaration != nullptr && declaration->derived_by_key();
    out << "    auto& cactus_rows = " << EnttCodegenUtils::relation_reader_cpp(program, relation) << ";\n";
    out << "    using cactus_row_entry = std::remove_cvref_t<decltype(cactus_rows)>::Entry;\n";
    std::string entity_name;
    if (unary) {
        out << "    if (cactus_recipient.has_value()) { return; }\n";
    } else {
        entity_name = pair_binding_codegens[entity_index].scope.binding_name;
        emit_pair_binding_snapshot(out, pair_binding_codegens[entity_index], 1, true);
        (void)emit_binding_filter(out, sys, contract, entity_index, scope, program);
        out << "    if (cactus_recipient.has_value()) {\n";
        out << "        std::erase_if(" << entity_name
            << "_snapshot, [&](entt::entity cactus_member) { return "
               "cactus_member != *cactus_recipient; });\n";
        out << "    }\n";
    }
    // The handler's parameters, in binding order.
    const auto param = [&](std::size_t index) {
        return index == row_index ? "[[maybe_unused]] const cactus_row_entry& " + row_name
                                  : "[[maybe_unused]] entt::entity " + entity_name;
    };
    const auto params                   = unary ? param(0) : param(0) + ", " + param(1);
    std::vector<const ExprNode*> guards = where_at(sys, contract, ClauseStage::Row);
    std::ranges::copy(where_at(sys, contract, binding_stage(row_index)), std::back_inserter(guards));
    const auto rewrite = [&](const ExprNode& expr) { return rewrite_expr(expr, {}, program, {}, {}, &scope); };
    emit_row_callbacks(out, sys, handler, params, guards, scope, program);
    const RowPassShape shape{.unary = unary, .row_first = row_index == 0, .entity_name = entity_name};
    auto* body           = delta_keep_body();
    const bool witnessed = unary && sys.keep.has_value() && body != nullptr;
    if (witnessed) {
        body->keep_row_witnessed = true;
        emit_keep_row_delta(out, body->keep_plan->index);
        out << "    if (!cactus_row_changes.has_value()) {\n";
    }
    out << "    std::vector<std::pair<entt::entity, const cactus_row_entry*>> cactus_row_tuples;\n";
    emit_row_tuple_collection(out, sys, shape, keyed, rewrite);
    emit_row_tuple_order_and_limit(out, sys, contract, params, shape.tuple_args("cactus_row"), scope, program);
    out << "    for (const auto& cactus_tuple : cactus_row_tuples) {\n";
    if (!witnessed) {
        out << "        cactus_row_body(" << shape.tuple_args("cactus_tuple") << ");\n";
        out << "    }\n";
        return;
    }
    out << "        const auto cactus_before = cactus_kept_rows.size();\n";
    out << "        cactus_row_body(" << shape.tuple_args("cactus_tuple") << ");\n";
    out << "        if (!cactus_full_check) {\n";
    out << "            cactus::runtime::entt_backend::witness_kept_row(cactus_witnesses, *cactus_tuple.second, "
           "cactus_kept_rows, cactus_before);\n";
    out << "        }\n";
    out << "    }\n";
    out << "    }\n";
}

struct RowLookupBlock {
    std::string opening;
    std::string closing;
};

static std::array<const RowEndKey*, 2> available_row_keys(const RowJoinPlan& plan,
                                                          std::size_t index,
                                                          std::uint8_t available) {
    std::array<const RowEndKey*, 2> result{};
    for (const auto& key : plan.keys[index]) {
        if ((key.dependencies & static_cast<std::uint8_t>(~available)) != 0) {
            continue;
        }
        auto& selected = result[key.from_end ? 0 : 1];
        if (selected == nullptr || (selected->dependencies != 0 && key.dependencies == 0)) {
            selected = &key;
        }
    }
    return result;
}

static RowLookupBlock row_lookup_block(const RuleNode& sys,
                                       const RowJoinPlan& plan,
                                       std::size_t index,
                                       std::uint8_t available,
                                       const PairCodegenScope& scope,
                                       const DecoratedProgram& program) {
    const auto& name  = scope.bindings[index].binding_name;
    const auto suffix = std::to_string(index);
    const auto rows   = gen_temp_name("joined_rows_" + suffix, sys.location);
    const auto type   = gen_temp_name("joined_entry_" + suffix, sys.location);
    const auto keys   = available_row_keys(plan, index, available);
    const auto lower  = [&](const RowEndKey& key) {
        const auto* expression = resolve_expr_path(*sys.where_clause->predicates[key.predicate], key.expression);
        return rewrite_expr(*expression, {}, program, {}, {}, &scope);
    };
    const bool from_key =
        keys[0] != nullptr && keys[0]->dependencies == 0 && (keys[1] == nullptr || keys[1]->dependencies != 0);
    const auto boolean = [](bool value) { return value ? std::string("true") : std::string("false"); };
    const auto arguments =
        (keys[0] == nullptr ? "0" : lower(*keys[0])) + ", " + (keys[1] == nullptr ? "0" : lower(*keys[1]));
    return {.opening = "cactus::runtime::for_each_relation_match<" + boolean(keys[0] != nullptr) + ", " +
                       boolean(keys[1] != nullptr) + ", " + boolean(from_key) + ">(" + rows + ", " + arguments +
                       ", [&](const " + type + "& " + name + ") {\n",
            .closing = "});\n"};
}

static std::array<std::string, 2> emit_row_binding_filters(std::ostringstream& out,
                                                           const RuleNode& sys,
                                                           const PairCodegenScope& scope,
                                                           const DecoratedProgram& program,
                                                           const HandlerContract* contract,
                                                           std::size_t driver) {
    std::array<std::string, 2> names;
    for (std::size_t index = 0; index < names.size(); ++index) {
        const auto predicates = where_at(sys, contract, binding_stage(index));
        if (predicates.empty()) {
            continue;
        }
        const auto suffix = std::to_string(index);
        const auto type   = gen_temp_name("joined_entry_" + suffix, sys.location);
        names[index]      = gen_temp_name("joined_filter_" + suffix, sys.location);
        out << "    auto " << names[index] << " = ";
        if (index != driver) {
            out << "cactus::runtime::memoize_relation_value<" << type << ">(";
        }
        out << "[&](const " << type << "& " << scope.bindings[index].binding_name << ") {\n";
        emit_where_predicate_conjunction(out, predicates, [&](const ExprNode& expression) {
            return rewrite_expr(expression, {}, program, {}, {}, &scope);
        });
        out << (index == driver ? "    };\n" : "    });\n");
    }
    return names;
}

// `R(x, y)` with x an end of the outer row holds only if R has a row at x. Stored
// and kept relations answer that from their end index; for `closure` and
// `shortest` it would be a search.
static std::vector<std::string> outer_end_guards(const std::vector<const ExprNode*>& predicates,
                                                 const std::string& outer,
                                                 const PairCodegenScope& scope,
                                                 const DecoratedProgram& program) {
    std::vector<std::string> checks;
    for (const auto* predicate : predicates) {
        for (const auto& path : chain_paths(*predicate, {}, "and")) {
            const auto* test        = std::get_if<RelationTestExpr>(&resolve_expr_path(*predicate, path)->expr);
            const auto* declaration = test == nullptr ? nullptr : EnttCodegenUtils::find_relation(program, test->relation);
            if (declaration == nullptr || declaration->derived_by_key() || test->from == nullptr || test->to == nullptr) {
                continue;
            }
            const bool from_end = row_endpoint(*test->from, outer).has_value();
            if (!from_end && !row_endpoint(*test->to, outer).has_value()) {
                continue;
            }
            checks.push_back(EnttCodegenUtils::relation_reader_cpp(program, test->relation) +
                             (from_end ? ".has_from(" : ".has_to(") +
                             rewrite_expr(from_end ? *test->from : *test->to, {}, program, {}, {}, &scope) + ")");
        }
    }
    return checks;
}

static void emit_joined_row_pass(std::ostringstream& out,
                                 const RuleNode& sys,
                                 const EventHandlerNode& handler,
                                 const PairCodegenScope& scope,
                                 const DecoratedProgram& program,
                                 const HandlerContract* contract) {
    if (!sys.row_join.has_value() || !sys.where_clause.has_value()) {
        throw CodegenError(sys.location, "a joined row pass requires a resolved endpoint-join plan");
    }
    const auto& plan = *sys.row_join;
    const bool filter_at_collection = sys.limit.has_value() || contract == nullptr || contract->writes.empty();
    out << "    if (cactus_recipient.has_value()) { return; }\n";
    std::vector<std::string> parameters;
    for (std::size_t index = 0; index < 2; ++index) {
        const auto suffix = std::to_string(index);
        const auto rows = gen_temp_name("joined_rows_" + suffix, sys.location);
        const auto type = gen_temp_name("joined_entry_" + suffix, sys.location);
        out << "    auto& " << rows << " = "
            << EnttCodegenUtils::relation_reader_cpp(program, *scope.bindings[index].relation) << ";\n";
        out << "    using " << type << " = std::remove_cvref_t<decltype(" << rows << ")>::Entry;\n";
        parameters.push_back("[[maybe_unused]] const " + type + "& " +
                             scope.bindings[index].binding_name);
    }
    const auto params = parameters[0] + ", " + parameters[1];
    const auto guards = where_at(sys, contract, ClauseStage::Row);
    emit_row_callbacks(out, sys, handler, params, guards, scope, program);
    const auto filters = emit_row_binding_filters(out, sys, scope, program, contract, plan.driver);
    const auto outer   = row_lookup_block(sys, plan, plan.driver, 0, scope, program);
    const auto inner =
        row_lookup_block(sys, plan, 1 - plan.driver, static_cast<std::uint8_t>(1U << plan.driver), scope, program);
    const auto enumerate = gen_temp_name("enumerate_join", sys.location);
    const auto accept = gen_temp_name("accept_join", sys.location);
    out << "    auto " << enumerate << " = [&](const auto& " << accept << ") {\n";
    const auto filter = [&](std::size_t index) {
        if (!filters[index].empty()) {
            out << "        if (!" << filters[index] << "(" << scope.bindings[index].binding_name << ")) { return; }\n";
        }
    };
    out << outer.opening;
    filter(plan.driver);
    for (const auto& check : outer_end_guards(guards, scope.bindings[plan.driver].binding_name, scope, program)) {
        out << "        if (!" << check << ") { return; }\n";
    }
    out << inner.opening;
    filter(1 - plan.driver);
    out << "        " << accept << "(" << scope.bindings[0].binding_name << ", " << scope.bindings[1].binding_name << ");\n";
    out << inner.closing << outer.closing << "    };\n";
    out << "    auto cactus_row_tuples = cactus::runtime::collect_relation_join<"
        << (plan.driver == 1 ? "true" : "false") << ", " << (filter_at_collection ? "true" : "false")
        << ">(" << gen_temp_name("joined_rows_0", sys.location) << ", "
        << gen_temp_name("joined_rows_1", sys.location) << ", " << enumerate << ", cactus_row_passes);\n";
    emit_row_tuple_order_and_limit(out, sys, contract, params, "*cactus_row.first, *cactus_row.second", scope, program);
    std::string selected = "cactus_row_tuples";
    if (!filter_at_collection) {
        selected = gen_temp_name("selected_rows", sys.location);
        out << "    auto " << selected << " = std::views::filter(cactus_row_tuples, [&](const auto& joined_tuple) {\n";
        out << "        return cactus_row_passes(*joined_tuple.first, *joined_tuple.second);\n";
        out << "    });\n";
    }
    out << "    for (const auto& joined_tuple : " << selected << ") {\n";
    out << "        cactus_row_body(*joined_tuple.first, *joined_tuple.second);\n";
    out << "    }\n";
}

// ── Passes over cells ───────────────────────────────────────────────────────

static std::string cell_variable(const std::string& alias) {
    return "cactus_cell_" + alias;
}

// The `int` dimensions a step to an adjacent cell moves along.
static std::string step_dimensions(const ResolvedTrait& trait) {
    std::vector<std::string> steps;
    for (std::size_t index = 0; index < trait.dimensions.size(); ++index) {
        if (trait.dimensions[index].range.has_value()) {
            steps.push_back(std::to_string(index) + "U");
        }
    }
    return "std::array<std::size_t, " + std::to_string(steps.size()) + ">{" + join_strings(steps, ", ") + "}";
}

struct CellPassShape {
    const RuleNode* rule        = nullptr;
    const ResolvedTrait* trait  = nullptr;
    const DecoratedProgram* program = nullptr;
    const HandlerDomainCodegen* domain = nullptr;

    [[nodiscard]] const CellDomainNode& cells() const {
        return *rule->cells;
    }
    [[nodiscard]] const std::string& left() const {
        return cells().aliases.front();
    }
    [[nodiscard]] const std::string& right() const {
        return cells().aliases.back();
    }
    [[nodiscard]] std::string rewrite(const ExprNode& expr) const {
        return rewrite_expr(expr, domain->filter_traits, *program, {}, domain->filter_cpp_overrides);
    }
    // The rows a proven rule visits follow the stored cells; an equality-bounded pair visits every cell.
    [[nodiscard]] bool follows_stored_cells() const {
        return cells().keeps_rest && (!cells().pairs() || cells().adjacent.has_value());
    }
    [[nodiscard]] cell_codegen::CellScope scope(bool both) const {
        cell_codegen::CellScope result{.trait = trait, .aliases = {}};
        for (const auto& alias : cells().aliases) {
            if (!both && alias != left()) {
                continue;
            }
            result.aliases.push_back(cell_codegen::CellAliasCodegen{.alias = alias, .cell = cell_variable(alias)});
        }
        return result;
    }
};

// Every `where:` predicate, checked per row; the `adjacent` bound holds by construction.
static std::vector<const ExprNode*> cell_row_predicates(const RuleNode& sys) {
    std::vector<const ExprNode*> predicates;
    if (!sys.where_clause.has_value() || !sys.cells.has_value()) {
        return predicates;
    }
    for (std::size_t index = 0; index < sys.where_clause->predicates.size(); ++index) {
        if (sys.cells->adjacent != index) {
            predicates.push_back(sys.where_clause->predicates[index].get());
        }
    }
    return predicates;
}

// `for (... cactus_cell_<left> ...) {`: the left cells of a carrier's rows.
static void emit_cell_loop_open_header(std::ostringstream& out, const CellPassShape& shape, const std::string& ind) {
    const auto& cells = shape.cells();
    const auto cell   = cell_variable(shape.left());
    if (!shape.follows_stored_cells()) {
        out << ind << "for (std::uint64_t " << cell << " = 0; " << cell << " < cactus_shape.count(); ++" << cell
            << ") {\n";
        return;
    }
    std::string columns;
    for (const auto& field : cells.rest_fields) {
        columns += ", " + shape.left() + "." + cpp_escaped(field);
    }
    if (columns.empty()) {
        out << ind << "for (const std::uint64_t " << cell << " : std::vector<std::uint64_t>{}) {\n";
        return;
    }
    const auto rows = cells.pairs() ? "cactus::runtime::stored_cells_and_neighbours(cactus_shape, " +
                                        step_dimensions(*shape.trait) + columns + ")"
                                  : "cactus::runtime::stored_cells(" + columns.substr(2) + ")";
    out << ind << "for (const std::uint64_t " << cell << " : " << rows << ") {\n";
}

static void emit_cell_loop_open(std::ostringstream& out, const CellPassShape& shape, const std::string& ind) {
    emit_cell_loop_open_header(out, shape, ind);
    out << ind << "    cactus::runtime::entt_backend::count_cell_row();\n";
}

// Opens the loop over the right cells paired with the left one; close with emit_cell_partners_close.
static void emit_cell_partners_open(std::ostringstream& out, const CellPassShape& shape, const std::string& ind) {
    const auto& cells = shape.cells();
    const auto here   = cell_variable(shape.left());
    const auto there  = cell_variable(shape.right());
    if (cells.adjacent.has_value()) {
        out << ind << "{\n";
        out << ind << "for (const std::uint64_t " << there << " : cactus::runtime::adjacent_cells(cactus_shape, "
            << step_dimensions(*shape.trait) << ", " << here << ")) {\n";
        out << ind << "    if (" << there << " == cactus::runtime::kNoCell) { continue; }\n";
        return;
    }
    const auto scope = shape.scope(false);
    const cell_codegen::ActiveCellScope active(scope);
    std::vector<std::string> partners;
    for (const auto& branch : cells.key_branches) {
        std::vector<std::string> keys;
        for (std::size_t index = 0; index < branch.size(); ++index) {
            const auto& predicate = *shape.rule->where_clause->predicates[branch[index].predicate];
            keys.push_back(cell_codegen::key_cpp(shape.trait->dimensions[index],
                                                 shape.rewrite(*resolve_expr_path(predicate, branch[index].path))));
        }
        partners.push_back("cactus_shape.at(" + join_strings(keys, ", ") + ")");
    }
    out << ind << "std::array<std::uint64_t, " << partners.size() << "> cactus_partners{" << join_strings(partners, ", ")
        << "};\n";
    out << ind << "{\n";
    out << ind << "for (const std::uint64_t " << there << " : cactus::runtime::distinct_cells(cactus_partners)) {\n";
    out << ind << "    if (" << there << " == cactus::runtime::kNoCell) { continue; }\n";
}

static void emit_cell_partners_close(std::ostringstream& out, const std::string& ind) {
    out << ind << "}\n";
    out << ind << "}\n";
}

static void emit_cell_row_guard(std::ostringstream& out,
                                const CellPassShape& shape,
                                const std::string& ind,
                                std::string_view exit) {
    const auto scope = shape.scope(true);
    const cell_codegen::ActiveCellScope active(scope);
    for (const auto* predicate : cell_row_predicates(*shape.rule)) {
        out << ind << "if (" << rejects(shape.rewrite(*predicate)) << ") { " << exit << "; }\n";
    }
}

// Binds a carrier's components and its cell aliases.
static void emit_cell_carrier_bindings(std::ostringstream& out, const CellPassShape& shape, int indent) {
    emit_component_bindings_from_entity(out, shape.domain->filter_bindings_list, "entity", indent, *shape.program);
    emit_filter_alias_bindings(out, shape.domain->filter, *shape.program, indent);
    const std::string ind(static_cast<std::size_t>(indent) * 4, ' ');
    out << ind << "[[maybe_unused]] const auto cactus_shape = " << cell_codegen::shape_call(*shape.trait, shape.left())
        << ";\n";
    for (const auto& alias : shape.cells().aliases) {
        out << ind << "[[maybe_unused]] const entt::entity " << cell_carrier_variable(alias) << " = entity;\n";
    }
}

// The carriers of the pass in creation order, or just the recipient of a targeted event.
static void emit_cell_carriers(std::ostringstream& out, const CellPassShape& shape) {
    const auto& domain = *shape.domain;
    out << "    std::vector<entt::entity> cactus_carriers;\n";
    out << "    if (cactus_recipient.has_value()) {\n";
    std::vector<std::string> checks{"registry.valid(*cactus_recipient)"};
    checks.push_back("registry.all_of<" + join_strings(domain.filter_cpp_types, ", ") + ">(*cactus_recipient)");
    if (!domain.exclude_cpp_types.empty()) {
        checks.push_back("!registry.any_of<" + join_strings(domain.exclude_cpp_types, ", ") + ">(*cactus_recipient)");
    }
    out << "        if (" << join_strings(checks, " && ") << ") { cactus_carriers.push_back(*cactus_recipient); }\n";
    out << "    } else {\n";
    emit_view_declaration(out, domain.filter_cpp_types, domain.exclude_cpp_types, 2);
    out << "        cactus_carriers = cactus::runtime::entt_backend::creation_ordered(registry, view);\n";
    out << "    }\n";
}

static void emit_cell_reducer_bindings(std::ostringstream& out, const ReduceClause& reduce, const std::string& ind) {
    for (const auto& reducer : reduce.reducers) {
        out << ind << "[[maybe_unused]] const auto " << reducer.name << " = cactus_row." << reducer.name << ";\n";
    }
}

static std::string cell_handler_body(const CellPassShape& shape,
                                     const EventHandlerNode& handler,
                                     bool with_aliases,
                                     bool both) {
    auto lexical_locals = handler_lexical_locals(handler);
    LocalNumericKinds local_kinds;
    if (shape.rule->reduce.has_value()) {
        for (const auto& reducer : shape.rule->reduce->reducers) {
            lexical_locals.insert(reducer.name);
        }
    }
    const auto scope = shape.scope(both);
    std::optional<cell_codegen::ActiveCellScope> active;
    if (with_aliases) {
        active.emplace(scope);
    }
    // A reduced handler sees no row, so a bare name is never one of the domain's fields.
    const bool reduced = shape.rule->reduce.has_value();
    return rewrite_stmt_block(handler.body,
                              3,
                              reduced ? std::vector<std::string>{} : shape.domain->filter_traits,
                              *shape.program,
                              {},
                              false,
                              reduced ? std::unordered_map<std::string, std::string>{} : shape.domain->filter_cpp_overrides,
                              nullptr,
                              lexical_locals,
                              local_kinds);
}

// A rule without `reduce:`: the handler runs per row, so its writes are seen by later rows.
static void emit_cell_rows_pass(std::ostringstream& out, const CellPassShape& shape, const EventHandlerNode& handler) {
    const bool pairs = shape.cells().pairs();
    const auto here  = cell_variable(shape.left());
    const auto there = cell_variable(shape.right());
    emit_cell_carriers(out, shape);
    out << "    for (const entt::entity entity : cactus_carriers) {\n";
    emit_cell_carrier_bindings(out, shape, 2);
    out << "        auto cactus_cell_body = [&]([[maybe_unused]] std::uint64_t " << here;
    if (pairs) {
        out << ", [[maybe_unused]] std::uint64_t " << there;
    }
    out << ") {\n";
    emit_cell_row_guard(out, shape, "            ", "return");
    out << cell_handler_body(shape, handler, true, true);
    out << "        };\n";
    emit_cell_loop_open(out, shape, "        ");
    if (pairs) {
        emit_cell_partners_open(out, shape, "            ");
        out << "                cactus_cell_body(" << here << ", " << there << ");\n";
        emit_cell_partners_close(out, "            ");
    } else {
        out << "            cactus_cell_body(" << here << ");\n";
    }
    out << "        }\n";
    out << "    }\n";
}

// A reduced rule: every aggregate comes from one snapshot, before any handler of the pass runs.
static void emit_cell_reduced_pass(std::ostringstream& out, const CellPassShape& shape, const EventHandlerNode& handler) {
    const auto& reduce  = *shape.rule->reduce;
    const bool pairs    = shape.cells().pairs();
    const bool per_cell = reduce.per_binding.has_value() && shape.cells().names(*reduce.per_binding);
    const bool total    = !reduce.per_binding.has_value();
    const auto here     = cell_variable(shape.left());
    const auto rewrite  = [&](const ExprNode& expr) { return shape.rewrite(expr); };
    emit_reduce_types(out, reduce, false);
    out << "    std::vector<cactus_reduce_row> cactus_rows;\n";
    out << "    std::vector<std::uint64_t> cactus_row_cells;\n";
    if (total) {
        out << "    cactus_reduce_acc cactus_total{};\n";
    }
    emit_cell_carriers(out, shape);
    out << "    for (const entt::entity entity : cactus_carriers) {\n";
    emit_cell_carrier_bindings(out, shape, 2);
    if (total) {
        out << "        auto& cactus_acc = cactus_total;\n";
    } else if (!per_cell) {
        out << "        cactus_reduce_acc cactus_acc{};\n";
    }
    emit_cell_loop_open(out, shape, "        ");
    if (per_cell) {
        out << "            cactus_reduce_acc cactus_acc{};\n";
    }
    std::string ind = "            ";
    if (pairs) {
        emit_cell_partners_open(out, shape, ind);
        ind += "    ";
    }
    emit_cell_row_guard(out, shape, ind, "continue");
    {
        const auto scope = shape.scope(true);
        const cell_codegen::ActiveCellScope active(scope);
        emit_reducer_folds(out, reduce, rewrite, ind, false);
    }
    if (pairs) {
        emit_cell_partners_close(out, "            ");
    }
    if (per_cell) {
        emit_reduce_row(out, reduce, "entity", *shape.program, "            ");
        out << "            cactus_row_cells.push_back(" << here << ");\n";
    }
    out << "        }\n";
    if (!per_cell && !total) {
        emit_reduce_row(out, reduce, "entity", *shape.program, "        ");
    }
    out << "    }\n";
    if (total) {
        out << "    {\n";
        out << "        const auto& cactus_acc = cactus_total;\n";
        emit_reduce_row(out, reduce, "entt::entity{entt::null}", *shape.program, "        ");
        out << "    }\n";
    }
    if (per_cell) {
        out << "    for (std::size_t cactus_index = 0; cactus_index < cactus_rows.size(); ++cactus_index) {\n";
        out << "        const auto& cactus_row = cactus_rows[cactus_index];\n";
    } else {
        out << "    for (const auto& cactus_row : cactus_rows) {\n";
    }
    out << "        [[maybe_unused]] const entt::entity entity = cactus_row.cactus_group;\n";
    emit_cell_reducer_bindings(out, reduce, "        ");
    if (per_cell) {
        out << "        auto& " << shape.left() << " = registry.get<"
            << EnttCodegenUtils::trait_cpp_name(shape.cells().trait, shape.cells().trait_name, *shape.program)
            << ">(entity);\n";
        out << "        [[maybe_unused]] const auto cactus_shape = " << cell_codegen::shape_call(*shape.trait, shape.left())
            << ";\n";
        out << "        const std::uint64_t " << here << " = cactus_row_cells[cactus_index];\n";
        out << "        [[maybe_unused]] const entt::entity " << cell_carrier_variable(shape.left()) << " = entity;\n";
    }
    out << "        [&] {\n";
    out << cell_handler_body(shape, handler, per_cell, false);
    out << "        }();\n";
    out << "    }\n";
}

static void emit_cell_rule_body(std::ostringstream& out,
                                const RuleNode& sys,
                                const EventHandlerNode& handler,
                                const HandlerDomainCodegen& domain,
                                const DecoratedProgram& program,
                                const HandlerContract* contract) {
    const auto* trait =
        sys.cells.has_value() ? EnttCodegenUtils::find_trait(program, make_canonical_id(sys.cells->trait)) : nullptr;
    if (trait == nullptr) {
        throw CodegenError(sys.location, "the dimensioned trait of rule '" + sys.name + "' is unknown");
    }
    const CellPassShape shape{.rule = &sys, .trait = trait, .program = &program, .domain = &domain};
    emit_activation_gate(out, sys, contract, program);
    if (sys.reduce.has_value()) {
        emit_cell_reduced_pass(out, shape, handler);
    } else {
        emit_cell_rows_pass(out, shape, handler);
    }
}

struct HandlerBodyInputs {
    const HandlerDomainCodegen* domain                          = nullptr;
    const std::vector<PairBindingCodegen>* pair_binding_codegens = nullptr;
    const PairCodegenScope* pair_codegen_scope                  = nullptr;
    const DecoratedProgram* program                             = nullptr;
    const HandlerContract* contract                             = nullptr;
    const std::string* trigger_binding                          = nullptr;
};

// A pass over relation rows, with its keep's buffer when it keeps them.
static void emit_relation_rows_body(std::ostringstream& out,
                                    const RuleNode& sys,
                                    const EventHandlerNode& handler,
                                    const HandlerBodyInputs& in) {
    emit_activation_gate(out, sys, in.contract, *in.program);
    if (sys.keep.has_value()) {
        emit_relation_keep_buffer(out, *sys.keep);
    }
    const auto plan = sys.keep.has_value() ? delta_join_plan(sys, in.contract, *in.program) : std::nullopt;
    if (plan.has_value()) {
        emit_join_tuple_delta_open(
            out, sys, *plan, *in.pair_binding_codegens, *in.pair_codegen_scope, *in.program, *delta_keep_body());
    }
    if (active_pass().rows == PassRows::JoinedRows) {
        emit_joined_row_pass(out, sys, handler, *in.pair_codegen_scope, *in.program, in.contract);
    } else {
        emit_row_pass(out, sys, handler, *in.pair_binding_codegens, *in.pair_codegen_scope, *in.program, in.contract);
    }
    if (plan.has_value()) {
        emit_join_tuple_delta_close(out);
    }
    if (sys.keep.has_value()) {
        emit_relation_keep_run(out);
    }
}

// A pass that runs the handler body per row.
static void emit_row_body(std::ostringstream& out,
                          const RuleNode& sys,
                          const EventHandlerNode& handler,
                          const HandlerBodyInputs& in) {
    const auto& domain   = *in.domain;
    const auto& program  = *in.program;
    const auto* contract = in.contract;
    emit_activation_gate(out, sys, contract, program);
    switch (active_pass().rows) {
        case PassRows::Lifecycle:
            emit_lifecycle_handler_body(out, sys, handler, *in.trigger_binding, program, contract);
            return;
        case PassRows::PairSnapshots:
            emit_handler_pair_delta_setup(out, sys, contract, *in.pair_binding_codegens, *in.pair_codegen_scope, program);
            emit_pair_handler_body(out, sys, handler, *in.pair_binding_codegens, *in.pair_codegen_scope, program, contract);
            return;
        case PassRows::Selectionless:
            emit_selectionless_handler_body(out, handler, domain.filter_traits, program, domain.filter_cpp_overrides);
            return;
        case PassRows::EntityScan:
            emit_fallback_handler_body(out,
                                       sys,
                                       handler,
                                       domain.filter_bindings_list,
                                       domain.filter_traits,
                                       program,
                                       domain.filter_cpp_overrides,
                                       contract);
            return;
        case PassRows::View:
        case PassRows::CreationView:
        case PassRows::StorageWalk:
        case PassRows::Maintained:
        case PassRows::Sorted:
        case PassRows::SortedSnapshot:
        case PassRows::Fused:
            emit_filtered_handler_body(out, sys, handler, domain, program, contract);
            return;
        case PassRows::RelationRows:
        case PassRows::JoinedRows:
        case PassRows::TreeWalk:
        case PassRows::Cells:
            break;
    }
    std::unreachable();
}

// Visits the entities of the other binding that one step of `Parent` joins to `target`, oldest first.
static void emit_walk_partners(std::ostringstream& out,
                               const PairBindingCodegen& target,
                               const PairBindingCodegen& other,
                               const DecoratedProgram& program,
                               const std::string& visit) {
    const auto& name = other.scope.binding_name;
    if (active_pass().join == JoinMethod::Children) {
        out << "        cactus_tree.for_each_child(" << target.scope.binding_name << ", [&](entt::entity " << name
            << ") {\n";
        out << "            if (" << member_test_cpp(other, name) << ") { " << visit << "; }\n";
        out << "        });\n";
        return;
    }
    out << "        if (const auto " << name << " = registry.get<const "
        << EnttCodegenUtils::trait_cpp_name("std.core.Parent", program) << ">(" << target.scope.binding_name
        << ").parent; registry.valid(" << name << ") && " << member_test_cpp(other, name) << ") { " << visit
        << "; }\n";
}

// A rule of a tree walk over the targets the walk hands in. Each target is finished before the next
// one starts, and its partners are looked up at that moment, so it sees what the walk projected before.
static void emit_tree_walk_body(std::ostringstream& out,
                                const RuleNode& sys,
                                const EventHandlerNode& handler,
                                const HandlerBodyInputs& in) {
    const auto& program   = *in.program;
    const auto& bindings  = *in.pair_binding_codegens;
    const auto position   = in.contract->tree_access.value().target.value();
    const auto& target    = bindings.at(position);
    const auto& other     = bindings.at(1 - position);
    auto scope            = *in.pair_codegen_scope;
    const auto& left      = bindings[0].scope.binding_name;
    const auto& right     = bindings[1].scope.binding_name;
    const auto active     = activation_condition(sys, in.contract, program);
    const auto rewrite    = [&](const ExprNode& expr) { return rewrite_expr(expr, {}, program, {}, {}, &scope); };
    static const std::vector<std::unique_ptr<ExprNode>> no_predicates;
    const auto predicates = fold_row_predicates(
        sys.reduce.has_value() ? std::span<const std::size_t>(sys.reduce->group_predicates) : std::span<const std::size_t>(),
        sys.where_clause.has_value() ? sys.where_clause->predicates : no_predicates,
        in.contract,
        {});
    const auto head = [&](const std::string& name) {
        out << "    auto " << name << " = [&](";
        if (sys.reduce.has_value()) {
            out << "cactus_reduce_acc& cactus_acc, ";
        }
        out << "[[maybe_unused]] entt::entity " << left << ", [[maybe_unused]] entt::entity " << right << ") {\n";
        out << "        cactus::runtime::entt_backend::count_candidate();\n";
    };
    if (active_pass().join == JoinMethod::Children) {
        out << "    const auto& cactus_tree = " << EnttCodegenUtils::hierarchy_index_expr(program) << ";\n";
    }
    const auto loop = "    for (const auto " + target.scope.binding_name + " : cactus_targets) {\n";
    if (!sys.reduce.has_value()) {
        emit_activation_gate(out, sys, in.contract, program);
        LexicalLocalBindings locals{left, right};
        LocalNumericKinds kinds;
        const auto body = rewrite_stmt_block(
            handler.body, 2, {}, program, {}, false, {}, in.pair_codegen_scope, locals, kinds);
        head("cactus_walk_row");
        out << hoist_pair_reads(scope, predicates, program, "        ");
        emit_where_guard(out, predicates, rewrite);
        out << handler_row_count(handler, "        ") << body << "    };\n" << loop;
        emit_walk_partners(out, target, other, program, "cactus_walk_row(" + left + ", " + right + ")");
        out << "    }\n";
        return;
    }
    const auto& reduce = *sys.reduce;
    PairCodegenScope group_scope;
    group_scope.bindings.push_back(target.scope);
    group_scope.bindings.front().writable = true;
    emit_reduce_types(out, reduce, false);
    emit_reduced_body(out, sys, handler, &group_scope, program);
    if (!active.empty()) {
        out << "    const bool cactus_active = " << active << ";\n";
    }
    head("cactus_walk_fold");
    auto exprs = predicates;
    append_reducer_exprs(exprs, reduce);
    out << hoist_pair_reads(scope, exprs, program, "        ");
    emit_where_guard(out, predicates, rewrite);
    emit_reducer_folds(out, reduce, rewrite, "        ", false);
    out << "    };\n";
    for (auto& binding : scope.bindings) {
        binding.hoisted.clear();
    }
    out << "    " << buffer_cpp("cactus_reduce_row", "cactus_rows", Buffers::Kept) << loop;
    for (const auto index : reduce.group_predicates) {
        out << "        if (" << rejects(rewrite(*sys.where_clause->predicates[index])) << ") { continue; }\n";
    }
    out << "        cactus_reduce_acc cactus_acc{};\n";
    if (!active.empty()) {
        out << "        if (cactus_active) {\n";
    }
    emit_walk_partners(out, target, other, program, "cactus_walk_fold(cactus_acc, " + left + ", " + right + ")");
    if (!active.empty()) {
        out << "        }\n";
    }
    out << "        cactus_rows.clear();\n";
    emit_reduce_row(out, reduce, target.scope.binding_name, program, "        ");
    out << "        cactus_reduced_body(cactus_rows.back());\n";
    out << "    }\n";
}

// One handler's body, as its pass plan says.
static void emit_handler_body(std::ostringstream& out,
                              const RuleNode& sys,
                              const EventHandlerNode& handler,
                              const HandlerBodyInputs& in) {
    const auto& pass = active_pass();
    if (pass.rows == PassRows::TreeWalk) {
        emit_tree_walk_body(out, sys, handler, in);
        return;
    }
    if (pass.rows == PassRows::Cells) {
        emit_cell_rule_body(out, sys, handler, *in.domain, *in.program, in.contract);
        return;
    }
    if (pass.rows == PassRows::RelationRows || pass.rows == PassRows::JoinedRows) {
        emit_relation_rows_body(out, sys, handler, in);
        return;
    }
    switch (pass.sink) {
        case PassSink::KeepRelation:
            emit_relation_keep_handler_body(
                out, sys, handler, *in.pair_binding_codegens, *in.pair_codegen_scope, *in.program, in.contract);
            return;
        case PassSink::Keep:
            emit_unary_keep_handler_body(out, sys, *in.domain, *in.program, in.contract);
            return;
        case PassSink::Reduce:
            if (pass.rows == PassRows::PairSnapshots) {
                emit_reduced_pair_handler_body(
                    out, sys, handler, *in.pair_binding_codegens, *in.pair_codegen_scope, *in.program, in.contract);
            } else {
                emit_reduced_unary_handler_body(out, sys, handler, *in.domain, *in.program, in.contract);
            }
            return;
        case PassSink::Body:
            emit_row_body(out, sys, handler, in);
            return;
    }
    std::unreachable();
}

std::string EnttSystemEmitter::emit_system(const RuleNode& sys, const DecoratedProgram& program, PassMethods* printed) {
    std::ostringstream out;
    const auto domain = build_handler_domain(sys.filter, sys.exclude, program);

    const bool is_pair_system = sys.pairs.has_value();
    std::vector<PairBindingCodegen> pair_binding_codegens;
    PairCodegenScope pair_codegen_scope;
    if (is_pair_system) {
        // Semantic analysis already proved which binding — if any — a
        // `limit: 1 per <binding>` makes writable; codegen only consumes that
        // decision, it never re-derives it.
        for (const auto& binding : sys.pairs->bindings) {
            auto codegen            = build_pair_binding_codegen(binding, program);
            const auto* limit_part  = sys.limit.has_value() ? sys.limit->part_for(binding.name) : nullptr;
            codegen.scope.writable  = limit_part != nullptr && limit_part->provably_one;
            pair_codegen_scope.bindings.push_back(codegen.scope);
            pair_binding_codegens.push_back(std::move(codegen));
        }
    }
    if (sys.rows.has_value()) {
        PairBindingCodegen codegen;
        codegen.scope.binding_name = sys.rows->alias;
        codegen.scope.row          = true;
        codegen.scope.relation     = sys.rows->relation;
        pair_codegen_scope.bindings.push_back(codegen.scope);
        pair_binding_codegens.push_back(std::move(codegen));
    }

    for (const auto& handler : sys.handlers) {
        const auto* contract = graph_contract(sys, handler.resolved_trigger, program);
        const auto identity  = handler_identity(sys, handler);
        if (identity.has_value() && is_fused_projector(program, *identity)) {
            continue;
        }
        const bool prepared = identity.has_value() && EnttCodegenUtils::in_parallel_level(program, *identity);
        std::ostringstream prepare;
        const auto pass            = plan_pass(sys, handler, contract, program);
        if (printed != nullptr && identity.has_value()) {
            printed->insert_or_assign(identity->canonical_id(), method_text(pass));
        }
        const bool lifecycle       = handler.has_lifecycle_trigger();
        const auto trigger_binding = handler_trigger_binding(handler);
        const HandlerTriggerSpelling trigger{.spelling = lifecycle ? "" : handler.event_name,
                                             .binding  = trigger_binding};
        const HandlerTriggerScope trigger_scope(trigger);
        const bool walks = pass.rows == PassRows::TreeWalk;
        if (walks) {
            out << "const std::vector<entt::entity>& " << rule_function_name(sys, program, "on").name
                << "_targets(entt::registry& registry) {\n";
            out << "    return " << membership_cpp(pair_binding_codegens.at(contract->tree_access.value().target.value()))
                << ";\n";
            out << "}\n\n";
        }
        out << "void " << rule_function_name(sys, program, "on").name << "(entt::registry& registry";
        out << ", const " << handler_trigger_cpp_type(handler, program) << "& " << trigger_binding;
        // Recipient is meaningful only for event-triggered handlers dispatched
        // through generated_dispatch_event; phase dispatch always calls with
        // the default (targeted-event-delivery: routing has no meaning for a
        // phase activation).
        // A rule of a tree walk gets the targets of one step instead.
        const std::string_view scope_name = walks ? "cactus_targets" : "cactus_recipient";
        out << (walks ? ", std::span<const entt::entity> cactus_targets"
                      : ", std::optional<entt::entity> cactus_recipient = std::nullopt");
        out << ") {\n";
        out << "    (void)" << trigger_binding << ";\n";
        out << "    (void)" << scope_name << ";\n";
        if (program.contract_audit && identity.has_value()) {
            out << contract_audit::emit_handler_scope(*identity);
        }
        const auto* member = fold_member(identity);
        emit_fold_open(out, member, trigger_binding);
        // Each pass is the whole handler run, so an early return ends only that pass.
        const bool repeats = sys.repeat.has_value();
        if (repeats) {
            out << "    for (int cactus_pass = 0; cactus_pass < " << sys.repeat->passes << "; ++cactus_pass) {\n";
            out << "    cactus::runtime::entt_backend::count_repeat_pass();\n";
            out << "    [&] {\n";
        }
        std::ostringstream gates;
        emit_named_requirements(gates, contract, program);
        (member != nullptr ? emit_when_value : emit_when_gate)(gates, sys, program);
        emit_uncovered_write_touches(gates, contract, handler);
        std::ostringstream walk_start;
        HandlerBodyCodegen body_codegen{.contract           = contract,
                                        .pass               = &pass,
                                        .structure_deferred = !program.execution_graph.phases.empty(),
                                        .prepare            = prepared ? &prepare : nullptr,
                                        .walk_start         = &walk_start};
        const auto self_call =
            rule_function_name(sys, program, "on").name + "(registry, " + trigger_binding + ", cactus_recipient)";
        emit_keep_skip_check(gates, sys, identity, body_codegen, self_call);
        emit_unit_start(gates, sys, identity, member, body_codegen, self_call, pair_binding_codegens);
        std::ostringstream body;
        {
            const ActiveScope<HandlerBodyCodegen> body_scope(body_codegen);
            emit_handler_body(body,
                              sys,
                              handler,
                              {.domain                = &domain,
                               .pair_binding_codegens = &pair_binding_codegens,
                               .pair_codegen_scope    = &pair_codegen_scope,
                               .program               = &program,
                               .contract              = contract,
                               .trigger_binding       = &trigger_binding});
        }
        out << walk_start.str() << gates.str();
        if (body_codegen.uses_paint_order) {
            out << "    static thread_local cactus::runtime::entt_backend::HierarchyPaintOrder cactus_paint_order;\n";
            out << "    const auto cactus_paint_pass = cactus_paint_order.pass();\n";
        }
        emit_unit_body(out, sys, body_codegen, body.str(), self_call);
        if (repeats) {
            out << "    }();\n";
            out << "    }\n";
        }
        emit_fold_close(out, member, trigger_binding);
        out << "}\n\n";
        if (prepared) {
            emit_prepare_function(out, sys, handler, contract, prepare, program);
        }
    }

    return out.str();
}

// Shared shape for single-view, single-call component renderers: one runtime
// call per matching entity, no per-entity branching, no program-level
// gating. Renderers with a switch/conditional/extra prelude beyond the one
// call (shape_renderer, sprite_animation, model_animation, model_render)
// don't fit this shape and stay hand-written. call_body builds the exact call
// expression from the pose and data variable names and the color expression — the
// argument lists differ too much between renderers (which transform fields,
// which data fields, in what order) to also templatize as a string.
struct SingleViewRendererSpec {
    bool (*matches)(const ExternRuleNode&);
    std::function<std::string(const std::string& pose_var, const std::string& data_var, const std::string& color)>
        call_body;
    bool hideable = false;
};

std::string resolved_trait_cpp(const SymbolId& id, const DecoratedProgram& program) {
    return EnttCodegenUtils::trait_cpp_name(id, id.local_name, program);
}

// The C++ type of the trait named `name` in an extern rule's own `each:`.
std::string filter_trait_cpp(const ExternRuleNode& sys, std::string_view name, const DecoratedProgram& program) {
    const auto& ids  = sys.filter.resolved_trait_ids;
    const auto found = std::ranges::find(ids, name, &SymbolId::local_name);
    if (found == ids.end()) {
        throw std::runtime_error("cpp-entt: extern rule '" + sys.name + "' has no " + std::string(name) +
                                 " in its filter");
    }
    return resolved_trait_cpp(*found, program);
}

// A renderer's filter by role: its WorldTransform and its one data trait.
struct RendererFilter {
    std::string transform;
    std::string data;
};

// The C++ type of a picture trait the renderer reads, or empty when no entity may carry it.
std::string picture_trait_cpp(const ExternRuleNode& sys, std::string_view name, const DecoratedProgram& program) {
    for (const auto& handler : sys.handlers) {
        const auto found = std::ranges::find(handler.resolved_reads, name, &SymbolId::local_name);
        if (found != handler.resolved_reads.end() && EnttCodegenUtils::may_be_present(program, *found)) {
            return resolved_trait_cpp(*found, program);
        }
    }
    return {};
}

// The fused projection of the picture trait `name` the renderer reads, if any.
const FusionPlan* fused_picture(const ExternRuleNode& sys, std::string_view name, const DecoratedProgram& program) {
    for (const auto& plan : program.fusable) {
        const bool reads = plan.trait.local_name == name &&
                           std::ranges::any_of(sys.handlers, [&](const ExternHandlerNode& handler) {
                               return std::ranges::contains(handler.resolved_reads, plan.trait);
                           });
        if (reads && std::ranges::contains(plan.readers, sys.resolved_rule_id, [](const HandlerIdentity& reader) {
                return std::optional(reader.rule);
            })) {
            return &plan;
        }
    }
    return nullptr;
}

// Declares `local` as a pointer to the entity's `drawn` picture value: the stored one, else the
// fused plain one when the entity is in its projector's domain, else null.
void emit_picture_value(std::ostringstream& out,
                        const std::string& drawn,
                        const FusionPlan* fused,
                        const DecoratedProgram& program,
                        const std::string& local) {
    out << "        const " << drawn << "* " << local << " = registry.try_get<" << drawn << ">(entity);\n";
    if (fused == nullptr) {
        return;
    }
    out << "        " << drawn << " " << local << "_plain{};\n";
    out << "        if (" << local << " == nullptr && " << plain_domain_test(*fused, "entity") << ") {\n";
    out << "            " << local << "_plain = " << fused_value_of(*fused, program, "entity") << ";\n";
    out << "            " << local << " = &" << local << "_plain;\n";
    out << "        }\n";
}

// Declares `pose` as the renderer's drawn pose, or returns the transform itself when no DrawnPose may exist.
std::string emit_drawn_pose(std::ostringstream& out,
                            const ExternRuleNode& sys,
                            const DecoratedProgram& program,
                            const std::string& transform_var) {
    const auto drawn = picture_trait_cpp(sys, "DrawnPose", program);
    if (drawn.empty()) {
        return transform_var;
    }
    emit_picture_value(out, drawn, fused_picture(sys, "DrawnPose", program), program, "drawn_pose");
    out << "        const auto pose = cactus::runtime::entt_backend::drawn_pose(drawn_pose, " << transform_var
        << ");\n";
    return "pose";
}

// The renderer's own color as drawn: through the entity's DrawnColor when one may exist.
std::string emit_drawn_color(std::ostringstream& out,
                             const ExternRuleNode& sys,
                             const DecoratedProgram& program,
                             const std::string& own) {
    const auto drawn = picture_trait_cpp(sys, "DrawnColor", program);
    if (drawn.empty()) {
        return own;
    }
    emit_picture_value(out, drawn, fused_picture(sys, "DrawnColor", program), program, "drawn_paint");
    return "::drawn_color(" + own + ", drawn_paint)";
}

RendererFilter renderer_filter(const ExternRuleNode& sys, const DecoratedProgram& program) {
    RendererFilter result;
    for (const auto& id : sys.filter.resolved_trait_ids) {
        (id.local_name == "WorldTransform" ? result.transform : result.data) = resolved_trait_cpp(id, program);
    }
    if (sys.filter.resolved_trait_ids.size() != 2 || result.transform.empty() || result.data.empty()) {
        throw std::runtime_error("cpp-entt: renderer '" + sys.name + "' must filter one transform and one data trait");
    }
    return result;
}

// The per-viewport check a 3D renderer runs before drawing an entity; every
// 3D renderer reads std.render.visibility.HiddenIn.
std::string hidden_check() {
    return "cactus::runtime::entt_backend::ActiveViewHidden<" +
           EnttCodegenUtils::relation_cpp_name(
               make_symbol_id(SymbolKind::Relation, "std.render.visibility", "HiddenIn")) +
           ">(registry)";
}

std::string hidden_check_prelude() {
    return "    const auto hidden = " + hidden_check() + ";\n";
}

constexpr const char* kSkipHidden = "        if (hidden(entity)) {\n            return;\n        }\n";

// A renderer leaves out what the active viewport does not draw when its handlers read OnlyIn.
EnttSystemEmitter::ViewSelection renderer_view_selection(const ExternRuleNode& sys, const DecoratedProgram& program) {
    const auto only_in = make_symbol_id(SymbolKind::Trait, "std.camera.viewport", "OnlyIn");
    const bool reads   = std::ranges::any_of(
        sys.handlers, [&](const auto& handler) { return std::ranges::contains(handler.resolved_reads, only_in); });
    return reads ? EnttSystemEmitter::emit_view_selection(program, "return", "        ")
                 : EnttSystemEmitter::ViewSelection{};
}

const std::array<SingleViewRendererSpec, 5>& single_view_renderer_specs() {
    static const std::array<SingleViewRendererSpec, 5> specs{{
        {.matches = is_mesh_renderer,
         .call_body =
             [](const std::string& t, const std::string& d, const std::string& c) {
                 return "cactus::runtime::entt_backend::submit_mesh(" + t + ".position, " + t + ".rotation, " + t +
                        ".scale, " + d + ".mesh, " + d + ".material, " + d + ".visible, " + d + ".cast_shadow, " + c +
                        ")";
             },
         .hideable = true},
        {.matches = is_billboard_renderer,
         .call_body =
             [](const std::string& t, const std::string& d, const std::string& c) {
                 return "cactus::runtime::entt_backend::submit_billboard(" + t + ".position, " + d + ".size, " + c +
                        ", " + d + ".texture, " + d + ".visible)";
             }},
        {.matches = is_point_light_render,
         .call_body =
             [](const std::string& t, const std::string& d, const std::string& c) {
                 return "cactus::runtime::entt_backend::register_point_light(" + t + ".position, " + c + ", " + d +
                        ".range, " + d + ".enabled)";
             }},
        {.matches = is_any_text_renderer_2d,
         .call_body =
             [](const std::string& t, const std::string& d, const std::string& c) {
                 return "cactus::runtime::entt_backend::submit_text_2d(" + t + ".position, " + t + ".rotation, " + t +
                        ".scale, " + d +
                        ".font_size, " + c + ", " + d + ".text, " + d + ".visible)";
             }},
        {.matches = is_any_text_renderer_3d,
         .call_body =
             [](const std::string& t, const std::string& d, const std::string& c) {
                 return "cactus::runtime::entt_backend::submit_text_3d(static_cast<uint32_t>(entity), " + t +
                        ".position, " + t + ".rotation, " + t + ".scale, " + d + ".font_size, " + c + ", " + d +
                        ".text, " + d + ".visible)";
             },
         .hideable = true},
    }};
    return specs;
}

std::string emit_single_view_renderer_body(const ExternRuleNode& sys,
                                           const DecoratedProgram& program,
                                           const SingleViewRendererSpec& spec) {
    const auto [transform, data]    = renderer_filter(sys, program);
    const std::string transform_var = component_local(transform);
    const std::string data_var      = component_local(data);
    std::ostringstream out;
    out << "void " << extern_rule_function_name(sys, program, "tick").name
        << "(entt::registry& registry) {\n";
    if (spec.hideable) {
        out << hidden_check_prelude();
    }
    const auto selection = renderer_view_selection(sys, program);
    out << selection.declaration;
    out << "    auto view = registry.view<" << transform << ", " << data << ">();\n";
    out << "    view.each([&](entt::entity entity, const " << transform << "& " << transform_var << ", const " << data
        << "& " << data_var << ") {\n";
    out << (spec.hideable ? kSkipHidden : "        (void)entity;\n") << selection.skip;
    const auto pose  = emit_drawn_pose(out, sys, program, transform_var);
    const auto color = emit_drawn_color(out, sys, program, data_var + ".color");
    out << "        " << spec.call_body(pose, data_var, color) << ";\n";
    out << "    });\n";
    out << "}\n\n";
    return out.str();
}

std::string
EnttSystemEmitter::emit_extern_system(  // NOLINT(readability-function-cognitive-complexity) -- one flat branch
                                        // per hand-written extern rule kind
    const ExternRuleNode& sys,
    const DecoratedProgram& program) {
    for (const auto& spec : single_view_renderer_specs()) {
        if (spec.matches(sys)) {
            return emit_single_view_renderer_body(sys, program, spec);
        }
    }

    std::ostringstream out;
    const auto tick_signature =
        "void " + extern_rule_function_name(sys, program, "tick").name + "(entt::registry& registry) {\n";

    const bool flat_propagation = is_propagation_of(sys, "std.transform.flat");
    if (flat_propagation || is_propagation_of(sys, "std.transform.volume")) {
        const auto world = filter_trait_cpp(sys, "WorldTransform", program);
        out << tick_signature;
        emit_hierarchy_propagation(out,
                                   filter_trait_cpp(sys, "LocalTransform", program),
                                   world,
                                   flat_propagation ? TransformDimension::Flat : TransformDimension::Volume);
        out << "    cactus::runtime::entt_backend::propagate_hierarchy<" << world << ">(\n";
        out << "        registry, " << EnttCodegenUtils::hierarchy_index_expr(program) << ", PROPAGATION, "
            << EnttCodegenUtils::hierarchy_strategy_cpp(program) << ");\n";
        out << "}\n\n";

        return out.str();
    }

    if (is_voxel_volume_renderer(sys)) {
        const std::string ns       = "cactus::runtime::entt_backend::";
        const std::string volume   = filter_trait_cpp(sys, "Volume", program);
        const std::string renderer = filter_trait_cpp(sys, "VolumeRenderer", program);
        const std::string cell     = EnttCodegenUtils::trait_cpp_name("std.voxel.volume.Cell", program);
        const std::string cutaway  = EnttCodegenUtils::trait_cpp_name("std.voxel.volume.Cutaway", program);
        const std::string solid    = EnttCodegenUtils::trait_cpp_name("std.physics.volume.Solid", program);
        const std::string issue    = EnttCodegenUtils::enum_cpp_name("std.voxel.volume.VolumeIssue", program);
        const std::string style    = EnttCodegenUtils::enum_cpp_name("std.voxel.volume.SurfaceStyle", program);
        out << tick_signature;
        const auto selection = renderer_view_selection(sys, program);
        out << selection.declaration;
        out << "    " << ns << "render_voxel_volumes<" << volume << ", " << renderer << ", " << cell << ", " << cutaway
            << ", " << solid << ", " << issue << "::Valid, " << style << "::Smooth>(registry, ";
        if (selection.declaration.empty()) {
            out << hidden_check() << ");\n";
        } else {
            out << "[&, hidden = " << hidden_check()
                << "](entt::entity entity) { return hidden(entity) || selection.skips(entity); });\n";
        }
        out << "}\n\n";
        return out.str();
    }

    if (is_flipbook_player(sys)) {
        const auto flipbook = filter_trait_cpp(sys, "TextureFlipbook", program);
        out << tick_signature;
        out << "    for (const auto [entity, flipbook] : registry.view<const " << flipbook << ">().each()) {\n";
        out << "        cactus::runtime::entt_backend::submit_texture_flipbook(entity, flipbook.texture, flipbook.fps);\n";
        out << "    }\n";
        out << "}\n\n";
        return out.str();
    }

    if (is_follow_bodies(sys)) {
        const std::string body = EnttCodegenUtils::trait_cpp_name("std.physics.volume.CharacterBody", program);
        out << tick_signature;
        emit_hierarchy_propagation(out,
                                   EnttCodegenUtils::trait_cpp_name("std.transform.volume.LocalTransform", program),
                                   EnttCodegenUtils::trait_cpp_name("std.transform.volume.WorldTransform", program),
                                   TransformDimension::Volume);
        out << "    const auto bodies = cactus::runtime::entt_backend::creation_ordered(registry, registry.view<"
            << body << ">());\n";
        out << "    cactus::runtime::entt_backend::propagate_hierarchy_below(\n";
        out << "        " << EnttCodegenUtils::hierarchy_index_expr(program)
            << ", PROPAGATION, bodies, [&](entt::entity entity) { return registry.all_of<" << body
            << ">(entity); });\n";
        out << "}\n\n";

        return out.str();
    }

    if (is_model_animation(sys)) {
        const std::string mr    = filter_trait_cpp(sys, "ModelRenderer", program);
        const std::string manim = filter_trait_cpp(sys, "ModelAnimator", program);
        const auto mr_var       = component_local(mr);
        const auto manim_var    = component_local(manim);
        out << tick_signature;
        // Playback emits events, so owners are visited oldest first, not in storage order.
        const bool emits    = EnttCodegenUtils::find_trait(program, "std.render.models.ModelPlayback") != nullptr;
        const auto animator = make_symbol_id(SymbolKind::Trait, "std.render.models", "ModelAnimator");
        out << (emits ? reported_feeds(animator, {"time", "playing"}) : reported_feeds(animator, {"time"}));
        out << "    auto view = registry.view<" << mr << ", " << manim << ">();\n";
        out << "    const auto tick_owner = [&](entt::entity entity, const " << mr << "& " << mr_var << ", " << manim
            << "& " << manim_var << ") {\n";
        out << "        (void)entity;\n";
        out << "        constexpr float kFixedDt = 1.0F / 60.0F;\n";

        // ModelPlayback is std.render.models' opt-in one-shot/cue/completion
        // companion (add-model-animation-lifecycle-events); entities without it
        // fall through to the legacy wrap-and-loop path below, unchanged. Guard
        // on find_trait (mirrors is_model_render's ModelAnimator guard above)
        // since a program can import std.render.models without ever declaring
        // ModelPlayback. All decision logic (baseline resolution, cue lookup,
        // interval advance, cap dedup) lives in tick_model_playback; this just
        // applies its result, the same division is_pointer_router below uses
        // for compute_pointer_frame_transitions.
        if (emits) {
            const std::string playback   = EnttCodegenUtils::trait_cpp_name("std.render.models.ModelPlayback", program);
            const std::string cue        = EnttCodegenUtils::trait_cpp_name("std.render.models.AnimationCue", program);
            const std::string parent_cpp = EnttCodegenUtils::trait_cpp_name("std.core.Parent", program);
            const std::string mode_cpp   = EnttCodegenUtils::enum_cpp_name("std.render.models.PlaybackMode", program);
            const std::string marker_evt =
                event_cpp_type(make_symbol_id(SymbolKind::Event, "std.render.models", "AnimationMarker"), program);
            const std::string finished_evt =
                event_cpp_type(make_symbol_id(SymbolKind::Event, "std.render.models", "AnimationFinished"), program);
            const std::string ns           = "cactus::runtime::entt_backend::";

            out << "        if (const auto* playback = registry.try_get<" << playback << ">(entity)) {\n";
            out << "            const auto result = " << ns << "tick_model_playback<" << parent_cpp << ", " << cue
                << ">(\n";
            out << "                registry, entity, " << mr_var << ".model, " << manim_var << ".clip, "
                << "playback->revision, " << manim_var << ".time,\n";
            out << "                kFixedDt * " << manim_var << ".speed, " << manim_var
                << ".playing, playback->mode == " << mode_cpp << "::Once);\n";
            out << reported_write(animator, "time", manim_var + ".time", "result.new_time", "entity", "            ");
            out << reported_write(
                animator, "playing", manim_var + ".playing", "result.new_playing", "entity", "            ");
            out << "            for (const auto& crossed_name : result.crossed_cue_names) {\n";
            out << "                " << ns << "generated_emit_targeted_event(\n";
            out << "                    " << marker_evt << "{.clip = " << manim_var
                << ".clip, .name = crossed_name}, entity);\n";
            out << "            }\n";
            out << "            if (result.completed) {\n";
            out << "                " << ns << "generated_emit_targeted_event(\n";
            out << "                    " << finished_evt << "{.clip = " << manim_var << ".clip}, entity);\n";
            out << "            }\n";
            out << "            return;\n";
            out << "        }\n";
        }

        out << "        if (!" << manim_var << ".playing) {\n";
        out << "            return;\n";
        out << "        }\n";
        out << "        float time = " << manim_var << ".time + (kFixedDt * " << manim_var << ".speed);\n";
        out << "        const float duration = cactus::runtime::entt_backend::model_animation_duration(" << mr_var
            << ".model, " << manim_var << ".clip);\n";
        out << "        if (duration > 0.0F) {\n";
        out << "            time = std::fmod(time, duration);\n";
        out << "            if (time < 0.0F) {\n";
        out << "                time += duration;\n";
        out << "            }\n";
        out << "        }\n";
        out << reported_write(animator, "time", manim_var + ".time", "time", "entity", "        ");
        out << "    };\n";
        if (emits) {
            out << "    for (const auto entity : cactus::runtime::entt_backend::creation_ordered(registry, view)) {\n";
            out << "        tick_owner(entity, view.get<" << mr << ">(entity), view.get<" << manim << ">(entity));\n";
            out << "    }\n";
        } else {
            out << "    view.each(tick_owner);\n";
        }
        out << "}\n\n";
        return out.str();
    }

    if (is_model_render(sys)) {
        const auto [wt, mr]     = renderer_filter(sys, program);
        const std::string manim = EnttCodegenUtils::trait_cpp_name("std.render.models.ModelAnimator", program);
        const auto wt_var       = component_local(wt);
        const auto mr_var       = component_local(mr);
        out << tick_signature;
        const auto selection = renderer_view_selection(sys, program);
        out << hidden_check_prelude();
        out << selection.declaration;
        out << "    auto view = registry.view<" << wt << ", " << mr << ">();\n";
        out << "    view.each([&](entt::entity entity, const " << wt << "& " << wt_var << ", const " << mr << "& "
            << mr_var << ") {\n";
        out << kSkipHidden;
        out << selection.skip;
        const auto pose  = emit_drawn_pose(out, sys, program, wt_var);
        const auto color = emit_drawn_color(out, sys, program, mr_var + ".color");
        if (EnttCodegenUtils::find_trait(program, "std.render.models.ModelAnimator") != nullptr) {
            out << "        if (const auto* animator = registry.try_get<" << manim << ">(entity)) {\n";
            out << "            cactus::runtime::entt_backend::submit_model(" << pose << ".position, " << pose
                << ".rotation, " << pose << ".scale, " << mr_var << ".model, " << mr_var << ".visible, " << mr_var
                << ".cast_shadow, animator->clip, animator->time, " << color << ");\n";
            out << "            return;\n";
            out << "        }\n";
        }
        out << "        cactus::runtime::entt_backend::submit_model(" << pose << ".position, " << pose << ".rotation, "
            << pose << ".scale, " << mr_var << ".model, " << mr_var << ".visible, " << mr_var << ".cast_shadow, "
            << color << ");\n";
        out << "    });\n";
        out << "}\n\n";
        return out.str();
    }

    if (is_directional_light_render(sys)) {
        const std::string dl = filter_trait_cpp(sys, "DirectionalLight", program);
        const auto dl_var    = component_local(dl);
        out << tick_signature;
        out << "    auto view = registry.view<" << dl << ">();\n";
        out << "    view.each([&](entt::entity entity, const " << dl << "& " << dl_var << ") {\n";
        out << "        (void)entity;\n";
        const auto color = emit_drawn_color(out, sys, program, dl_var + ".color");
        out << "        cactus::runtime::entt_backend::register_directional_light(" << dl_var << ".direction, " << color
            << ", " << dl_var << ".enabled);\n";
        out << "    });\n";
        out << "}\n\n";
        return out.str();
    }

    if (is_screen_label_render(sys)) {
        // Window-space HUD text: no WorldTransform, so flat and volume programs share it.
        const std::string sl = filter_trait_cpp(sys, "ScreenLabel", program);
        const auto sl_var    = component_local(sl);
        out << tick_signature;
        out << "    auto view = registry.view<" << sl << ">();\n";
        out << "    view.each([&](entt::entity entity, const " << sl << "& " << sl_var << ") {\n";
        out << "        (void)entity;\n";
        out << "        cactus::runtime::entt_backend::submit_screen_label(" << sl_var << ".position, " << sl_var
            << ".font_size, " << sl_var << ".color, " << sl_var << ".text, " << sl_var << ".visible);\n";
        out << "    });\n";
        out << "}\n\n";
        return out.str();
    }

    for (const auto& spec : debug_draw_renderer_specs()) {
        if (symbol_is(sys.resolved_rule_id, SymbolKind::Rule, spec.module_name, spec.rule_name)) {
            out << emit_event_renderer_body(sys, program, spec.mode_begin, spec.mode_end, spec.draw_call_body);
            return out.str();
        }
    }

    if (is_standard_ui_render(sys)) {
        // ComputedLayout.draw_order (design decision #7) is already the
        // complete window-space painter order across the whole UI forest, so
        // rendering only needs a flat sort-and-emit — no recursive traversal
        // or clip stack, since ComputedLayout.clip_min/max already holds each
        // entity's fully intersected ancestor clip rectangle. Each entity's
        // gathered data is handed to one runtime bridge (render_ui_primitive)
        // that owns primitive order/opacity/fit/clip drawing (design decision
        // #10: the backend owns drawing operations, not authored Cactus).
        const std::string cl_cpp     = EnttCodegenUtils::trait_cpp_name("std.ui.ComputedLayout", program);
        const std::string visual_cpp = EnttCodegenUtils::trait_cpp_name("std.ui.Visual", program);
        const std::string panel_cpp  = EnttCodegenUtils::trait_cpp_name("std.ui.Panel", program);
        const std::string text_cpp   = EnttCodegenUtils::trait_cpp_name("std.ui.Text", program);
        const std::string image_cpp  = EnttCodegenUtils::trait_cpp_name("std.ui.Image", program);
        const std::string button_cpp = EnttCodegenUtils::trait_cpp_name("std.ui.Button", program);
        const std::string anim_cpp   = EnttCodegenUtils::trait_cpp_name("std.ui.FrameAnimation", program);
        const std::string pstate_cpp = EnttCodegenUtils::trait_cpp_name("std.pointer.PointerState", program);

        out << tick_signature;
        out << "    std::vector<entt::entity> cactus_gen_ui_paint_order;\n";
        out << "    for (auto cactus_gen_e : registry.view<" << cl_cpp << ">()) { cactus_gen_ui_paint_order.push_back(cactus_gen_e); }\n";
        out << "    std::ranges::sort(cactus_gen_ui_paint_order, [&](entt::entity cactus_gen_a, entt::entity cactus_gen_b) {\n";
        out << "        return registry.get<" << cl_cpp << ">(cactus_gen_a).draw_order < registry.get<" << cl_cpp
            << ">(cactus_gen_b).draw_order;\n";
        out << "    });\n";
        out << "    for (auto cactus_gen_e : cactus_gen_ui_paint_order) {\n";
        out << "        const auto& cactus_gen_cl = registry.get<" << cl_cpp << ">(cactus_gen_e);\n";
        out << "        cactus::runtime::entt_backend::UiPrimitive cactus_gen_prim{};\n";
        out << "        cactus_gen_prim.position = cactus_gen_cl.position;\n";
        out << "        cactus_gen_prim.size = cactus_gen_cl.size;\n";
        out << "        cactus_gen_prim.effective_visible = cactus_gen_cl.effective_visible;\n";
        out << "        cactus_gen_prim.effective_enabled = cactus_gen_cl.effective_enabled;\n";
        out << "        cactus_gen_prim.effective_opacity = cactus_gen_cl.effective_opacity;\n";
        out << "        cactus_gen_prim.clip_min = cactus_gen_cl.clip_min;\n";
        out << "        cactus_gen_prim.clip_max = cactus_gen_cl.clip_max;\n";
        out << "        if (const auto* cactus_gen_visual = registry.try_get<" << visual_cpp
            << ">(cactus_gen_e)) { cactus_gen_prim.visual_scale = cactus_gen_visual->scale; }\n";
        out << "        if (const auto* cactus_gen_panel = registry.try_get<" << panel_cpp << ">(cactus_gen_e)) {\n";
        out << "            cactus_gen_prim.has_panel = true;\n";
        out << "            cactus_gen_prim.panel_background = cactus_gen_panel->background;\n";
        out << "            cactus_gen_prim.panel_border_color = cactus_gen_panel->border_color;\n";
        out << "            cactus_gen_prim.panel_border_width = cactus_gen_panel->border_width;\n";
        out << "        }\n";
        out << "        if (const auto* cactus_gen_text = registry.try_get<" << text_cpp << ">(cactus_gen_e)) {\n";
        out << "            cactus_gen_prim.has_text = true;\n";
        out << "            cactus_gen_prim.text_value = cactus_gen_text->value;\n";
        out << "            cactus_gen_prim.text_font_size = cactus_gen_text->font_size;\n";
        out << "            cactus_gen_prim.text_color = cactus_gen_text->color;\n";
        out << "            cactus_gen_prim.text_align = static_cast<int>(cactus_gen_text->align);\n";
        out << "        }\n";
        out << "        if (const auto* cactus_gen_image = registry.try_get<" << image_cpp << ">(cactus_gen_e)) {\n";
        out << "            cactus_gen_prim.has_image = true;\n";
        out << "            cactus_gen_prim.image_texture = cactus_gen_image->texture;\n";
        out << "            cactus_gen_prim.image_tint = cactus_gen_image->tint;\n";
        out << "            cactus_gen_prim.image_fit = static_cast<int>(cactus_gen_image->fit);\n";
        out << "        }\n";
        out << "        if (const auto* cactus_gen_anim = registry.try_get<" << anim_cpp << ">(cactus_gen_e)) {\n";
        out << "            cactus_gen_prim.has_frame_animation = true;\n";
        out << "            cactus_gen_prim.frame_count = cactus_gen_anim->frame_count;\n";
        out << "            cactus_gen_prim.frame = cactus_gen_anim->frame;\n";
        out << "        }\n";
        out << "        if (const auto* cactus_gen_button = registry.try_get<" << button_cpp << ">(cactus_gen_e)) {\n";
        out << "            cactus_gen_prim.has_button = true;\n";
        out << "            cactus_gen_prim.button_label = cactus_gen_button->label;\n";
        out << "            cactus_gen_prim.button_normal_color = cactus_gen_button->normal_color;\n";
        out << "            cactus_gen_prim.button_hover_color = cactus_gen_button->hover_color;\n";
        out << "            cactus_gen_prim.button_pressed_color = cactus_gen_button->pressed_color;\n";
        out << "            cactus_gen_prim.button_disabled_color = cactus_gen_button->disabled_color;\n";
        out << "            cactus_gen_prim.button_text_color = cactus_gen_button->text_color;\n";
        out << "        }\n";
        out << "        if (const auto* cactus_gen_pstate = registry.try_get<" << pstate_cpp << ">(cactus_gen_e)) {\n";
        out << "            cactus_gen_prim.pointer_hovered = cactus_gen_pstate->hovered;\n";
        out << "            cactus_gen_prim.pointer_pressed = cactus_gen_pstate->pressed;\n";
        out << "        }\n";
        out << "        cactus::runtime::entt_backend::render_ui_primitive(cactus_gen_prim);\n";
        out << "    }\n";
        out << "}\n\n";
        return out.str();
    }

    if (is_measure_screen(sys)) {
        const std::string screen = filter_trait_cpp(sys, "ScreenSize", program);
        const auto screen_size   = make_symbol_id(SymbolKind::Trait, "std.camera.viewport", "ScreenSize");
        out << tick_signature;
        out << reported_feeds(screen_size, {"size"});
        out << "    const Vector2 size = cactus::runtime::entt_backend::screen_size();\n";
        out << "    for (const auto entity : registry.view<" << screen << ">()) {\n";
        out << reported_write(screen_size, "size", "registry.get<" + screen + ">(entity).size", "size", "entity", "        ");
        out << "    }\n";
        out << "}\n\n";
        return out.str();
    }

    if (is_pointer_router(sys)) {
        // Turns compute_pointer_frame_transitions' decisions into real
        // component writes and typed targeted events — the part that needs
        // this program's real generated types, which that shared, pure
        // runtime.cpp function cannot reference (design decisions #8/#9).
        // registry.valid() guards mirror ordinary DSL `emit ... to ...`
        // lowering (emit_emit_stmt above) even though the struct's targets
        // are already known-live at the moment this function receives them.
        const std::string pstate_cpp  = EnttCodegenUtils::trait_cpp_name("std.pointer.PointerState", program);
        const auto pointer_event = [&](const char* name) {
            return event_cpp_type(make_symbol_id(SymbolKind::Event, "std.pointer", name), program);
        };
        const std::string enter_evt   = pointer_event("PointerEnter");
        const std::string leave_evt   = pointer_event("PointerLeave");
        const std::string press_evt   = pointer_event("PointerPress");
        const std::string release_evt = pointer_event("PointerRelease");
        const std::string click_evt   = pointer_event("Click");
        const auto pointer_state      = make_symbol_id(SymbolKind::Trait, "std.pointer", "PointerState");
        const auto set_state = [&](std::string_view field, std::string_view value, const std::string& target,
                                   const std::string& ind) {
            return ind + "if (auto* cactus_gen_ps = registry.try_get<" + pstate_cpp + ">(" + target + ")) {\n" +
                   reported_write(pointer_state, field, "cactus_gen_ps->" + std::string{field}, std::string{value},
                                  target, ind + "    ") +
                   ind + "}\n";
        };

        out << tick_signature;
        out << reported_feeds(pointer_state, {"hovered", "pressed"});
        out << "    const auto cactus_gen_t = cactus::runtime::entt_backend::compute_pointer_frame_transitions(registry);\n";
        out << "    const Vector2 cactus_gen_pos = cactus::runtime::entt_backend::mouse_position();\n";
        out << "    if (cactus_gen_t.hover_changed) {\n";
        out << "        if (registry.valid(cactus_gen_t.leave_target)) {\n";
        out << set_state("hovered", "false", "cactus_gen_t.leave_target", "            ");
        out << "            cactus::runtime::entt_backend::generated_emit_targeted_event(\n";
        out << "                " << leave_evt << "{.position = cactus_gen_pos}, cactus_gen_t.leave_target);\n";
        out << "        }\n";
        out << "        if (registry.valid(cactus_gen_t.enter_target)) {\n";
        out << set_state("hovered", "true", "cactus_gen_t.enter_target", "            ");
        out << "            cactus::runtime::entt_backend::generated_emit_targeted_event(\n";
        out << "                " << enter_evt << "{.position = cactus_gen_pos}, cactus_gen_t.enter_target);\n";
        out << "        }\n";
        out << "    }\n";
        out << "    if (cactus_gen_t.press_occurred && registry.valid(cactus_gen_t.press_target)) {\n";
        out << set_state("pressed", "true", "cactus_gen_t.press_target", "        ");
        out << "        cactus::runtime::entt_backend::generated_emit_targeted_event(\n";
        out << "            " << press_evt << "{.position = cactus_gen_pos}, cactus_gen_t.press_target);\n";
        out << "    }\n";
        out << "    if (cactus_gen_t.release_occurred && registry.valid(cactus_gen_t.release_target)) {\n";
        out << set_state("pressed", "false", "cactus_gen_t.release_target", "        ");
        out << "        cactus::runtime::entt_backend::generated_emit_targeted_event(\n";
        out << "            " << release_evt << "{.position = cactus_gen_pos}, cactus_gen_t.release_target);\n";
        out << "        if (cactus_gen_t.release_is_click) {\n";
        out << "            cactus::runtime::entt_backend::generated_emit_targeted_event(\n";
        out << "                " << click_evt << "{.position = cactus_gen_pos}, cactus_gen_t.release_target);\n";
        out << "        }\n";
        out << "    }\n";
        out << "    if (cactus_gen_t.should_consume_primary) {\n";
        out << "        cactus::runtime::entt_backend::mark_input_mouse_consumed(MOUSE_BUTTON_LEFT);\n";
        out << "    }\n";
        out << "}\n\n";
        return out.str();
    }

    throw std::runtime_error("cpp-entt has no compiler-owned implementation for external rule '" +
                             (sys.resolved_rule_id.has_value() ? make_canonical_id(*sys.resolved_rule_id) : sys.name) +
                             "'; user external handlers must be lowered through their per-handler callback ABI");
}

bool EnttSystemEmitter::reports_own_writes(const ExternRuleNode& sys) {
    return is_propagation_of(sys, "std.transform.flat") || is_propagation_of(sys, "std.transform.volume") ||
           is_follow_bodies(sys) || is_model_animation(sys) || is_measure_screen(sys) || is_pointer_router(sys);
}

bool EnttSystemEmitter::requires_entt_hierarchy_helpers(const DecoratedProgram& program) {
    return EnttCodegenUtils::find_trait(program, "Parent") != nullptr;
}

std::string EnttSystemEmitter::emit_entt_hierarchy_helpers(const DecoratedProgram& program) {
    if (!requires_entt_hierarchy_helpers(program)) {
        return "";
    }

    std::ostringstream out;
    out << "namespace cactus_gen::detail {\n";
    // What the hierarchy facts prove; a constant depth bound allows per-level passes.
    out << "[[maybe_unused]] constexpr auto kCactusHierarchyStrategy = "
        << EnttCodegenUtils::hierarchy_strategy_cpp(program) << ";\n";
    if (program.hierarchy.depth_bound.has_value()) {
        out << "[[maybe_unused]] constexpr std::uint32_t kCactusHierarchyDepthBound = "
            << *program.hierarchy.depth_bound << ";\n";
    }
    out << "\n";
    out << "[[maybe_unused]] static void cactus_destroy_entity_recursive(entt::registry& registry, entt::entity "
           "entity) {\n";
    out << "    cactus::runtime::entt_backend::destroy_entity_recursive(registry, "
        << EnttCodegenUtils::hierarchy_index_expr(program) << ", entity);\n";
    out << "}\n";
    out << "}  // namespace cactus_gen::detail\n\n";
    return out.str();
}

}  // namespace cactus
